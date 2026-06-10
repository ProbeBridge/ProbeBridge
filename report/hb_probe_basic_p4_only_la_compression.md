# HB Probe Basic P4-only LA压缩方案

日期：2026-06-09

## 结论

HB Probe basic version只使用ESP32-P4，不加入FPGA。LA stream压缩应采用：

```text
PARLIO RX
  -> RX BitScrambler预处理
  -> GDMA写L2MEM ring
  -> P4 CPU per-channel adaptive compressor
  -> USB HS LA dual-IN bulk
  -> PC/HBView
```

BitScrambler不作为完整RLE编码器使用。它应负责热路径中最适合硬件处理的固定变换：通道压缩、bit重排、active-channel packing、bitplane transform。真正的RLE/EDGE/CLOCK/RAW自适应选择由CPU按block完成。

当前USB侧实测LA双IN约`40 MB/s`，因此设计预算按`36 MB/s`稳态、`40 MB/s`极限处理。`16ch @ 40 MSa/s` raw为`80 MB/s`，必须在低/中活动场景达到至少`2.2x`压缩；高熵随机总线必须raw fallback并报告带宽不足，不允许静默丢样。

## BitScrambler分工

ESP32-P4 BitScrambler是DMA路径上的可编程bit变换状态机，适合：

- active channel packing：只输出启用通道。
- sample-major到bitplane/channel-major变换。
- bit/byte顺序调整。
- 固定mask、固定抽取、轻量LUT转换。

不建议让BitScrambler独立完成通用RLE encoder，原因：

- RLE encoder需要`current_sample == last_sample`和`sample ^ last_sample != 0`这类通用比较/归约逻辑。
- BitScrambler没有通用ALU/XOR-reduce，只有mux、两个16-bit counter、prev output、LUT和有限条件跳转。
- 8条指令更适合固定循环和格式变换，不适合完整处理run overflow、变化emit、EOF flush、raw fallback和错误上报。
- TRM中counter/comparator结构更适合RLE-like stream decode或格式生成，而不是多通道LA通用编码。

因此推荐路径是：

```text
BitScrambler:
  PARLIO 16-bit sample -> active packed bitplane block

CPU:
  bitplane stats -> codec selection -> payload encoding
```

## Codec设计

首版支持以下无损codec：

| Codec | 适用场景 | 说明 |
| --- | --- | --- |
| `CONST` | 长时间固定电平 | 每通道仅记录初始电平 |
| `RAW` | 高活动/随机数据 | bitplane raw fallback |
| `BYTE_RLE` | bitplane中有长字节run | 快速C实现友好，比逐edge更现实 |
| `EDGE` | 极稀疏边沿 | 初始电平 + transition delta varint |
| `CLOCK` | 规律SCK/PWM | 初始电平 + first transition + period + count |

`PER_CH_ADAPTIVE`作为block级外层模式：每个通道独立选择上述codec。这样不会被单个高活动通道拖垮整组word RLE。

典型协议建议：

```text
空闲/静态GPIO:
  CONST / BYTE_RLE

UART/I2C:
  EDGE 或 BYTE_RLE

SPI:
  CS   -> EDGE / BYTE_RLE
  SCK  -> CLOCK 或 RAW
  MOSI -> BYTE_RLE / EDGE / RAW
  MISO -> BYTE_RLE / EDGE / RAW

随机并行总线:
  RAW
```

## Block和内存参数

建议首版参数：

```text
sample block: 4096 samples first hardware bring-up
PC/prototype block: 262144 samples for compression-ratio stress
bitplane group: 64 samples
L2MEM DMA ring: >= 256 KB
USB payload block: 32~128 KB
PSRAM: staging/spill only, not the realtime hot path
```

固件热路径原则：

- GDMA ISR只推进ring指针和状态，不做压缩。
- LA compression task固定到一个HP core，hot loop放IRAM，输入/输出队列优先L2MEM。
- 高速LA运行时DAP/bridge降优先级或暂停。
- 每个block带`seq_id`、`start_sample_index`、`sample_count`、`sample_rate`、`channel_mask`、`codec`、`payload_len`、`overflow flags`。
- Stream capture采用`lossless-or-fail`：DMA ring、压缩队列或USB TX队列溢出即停止并上报失败。

## PC端原型

原型代码放在：

```text
code/la_compress_alg
```

主要文件：

| 文件 | 作用 |
| --- | --- |
| `la_compress.py` | codec实现、压缩/解压、roundtrip校验 |
| `test_vectors.py` | 典型LA信号生成 |
| `generate_test_data.py` | 生成per-channel bitplane测试数据 |
| `benchmark.py` | 压缩率和吞吐基准 |
| `la_compress.c/.h` | C版BitScrambler等价预处理、codec实现、解压和roundtrip校验 |
| `bench_la_compress.c` | PC端C benchmark，从`parlio16le.bin`输入开始 |
| `CMakeLists.txt` | PC端C构建 |

PC端可以模拟BitScrambler，但模拟对象不是P4内部8条指令microcode本身，而是它在本方案中承担的等价数据变换：

```text
P4 PARLIO RX DMA sample-major uint16 stream
  -> la_bitscrambler_sim_bitplanes()
  -> active-channel per-channel bitplanes
  -> per-channel adaptive compressor
```

这样PC测试从P4 PARLIO 40 MHz DMA格式开始，不直接从理想bitplane输入开始。

运行：

```powershell
python .\code\la_compress_alg\generate_test_data.py
python .\code\la_compress_alg\benchmark.py
```

生成数据：

```text
code/la_compress_alg/generated/
  manifest.json
  benchmark_results.json
  c_benchmark_results.txt
  idle_bus/parlio16le.bin
  idle_bus/ch00.bin...
  spi_bursty/parlio16le.bin
  spi_bursty/ch00.bin...
  uart_i2c_mix/parlio16le.bin
  uart_i2c_mix/ch00.bin...
  pwm_clock_mix/parlio16le.bin
  pwm_clock_mix/ch00.bin...
  random_bus/parlio16le.bin
  random_bus/ch00.bin...
```

`parlio16le.bin`格式为P4 PARLIO RX DMA输入，40 MHz采样，每个样本一个little-endian `uint16_t`，16通道时raw为`80 MB/s`。bitplane格式为每通道一个`.bin`，byte内little-endian bit order。

C benchmark：

```powershell
cmake -S .\code\la_compress_alg -B .\code\la_compress_alg\build_vs
cmake --build .\code\la_compress_alg\build_vs --config Release
.\code\la_compress_alg\build_vs\Release\bench_la_compress.exe .\code\la_compress_alg\generated
```

## PC原型测试结果

测试环境为当前Windows工作区的CPython原型，样本数`262144`，16通道，raw大小`524288 bytes`。该结果用于算法趋势和codec选择验证，不等同于ESP32-P4 C/IRAM实现的最终吞吐。

| Vector | 压缩后 | 压缩比 | 最佳输入吞吐 | Codec选择 |
| --- | ---: | ---: | ---: | --- |
| `idle_bus` | `88 B` | `5957.82x` | `929.8 MB/s` | `CONST x16` |
| `spi_bursty` | `40402 B` | `12.98x` | `30.5 MB/s` | `EDGE x2, BYTE_RLE x3, CONST x11` |
| `uart_i2c_mix` | `15532 B` | `33.76x` | `63.7 MB/s` | `BYTE_RLE x2, EDGE x1, CONST x13` |
| `pwm_clock_mix` | `27410 B` | `19.13x` | `11.0 MB/s` | `CLOCK x1, BYTE_RLE x2, EDGE x1, CONST x12` |
| `random_bus` | `524392 B` | `1.00x` | `242.7 MB/s` | `RAW x16` |

C/MSVC Release benchmark从`parlio16le.bin`开始先模拟BitScrambler输出bitplane，再计时CPU压缩热路径。当前PC结果如下：

| Vector | 压缩后 | 压缩比 | C最佳输入吞吐 | Codec选择 |
| --- | ---: | ---: | ---: | --- |
| `idle_bus` | `88 B` | `5957.82x` | `669.2 MB/s` | `CONST x16` |
| `spi_bursty` | `40402 B` | `12.98x` | `388.8 MB/s` | `CONST x11, BYTE_RLE x3, EDGE x2` |
| `uart_i2c_mix` | `15532 B` | `33.76x` | `503.3 MB/s` | `CONST x13, BYTE_RLE x2, EDGE x1` |
| `pwm_clock_mix` | `27410 B` | `19.13x` | `417.0 MB/s` | `CONST x12, BYTE_RLE x2, EDGE x1, CLOCK x1` |
| `random_bus` | `524392 B` | `1.00x` | `673.4 MB/s` | `RAW x16` |

观察：

- 空闲和低活动信号压缩比非常高，适合长时间stream。
- SPI burst场景压缩比约`13x`，足够把`16ch @ 40 MSa/s`从`80 MB/s`降到USB可承受范围。
- UART/I2C场景在40 MHz采样下约`34x`，适合PC端pre-trigger长窗口。
- 随机总线正确退回RAW，说明codec不会为了压缩而膨胀数据。
- C版已将transition统计优化为byte级popcount；PC吞吐明显高于`16ch @ 40 MSa/s`所需的`80 MB/s`输入速率。P4最终值仍需在IRAM/L2MEM中实测，不能直接拿PC数值作为固件承诺。
- Python原型中`CLOCK`检测仍有开销；固件中建议由用户/协议提示标记SCK通道，或只在高活动且周期稳定时启用检测。

## 协议扩展建议

现有HBView协议已有：

```c
HBLA_CODEC_CROSS64_RAW = 0
HBLA_CODEC_WORD_RLE = 1
```

建议扩展为：

```c
HBLA_CODEC_PACKED_RAW      = 0
HBLA_CODEC_WORD_XOR_RLE    = 1
HBLA_CODEC_PER_CH_ADAPTIVE = 2

HBLA_CH_CODEC_CONST        = 0
HBLA_CH_CODEC_RAW          = 1
HBLA_CH_CODEC_BYTE_RLE     = 2
HBLA_CH_CODEC_EDGE         = 3
HBLA_CH_CODEC_CLOCK        = 4
```

`PER_CH_ADAPTIVE` block payload建议结构：

```text
BlockHeader
  seq_id
  start_sample_index
  sample_count
  sample_rate
  channel_mask
  block_codec = PER_CH_ADAPTIVE
  payload_len
  flags

ChannelHeader[n]
  channel_id
  channel_codec
  transition_count
  payload_len

Payload[n]
```

## DSLogic Plus对照参数

按DSLogic Plus datasheet口径，DSLogic Plus硬件内存为`256 Mbit`，buffer raw深度为`256M / channels`，buffer RLE最大等效深度为`16G / channels`，stream深度为`16G`。HB Probe P4 basic若配置`32 MiB PSRAM`，物理存储容量为`256 Mbit`，因此buffer raw深度可以与DSLogic Plus对齐；区别在于P4 PARLIO目标采样率为`40 MHz`，低于DSLogic Plus的buffer最高采样率。

| 项目 | DSLogic Plus | HB Probe P4 basic |
| --- | ---: | ---: |
| 存储容量 | `256 Mbit` SDRAM | `32 MiB` PSRAM = `256 Mbit` |
| 数字通道 | `16 ch` | `16 ch` |
| Buffer raw depth | `256M / channels` | `256M / channels` |
| Buffer RLE max depth | `16G / channels` | 可对齐为`16G / channels` |
| Buffer最高采样率 | `4ch 400MHz` / `8ch 200MHz` / `16ch 100MHz` | `1~16ch 40MHz` |
| Stream raw | `16ch 20MHz`级别，受USB2限制 | `16ch 40MHz` raw为`80 MB/s`，超过USB2可靠预算 |
| Stream RLE | DSView源码显示stream模式不依赖RLE | 允许用户开启，压缩率不足时`lossless-or-fail` |

HB Probe P4 buffer模式可实现参数：

| 启用通道 | Raw depth | Raw @40MHz时间 | RLE max depth | RLE @40MHz时间 |
| ---: | ---: | ---: | ---: | ---: |
| `1 ch` | `256M samples` | `6.4 s` | `16G samples` | `400 s` |
| `2 ch` | `128M samples` | `3.2 s` | `8G samples` | `200 s` |
| `4 ch` | `64M samples` | `1.6 s` | `4G samples` | `100 s` |
| `8 ch` | `32M samples` | `0.8 s` | `2G samples` | `50 s` |
| `16 ch` | `16M samples` | `0.4 s` | `1G samples` | `25 s` |

`16G / channels`应定义为RLE等效采样深度上限，不是保证值。它相当于从`256M / channels`提升到`16G / channels`，需要约`64:1`平均压缩率，适合空闲总线、低活动GPIO、UART/I2C/SPI burst等场景；随机并行总线或高频翻转总线不能承诺达到该深度。

Stream模式下，`16ch @ 40 MSa/s` raw输入为：

```text
16 * 40 MHz = 640 Mbit/s = 80 MB/s
```

若USB HS实际可靠预算按`36~40 MB/s`计算，则理论最低压缩率为`2.0~2.22x`。对LA常见低/中活动信号，`2:1`压缩率实现概率很高，尤其采用per-channel adaptive codec后，空闲通道和低活动通道会显著拉高整体压缩率。因此HB Probe P4可以把`16ch @ 40 MHz + RLE stream`列为目标可稳定运行模式，但固件必须持续监控压缩输出队列、USB TX队列和block压缩率；一旦压缩率不足或队列溢出，必须停止采样并上报`overflow/compression_insufficient`，不能静默丢样。

## 常见协议场景化压缩评估

测试数据按主流LA协议和常见使用场景生成，而不是随机占空比波形。所有场景均采用`16ch @ 40 MHz` PARLIO输入格式，未使用通道保持真实LA常见的固定电平。测试block为`262144 samples`，即`6.55 ms`窗口；低速长帧协议如LIN、1-Wire、DHT、IR使用active transaction fragment，表示触发后落在有效事务区间的采样窗口。完整测试数据与结果位于：

```text
code/la_compress_alg/generated/
  practical_depth_results.json
  practical_depth_results.md
  benchmark_results.json
  c_benchmark_results.txt
```

正确性要求：每个场景均执行`compress -> decompress -> compare original bitplanes`，Python实现与C实现均已通过逐通道bit-exact roundtrip校验。C/MSVC Release基准从`parlio16le.bin`输入开始，先模拟BitScrambler转换为bitplane，再执行压缩和解压校验。

| 场景 | 压缩比 | 32MiB物理外推深度 | 推荐16ch深度 | RLE stream带宽 | 适配性 |
| --- | ---: | ---: | ---: | ---: | --- |
| `idle_bus` | `5957.82x` | `99.96G / 2498.89s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `spi_bursty` | `12.98x` | `217.7M / 5.44s` | `217.7M / 5.44s` | `6.2 MB/s` | stable |
| `uart_i2c_mix` | `33.76x` | `566.3M / 14.16s` | `566.3M / 14.16s` | `2.4 MB/s` | stable |
| `pwm_clock_mix` | `19.13x` | `320.9M / 8.02s` | `320.9M / 8.02s` | `4.2 MB/s` | stable |
| `i2c_400k_sensor_poll` | `841.55x` | `14.12G / 352.97s` | `1.00G / 25.00s` | `0.1 MB/s` | stable |
| `uart_115k_console` | `2340.57x` | `39.27G / 981.71s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `uart_1m_dense` | `44.07x` | `739.4M / 18.49s` | `739.4M / 18.49s` | `1.8 MB/s` | stable |
| `spi_flash_read_10m` | `14.63x` | `245.5M / 6.14s` | `245.5M / 6.14s` | `5.5 MB/s` | stable |
| `spi_display_20m_dense` | `7.98x` | `133.9M / 3.35s` | `133.9M / 3.35s` | `10.0 MB/s` | stable |
| `swd_4m_debug` | `94.47x` | `1.58G / 39.62s` | `1.00G / 25.00s` | `0.8 MB/s` | stable |
| `jtag_boundary_scan` | `7.28x` | `122.1M / 3.05s` | `122.1M / 3.05s` | `11.0 MB/s` | stable |
| `can_500k_automotive` | `2032.12x` | `34.09G / 852.33s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `can_fd_2m_bursty` | `913.39x` | `15.32G / 383.11s` | `1.00G / 25.00s` | `0.1 MB/s` | stable |
| `lin_19k2_body_bus` | `3591.01x` | `60.25G / 1506.18s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `onewire_temp_sensor` | `2340.57x` | `39.27G / 981.71s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `dht22_environment_sensor` | `2056.03x` | `34.49G / 862.36s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `i2s_48k_stereo_audio` | `20.91x` | `350.9M / 8.77s` | `350.9M / 8.77s` | `3.8 MB/s` | stable |
| `tdm_audio_8ch_48k` | `14.19x` | `238.0M / 5.95s` | `238.0M / 5.95s` | `5.6 MB/s` | stable |
| `ws2812_led_strip` | `48.34x` | `811.1M / 20.28s` | `811.1M / 20.28s` | `1.7 MB/s` | stable |
| `sdio_4bit_bursty` | `4.33x` | `72.6M / 1.82s` | `72.6M / 1.82s` | `18.5 MB/s` | stable |
| `qspi_flash_read_20m` | `3.20x` | `53.6M / 1.34s` | `53.6M / 1.34s` | `25.0 MB/s` | stable |
| `usb_fs_control_transfer` | `33.58x` | `563.4M / 14.09s` | `563.4M / 14.09s` | `2.4 MB/s` | stable |
| `usb_pd_bmc_messages` | `740.52x` | `12.42G / 310.60s` | `1.00G / 25.00s` | `0.1 MB/s` | stable |
| `dp_aux_1m_manchester` | `26.84x` | `450.3M / 11.26s` | `450.3M / 11.26s` | `3.0 MB/s` | stable |
| `mipi_dsi_lp_escape` | `52.23x` | `876.3M / 21.91s` | `876.3M / 21.91s` | `1.5 MB/s` | stable |
| `mdio_2m5_phy_access` | `112.44x` | `1.89G / 47.16s` | `1.00G / 25.00s` | `0.7 MB/s` | stable |
| `ps2_keyboard_typing` | `3518.71x` | `59.03G / 1475.85s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `ir_nec_remote` | `5090.17x` | `85.40G / 2134.97s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `quadrature_encoder` | `2016.49x` | `33.83G / 845.78s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `parallel_async_bus_8bit` | `24.24x` | `406.7M / 10.17s` | `406.7M / 10.17s` | `3.3 MB/s` | stable |
| `pwm_gpio_control` | `2962.08x` | `49.70G / 1242.39s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `parallel_counter_8bit` | `3971.88x` | `66.64G / 1665.93s` | `1.00G / 25.00s` | `0.0 MB/s` | stable |
| `mixed_mcu_board` | `15.53x` | `260.5M / 6.51s` | `260.5M / 6.51s` | `5.2 MB/s` | stable |
| `random_bus` | `1.00x` | `16.8M / 0.42s` | `16.8M / 0.42s` | `80.0 MB/s` | overflow |

补充压力场景：

| 场景 | 说明 | 结果 |
| --- | --- | --- |
| `sdio_4bit_bursty` | 多bit数据线burst，已接近常见LA压缩较差场景 | `4.33x`，stream约`18.5 MB/s`，可稳定 |
| `qspi_flash_read_20m` | 4bit数据线高密度flash read，包含RAW通道 | `3.20x`，stream约`25.0 MB/s`，仍低于USB HS稳态预算 |
| `random_bus` | 16bit高熵随机并行总线 | `1.00x`，stream约`80.0 MB/s`，必须overflow/fail，不允许静默丢样 |

结论：在主流LA协议和实际调试场景中，`16ch @ 40 MHz + RLE stream`达到`2:1`以上压缩率的概率很高；本轮场景化测试中，除高熵随机总线外全部低于`36 MB/s`稳态USB预算。最差的真实协议压力用例为`qspi_flash_read_20m`，仍有`3.20x`压缩比。Buffer模式下，32MiB PSRAM在常见协议中可得到约`53.6M samples`到`1G samples`推荐上限的16ch等效采样深度；若不做DSLogic式UI上限封顶，低活动协议物理外推可超过`1G samples`。

完整协议支持矩阵见：

```text
report/hb_probe_p4_protocol_support_matrix.md
```

## 8ch @ 80MHz GP-SPI octal RX + RLE评估

GP-SPI octal RX实验模式按以下口径评估：

```text
8 enabled channels
80 MHz sample clock
raw stream = 8 * 80 MHz / 8 = 80 MB/s
channel_mask = 0x00ff
32 MiB PSRAM
USB HS budget = 36 MB/s steady, 40 MB/s limit
```

测试脚本：

```text
code/la_compress_alg/evaluate_gpspi_octal_80m.py
```

结果文件：

```text
code/la_compress_alg/generated/gpspi_octal_80m_results.json
code/la_compress_alg/generated/gpspi_octal_80m_results.md
```

所有场景均执行`compress -> decompress -> compare original bitplanes`，Python端bit-exact roundtrip通过。该测试只验证算法和压缩带宽，不代表GP-SPI硬件已经验证无gap连续采样。硬件验证TODO见：

```text
code/la_compress_alg/TODO_gpspi_octal_rx_validation.md
```

| 场景 | 压缩比 | 32MiB物理外推深度 | RLE stream带宽 | 适配性 |
| --- | ---: | ---: | ---: | --- |
| `spi_flash_read_10m` | `7.32x` | `245.7M` | `10.9 MB/s` | stable |
| `spi_display_20m_dense` | `3.99x` | `134.0M` | `20.0 MB/s` | stable |
| `jtag_boundary_scan` | `3.64x` | `122.2M` | `22.0 MB/s` | stable |
| `sdio_4bit_bursty` | `2.17x` | `72.7M` | `36.9 MB/s` | borderline |
| `qspi_flash_read_20m` | `1.60x` | `53.7M` | `50.0 MB/s` | overflow |
| `dp_aux_1m_manchester` | `50.01x` | `1.68G` | `1.6 MB/s` | stable |
| `mipi_dsi_lp_escape` | `23.01x` | `772.1M` | `3.5 MB/s` | stable |
| `mixed_mcu_board` | `10.19x` | `341.9M` | `7.9 MB/s` | stable |
| `random_bus` | `1.00x` | `33.5M` | `80.0 MB/s` | overflow |

结论：`8ch @ 80MHz`能提升高速SPI/JTAG/SWD等场景的时间分辨率，但压缩压力比`16ch @ 40MHz`更集中。低/中活动协议仍稳定；`sdio_4bit_bursty`已经接近USB稳态上限；连续高密度`qspi_flash_read_20m`在当前算法下不能保证stream，必须走buffer、降速、减少数据线或进入`lossless-or-fail`失败路径。

## 产品规格口径

HB Probe basic/P4-only建议写成：

```text
16ch @ 40 MSa/s:
  supported for short triggered capture and low/medium-activity compressed stream

8ch @ 40 MSa/s:
  raw/near-raw stream possible near USB limit

16ch random/high-entropy @ 40 MSa/s:
  not guaranteed for continuous lossless stream

stream mode:
  lossless-or-fail, overflow reports exact failure reason
```

不应把JPEG/H.264图像编码器作为LA主数据压缩器。它们是图像/视频有损编码路径，包含DCT、量化、预测、QP等机制，不能保证LA所需的bit-exact/sample-exact/time-exact数据。

## 下一步

1. 在固件中先实现`PACKED_RAW`和BitScrambler active-channel packing。
2. 加入CPU `CONST/BYTE_RLE/RAW`三种通道codec，完成USB端到HBView roundtrip。
3. 加入`EDGE`，用于UART/I2C/稀疏边沿。
4. 加入`CLOCK`，优先通过用户标注或协议模板识别SCK/PWM通道。
5. 将`benchmark.py`中的test vectors导出为固件单元测试输入，比较P4 C实现与PC原型的payload一致性和吞吐。
