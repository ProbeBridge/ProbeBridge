# 2026-06-15 SWD SPI assist min-route optimization

## 目标

继续优化 experimental `dedic-spi-data32/33/34` 模式，按 ESP32-P4 GPIO matrix / dedicated GPIO OE 语义，把 dedicated GPIO 与 SPI RX 之间的切换动作缩到最少步骤，同时保持 native DAPLink/default dedicated 路径不变。

## 本轮修改

代码文件：

- `code/hbprobe/main/hbprobe_dap.c`

关键点：

1. 增加 mixed 专用 SPI RX route helper：
   - `hbprobe_dap_connect_swd_spi_rx_from_dedicated()`
   - 只把 `SWCLK` 的 GPIO matrix output source 切到 `SPI3_CK_PAD_OUT_IDX`。
   - 不再写 SWDIO GPIO enable，因为 mixed path 中 SWDIO 已由 dedicated GPIO peripheral OE 释放，SPI RX 只需要输入。

2. 增加 mixed 专用恢复 helper：
   - `hbprobe_dap_connect_swd_dedicated_input_from_spi_rx()`
   - SPI RX 后只把 `SWCLK` 切回 dedicated output source。
   - 不再重复写 SWDIO route。SWDIO output source 在 mixed path 中始终保持 dedicated，ACK/data/parity 输入只通过 dedicated OE 释放。

3. `hbprobe_swd_spi_prepare_data_in_bits()` 增加 ready fast path：
   - 如果 `bit_count` 和当前 SPI RX 配置一致，并且 route 已经是 dedicated，则直接返回。
   - 跳过每 transfer 的 `cmd.usr` idle poll、GPIO route restore 和重复配置检查。

4. 减少 CPU FIFO RX 前的无效写：
   - `GPSPI3.data_buf[0/1]` 不再每帧清零。
   - `dma_int_clr` / `dma_conf` 只在 bit length/config 变化时处理。
   - 当前路径使用 CPU FIFO RX，不走 GDMA；这些写不需要每个 SWD transfer 都执行。

5. 增加 32/33/34 bit RX unpack 快路径：
   - 原逻辑逐 bit unpack。
   - 新逻辑直接对每 byte 做 bit-reverse，再拼出 32/33/34 bit 值。
   - 保持 SPI mode/bit order 的外部行为不变。

## 验证

Build:

```text
idf.py -C code\hbprobe build
hbprobe.bin binary size 0xbe090
app partition free 0x41f70 bytes (26%)
```

Flash:

```text
idf.py -C code\hbprobe -p COM23 flash
esptool verify OK
```

1000 次 IDCODE read benchmark:

```text
default dedicated:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=1790.441 cycles = 4.973 us

dedic-spi-data32:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=3137.398 cycles = 8.715 us

dedic-spi-data33:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=3143.754 cycles = 8.733 us

dedic-spi-data34:
ack ok/wait/fault/error/protocol=1000/0/0/0/0
last_data=0x6ba02477
avg total=3159.816 cycles = 8.777 us
```

性能对比：

| Version | dedic-spi-data32 avg cycles | avg time | 说明 |
| --- | ---: | ---: | --- |
| ACK/OE fix 后 | ~4508 | ~12.52 us | 上轮报告基线 |
| min route step 1 | ~3351 | ~9.31 us | 减少 SWCLK/SWDIO route 写和通用 unpack |
| min route final | ~3137 | ~8.72 us | 增加 ready fast path，减少 FIFO/DMA 清理写 |

相对上轮 `4508 cycles`，本轮 `data32` 约降低 `30.4%`。

抓波证据：

- `skill/captures/swd_mixed_dedic_spi_data32_minroute_10m_iter10_80m_20260615_183157.sr`
- `skill/captures/swd_mixed_dedic_spi_data32_minroute_10m_iter10_80m_20260615_183157.dsl`
- `skill/captures/swd_mixed_dedic_spi_data32_minroute_10m_iter10_80m_20260615_183157.swd.txt`
- `skill/captures/swd_mixed_dedic_spi_data32_minroute_10m_iter10_80m_20260615_183157.stage.txt`
- `skill/captures/swd_mixed_dedic_spi_data32_minroute_10m_iter10_80m_20260615_183157.stage.csv`

sigrok SWD decoder 摘要：

```text
10 frames:
read: IDCODE
ack: OK
data: 0x6ba02477
```

阶段统计摘要：

```text
transfer_width median ~= 9968.8 ns
transfer_gap median ~= 1000.0 ns
request_or_reqack_width median ~= 750.0 ns
ack_unpack_or_data_prep_width median ~= 6912.5 ns
phase_data_period median = 125.0 ns at 80 MHz capture
```

说明：80 MHz 采样是按 SWCLK 约 8 倍设置，主要用于稳定 sigrok 解码，不用于高精度测频；12.5 ns 采样量化会影响细粒度周期统计。

## 当前剩余瓶颈

`dedic-spi-data32` 已从约 `4508 cycles` 降到约 `3137 cycles`，但仍慢于 default dedicated 的约 `1790 cycles`。主要原因：

1. 每个 SWD read transfer 仍启动一次 GP-SPI transaction。
2. `GPSPI3.cmd.usr` start/wait 本身有固定调度开销。
3. request、turnaround、ACK、parity、turnaround-out 仍然分散在 dedicated GPIO 与 SPI RX 两套时序中。
4. 10 MHz 数据段的 32 个 SCK 周期本身约 3.2 us，已经接近 default dedicated data phase 的 32-bit bitbang 时间；SPI assist 的收益被切换/transaction overhead 抵消。

## 下一步建议

1. 只在 vendor test path 继续拆分 marker，分别测：
   - ACK OK -> route SPI
   - SPI `cmd.usr=1` -> first SCK
   - last SCK -> `cmd.usr` clear
   - FIFO read/unpack
   - restore SWCLK dedicated -> parity clock

2. 对读操作尝试更大的 SPI transaction 粒度：
   - 单个 SWD transfer 内继续优化空间有限。
   - 真正提升吞吐需要把多个 SWD read data phases 或更长的数据块合并，减少每 32-bit 一次 SPI transaction 的固定开销。

3. 继续保持 default/native DAPLink 路径不受实验路径影响；只有 vendor mode 验证稳定后再考虑合并到正式 SWD transfer。
