# 2026-06-15 SWD dedicated + SPI assist ACK fix

## 结论

本轮修复了 experimental `dedic-spi-data32/33/34` 模式下第二帧开始 ACK 失败的问题。根因是 dedicated GPIO 输出路由使用了 GPIO enable 控制 OE，导致 `hbprobe_dedicated_output_disable(SWDIO)` 不能可靠释放 SWDIO；目标板 ACK 窗口内看到 SWDIO 被保持为高电平，表现为 `NOREPLY`/protocol error。

修复后：

- default dedicated 模式：1000/1000 次 IDCODE read ACK OK。
- `dedic-spi-data32`：1000/1000 次 IDCODE read ACK OK。
- `dedic-spi-data33`：1000/1000 次 IDCODE read ACK OK。
- `dedic-spi-data34`：1000/1000 次 IDCODE read ACK OK。
- 80 MHz LA 采样、1.4 V 阈值抓波，sigrok SWD decoder 连续解出 10 帧 `read IDCODE / ack OK / data 0x6ba02477`。

## 关键修改

代码路径：

- `code/hbprobe/main/hbprobe_dap.c`
- `code/hbprobe/main/hbprobe_dap.h`
- `code/hbprobe/main/cmsis_dap/SW_DP.c`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/capture_h750_swd.py`
- `skill/benchmark_swd_spi_openocd.py`
- `skill/swd_openocd_stimulus.py`

主要改动：

1. 增加实验模式：
   - `HBPROBE_SWD_IO_DEDICATED_SPI_DATA32`
   - `HBPROBE_SWD_IO_DEDICATED_SPI_DATA33`
   - `HBPROBE_SWD_IO_DEDICATED_SPI_DATA34`

2. mixed 模式的 request/turnaround/ACK/parity/idle 继续走 dedicated GPIO，read data 32/33/34 bit 可切到 SPI RX。

3. dedicated route 改为 peripheral/dedicated OE 控制：
   - 使用 `hbprobe_dap_output_signal_periph_oe()` 连接 dedicated GPIO output signal。
   - 避免 `GPIO.func_out_sel_cfg[gpio].oen_sel = 1` 导致 GPIO enable 强控 OE。
   - 这与 ESP-IDF P4 GPIO LL 语义一致：`oen_sel = !ctrl_by_periph`。

4. SPI bus 初始化不再把 SWD pads 直接交给 IDF SPI driver：
   - `mosi_io_num = -1`
   - `miso_io_num = -1`
   - `sclk_io_num = -1`
   - 热路径按需切 GPIO matrix，避免初始化阶段产生 stray SWCLK edge。

5. 增加 SPI RX bit-count 配置缓存：
   - 连续 `data32/33/34` read 时，bit length 未变则跳过重复 `GPSPI3.cmd.update`。
   - TX/fast-shape/模式切换会清 cache。
   - `dedic-spi-data32` 1000 次平均从约 4844 cycles 降到约 4508 cycles。

6. `skill/capture_h750_swd.py`：
   - 默认采样率改为 80 MHz，匹配当前 10 MHz SWCLK 的约 8 倍。
   - 默认阈值改为 `1.4-1.4`。
   - 自动运行 sigrok SWD decoder：`swd:swclk=CH9:swdio=CH8`。
   - 自动保留 `.swd.txt`。

7. `main.c` 中 dedicated GPIO throughput benchmark 被编译开关屏蔽，以避免当前 IRAM/DRAM/link budget 压力。PSRAM benchmark 实现没有改写。

## 验证记录

Build:

```text
idf.py -C code\hbprobe build
hbprobe.bin binary size 0xbdfe0
app partition free 0x42020 bytes (26%)
```

Flash:

```text
idf.py -C code\hbprobe -p COM23 flash
esptool verified bootloader, partition table, hbprobe.bin
```

Benchmark:

```text
default dedicated:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=1741.703 cycles = 4.838 us

dedic-spi-data32:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=4508.176 cycles = 12.523 us

dedic-spi-data33:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=4571.472 cycles = 12.699 us

dedic-spi-data34:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=4638.390 cycles = 12.884 us
```

抓波证据：

- `skill/captures/swd_mixed_dedic_spi_data32_oefix_rxcache_10m_iter10_80m_20260615_181541.sr`
- `skill/captures/swd_mixed_dedic_spi_data32_oefix_rxcache_10m_iter10_80m_20260615_181541.dsl`
- `skill/captures/swd_mixed_dedic_spi_data32_oefix_rxcache_10m_iter10_80m_20260615_181541.swd.txt`
- `skill/captures/swd_mixed_dedic_spi_data32_oefix_rxcache_10m_iter10_80m_20260615_181541.stage.txt`
- `skill/captures/swd_mixed_dedic_spi_data32_oefix_rxcache_10m_iter10_80m_20260615_181541.stage.csv`

sigrok SWD decoder 摘要：

```text
read: IDCODE
ack: OK
data: 0x6ba02477
...
共 10 帧连续解码成功
```

## 当前问题

mixed SPI assist 现在功能正确，但吞吐仍低于 default dedicated bitbang：

- default dedicated: 约 1742 cycles / transfer。
- `dedic-spi-data32`: 约 4508 cycles / transfer。

原因不是 ACK 时序，而是每个 SWD transfer 中仍有较大的 SPI/GPIO 切换与 SPI transaction 启动/等待开销：

- request 8 bit 仍走 dedicated GPIO。
- turnaround + ACK 仍走 dedicated GPIO。
- data32 才切到 SPI RX。
- 每次 read data 都要切 GPIO matrix 到 SPI RX、启动 `GPSPI3.cmd.usr`、等待完成、读 FIFO、切回 dedicated input。

80 MHz 抓波是按用户要求为 sigrok 解码稳定性选择的低过采样率；该采样率下的边沿周期统计有 12.5 ns 量化误差，不作为最终 SWCLK 精密频率结论。

## 下一步

1. 在 vendor test path 中继续细分 CH0/CH3 marker：
   - request end -> ACK turnaround
   - ACK OK -> SPI route
   - SPI start -> SPI done
   - FIFO read -> parity
   - parity -> restore output

2. 优化顺序：
   - 减少 `hbprobe_dap_connect_swd_spi_rx()` 的 GPIO matrix 切换写寄存器次数。
   - 将 RX32 完成后的 FIFO unpack 改为固定 32-bit 快路径，避免通用 bit loop。
   - 评估 dedicated GPIO 读 parity 与 SPI RX33/RX34 的真实收益。
   - 仅在实验路径验证稳定后，再考虑合并到正式 DAPLink SWD transfer。

3. 对更高 SWCLK 只用短窗口高采样率抓边沿细节；协议解码继续保持约 `SWCLK x 8` 的采样率，避免过采样毛刺影响 decoder。
