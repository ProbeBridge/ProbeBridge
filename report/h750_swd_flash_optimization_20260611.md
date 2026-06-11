# H750 SWD/Flash Optimization Report - 2026-06-11

## Scope

本轮目标是用日志和波形证据推进 H750 烧录/读写速度：

- 继续验证 P4 DAPLink 的 GPIO SWD、SPI 辅助 SWD 时序和实际吞吐。
- 测试 H750 内部 RAM、内部 Flash、外置 W25Q128 QSPI Flash 的 OpenOCD 读写。
- 修复外置 QSPI OpenOCD 初始化失败。

## Firmware/Tool Changes

- `code/hbprobe/main/*`
  - 修复 SWD SPI vendor clock 编码，`80000 kHz` 不再被 16 bit `wIndex` 截断。
  - 新增 `HBPROBE_REQ_GET_SWD_SPI_STATUS`，返回 requested/actual SPI clock、错误码、调用计数、最近 RX bit 采样结果。
  - 新增实验性 SPI RX fast path：ACK 3-bit 与 read data 33-bit 可由 SPI 采样；默认不启用，仍保持 GPIO SWD 兼容路径。
  - DAP OUT endpoint 增加早 re-arm 试验，减少一部分 TinyUSB callback 后的空档。
- `skill/benchmark_swd_spi_openocd.py`
  - 修复 vendor request 对高于 65535 kHz 的 clock 编码。
- `skill/benchmark_h750_flash_openocd.py`
  - 默认使用 `G:\daplink_hs\openocd-hb\install\bin\openocd.exe`。
  - 支持 `--adapter-khz`、`--skip-internal`、`--skip-external`。
  - 外置 QSPI 改为 `reset init`，确保执行 `h750_qspi_openocd.cfg` 的 QSPI reset-init。
  - OpenOCD Tcl 命令改为多个独立 `-c`，避免 batch 字符串中 post-reset `adapter speed` 未生效。

## Build Result

- Command: `idf.py -C code\hbprobe build`
- Result: pass
- Image: `hbprobe.bin` size `0x96930`, app partition free `0x696d0` bytes.

## SWD Throughput Evidence

稳定 GPIO SWD 路径在 64KB SRAM direct write/read 上的速度：

| Adapter | Write MB/s | Read MB/s | Verify |
| --- | ---: | ---: | --- |
| 1 MHz | 0.0490 | 0.0489 | pass |
| 2 MHz | 0.0672 | 0.0667 | pass |
| 4 MHz | 0.0834 | 0.0824 | pass |
| 8 MHz | 0.0924 | 0.0904 | pass |
| 12 MHz | 0.1006 | 0.0985 | pass |
| 16 MHz | 0.1006 | 0.0987 | pass |
| 24 MHz | 0.1006 | 0.0988 | pass |
| 30 MHz | 0.1006 | 0.0986 | pass |

Evidence: `skill/swd_current_gpio_off_sweep_64k_20260611.json`

结论：12 MHz 以上吞吐基本不再增长，当前主瓶颈不是单个 SWCLK 周期，而是 CMSIS-DAP/OpenOCD 事务粒度、USB/DAP 队列、target access 往返间隔。

## SPI SWD Evidence

- 修复 clock 编码后，P4 SPI3 可以真实输出 80 MHz SWCLK burst。
- 80 MHz 波形文件：
  - `skill/captures/swd_true_spi80_64k_500m_20260611.sr`
  - `skill/captures/swd_true_spi80_64k_500m_20260611.dsl`
  - `skill/swd_true_spi80_waveform_stats_20260611.txt`
- Waveform stats 关键结果：
  - expected: 80 MHz
  - burst count: 7549
  - first burst: 136 rising edges, about 1.7 us
  - first inter-burst gap: about 254.6 us
  - RESULT: FAIL, gap detected

实验性 SPI RX：

- ACK 3-bit 需要 bit reverse，33-bit read data 需要重新对齐；修复后低速可读出正确 DPIDR `0x6ba02477`。
- 在 adapter >= 9.5 MHz 的 CMSIS-DAP fast_clock path 中，DPIDR 可读，但后续 AP/DP 操作仍失败。
- 因此 SPI RX fast path 目前仅作为实验诊断保留，不作为默认稳定烧录路径。

Evidence:

- `skill/captures/swd_spi_rx_fail_1m_dpidr_500m_20260611.sr/.dsl`
- `skill/captures/swd_spi_rx_reverse_fail_1m_500m_20260611.sr/.dsl`
- `skill/captures/swd_dualclk_80out8in_adapter9500_fail_500m_20260611.sr/.dsl`
- `skill/swd_spi_dualclk_80out_8in_adapter9500_4k_20260611.json`

## RAM Benchmark

Direct SWD access, adapter 24 MHz:

| Region | Address | Size | Write MB/s | Read MB/s | Verify |
| --- | ---: | ---: | ---: | ---: | --- |
| DTCM SRAM | `0x20000000` | 128KB | 0.1003 | 0.0987 | pass |
| AXI SRAM | `0x24000000` | 512KB | 0.1006 | 0.0987 | pass |
| D3 SRAM | `0x38000000` | 64KB | 0.0998 | 0.0987 | pass |
| D2 SRAM | `0x30000000` | 288KB | 0.100+ nominal | 0.098+ nominal | fail |

Evidence:

- `skill/swd_ram_dtcm_128k_20260611.json`
- `skill/swd_ram_axi_512k_20260611.json`
- `skill/swd_ram_d3_64k_20260611.json`
- `skill/swd_ram_d2_288k_20260611.json`

Notes:

- `0x24000000` 可稳定访问 512KB；访问到 `0x24080000` 以后失败是因为 AXI SRAM 这一段只有 512KB，不是 loader 问题。
- D2 SRAM 读回为 0/不匹配，reset-halt 后这段 RAM/clock domain 不能作为当前 direct SWD benchmark 的有效区域，后续需要 RCC/domain 初始化后再测。

## Internal Flash Benchmark

OpenOCD internal flash, adapter 24 MHz, size 128KB:

| Operation | Result | MB/s |
| --- | --- | ---: |
| backup | pass | 0.0859 approximate |
| program | pass | 0.0539 |
| verify | pass | n/a |
| readback | pass | 0.0866 |
| restore | pass | 0.0555 approximate |

Evidence: `skill/h750_internal_flash_128k_20260611.json`

## External W25Q128 QSPI Benchmark

Confirmed pinout used by `skill/h750_qspi_openocd.cfg`:

- CLK = PB2
- NCS = PB6
- IO0 = PD11
- IO1 = PD12
- IO2 = PE2
- IO3 = PD13

Root cause fixed:

- Previous external QSPI benchmark used `reset halt`; this did not run the target `reset-init` event, so QUADSPI clock/pins/registers were not initialized.
- Direct register diagnostic after `reset init` proved QSPI controller presence:
  - `QUADSPI_ABR` write/read magic succeeded: `0x5200501c = 0xaef1510e`
  - `QUADSPI_CR/DCR/CCR` configured at `0x52005000`
  - Evidence: `skill/openocd_qspi_reg_diag_20260611.log`

OpenOCD now identifies the external device:

- `flash1 'win w25q128fv/jv' id = 0x1840ef size = 16384 KiB`
- This byte order corresponds to JEDEC `EF4018`.

Final 1MB benchmark, adapter 24 MHz:

| Operation | Result | Time | MB/s |
| --- | --- | ---: | ---: |
| backup read | pass | 10.72 s | 0.0978 |
| program | pass | 14.66 s | 0.0715 |
| verify | pass | 1.73 s | n/a |
| readback | pass | 10.72 s | 0.0978 |
| restore | pass | 14.67 s | 0.0715 approximate |

Evidence:

- `skill/h750_external_qspi_1m_multic_20260611.json`
- `skill/h750_external_qspi_64k_multic_20260611.json`
- `skill/openocd_qspi_adapter_speed_20260611.log`

## Current Bottleneck Assessment

Current stable path is roughly:

- SRAM direct read/write: about 0.10 MB/s
- Internal flash program: about 0.054 MB/s
- External QSPI program: about 0.072 MB/s
- External QSPI readback: about 0.098 MB/s

Even with verified 80 MHz SPI bursts, SWD bandwidth did not improve because the current traffic is made of many short CMSIS-DAP/OpenOCD transfers separated by host/DAP/target turnaround gaps. The waveform shows the 80 MHz clock exists, but not as long continuous transfers.

## Next Optimization Direction

1. Port/enable official DAPLink v2 multi-command queue semantics from `G:\daplink_hs\daplink`, then verify OpenOCD sends larger packed batches.
2. Add a target RAM loader for bulk memory/flash operations:
   - Host writes a loader and data block into H750 SRAM.
   - P4/OpenOCD triggers loader execution.
   - Loader programs internal flash/QSPI locally and returns status/CRC.
   - This avoids SWD per-word/per-small-block round trips.
3. Keep SPI SWD fast path gated behind vendor command until AP/DP fast path is waveform-verified.
4. For QSPI flash speed, move from OpenOCD generic `stmqspi` path to a board-specific RAM loader if the goal is far above 0.1 MB/s.
