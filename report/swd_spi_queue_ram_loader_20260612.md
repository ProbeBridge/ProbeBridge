# 2026-06-12 SWD SPI, DAP Queue, RAM Loader Benchmark

## Scope

- Continue P4 CMSIS-DAP/DAPLink implementation toward upstream-compatible behavior.
- Make DAP queue/multi-packet behavior observable from PC side.
- Benchmark GPIO-only and SPI-assisted SWD modes through OpenOCD.
- Add RAM work-area flash-loader benchmark for H750 internal flash and board W25Q128 QSPI flash.
- Keep artifacts local; no push.

## Code Changes

- `code/hbprobe/main/cmsis_dap/DAP_queue.[ch]`
  - Kept the official DAPLink execution model: each received DAP packet executes immediately and response is placed in a ring queue.
  - Added queue status counters without changing packet semantics.
  - Status fields include packet count/size, free/send/inflight/used counts, execute/pop/release counters, and peak depths.
- `code/hbprobe/main/hbprobe_usb.h`, `code/hbprobe/main/main.c`
  - Added vendor request `HBPROBE_REQ_GET_DAP_QUEUE_STATUS = 0x0D`.
- `skill/benchmark_swd_spi_openocd.py`
  - Added explicit mode sweep: `gpio`, `spi-req`, `spi-split`, `spi-rx32`, `spi-byte`.
  - Reads `GET_SWD_SPI_STATUS` and new `GET_DAP_QUEUE_STATUS` before/after each OpenOCD run.
  - Saves per-run OpenOCD logs.
- `skill/benchmark_h750_flash_openocd.py`
  - Uses OpenOCD STM32H7/stmqspi flash drivers as RAM work-area loaders.
  - Forces/selects P4 SWD IO mode before flash benchmark.
  - Saves backup/program/verify/readback/restore logs.
- `skill/h750_qspi_openocd.cfg`
  - Keeps confirmed pinout and allows script override of `WORKAREASIZE`.

## Verification

- ESP-IDF build: passed.
- Flashed P4 through `COM23`: passed.
- P4 was returned to GPIO-only SWD mode after tests.

## SWD SRAM Benchmark

Target: H750 SRAM at `0x24000000`, OpenOCD through CMSIS-DAP v2 bulk.

256KB result summary:

| Mode | SPI kHz | Adapter kHz | Write MB/s | Read MB/s | Verify | Queue peak used |
| --- | ---: | ---: | ---: | ---: | --- | ---: |
| gpio | 0 | 1000 | 0.0707 | 0.0682 | true | 5 |
| gpio | 0 | 10000 | 0.1182 | 0.1033 | true | 5 |
| gpio | 0 | 20000 | 0.1182 | 0.1033 | true | 5 |
| spi-req | 80000 | 20000 | 0.0798 | 0.0711 | true | 5 |
| spi-rx32 | 80000 | 20000 | 0.0796 | 0.0596 | true | 5 |
| spi-byte | 80000 | 20000 | 0.0782 | 0.0597 | true | 5 |

Artifacts:

- `skill/swd_spi_mode_queue_64k_20260612.json`
- `skill/swd_spi_mode_queue_64k_20260612/`
- `skill/swd_spi_mode_queue_256k_20260612.json`
- `skill/swd_spi_mode_queue_256k_20260612/`

Queue conclusion:

- Multi-packet queue is active. 256KB tests reached `max_used_count = 5` with `execute_fail_count = 0`.
- This matches the CMSIS-DAP/DAPLink packet-count model from `DAP_PACKET_COUNT = 8`, but current P4 still executes DAP packets synchronously in TinyUSB callback path.

SPI conclusion:

- SPI-assisted modes are functionally stable in these OpenOCD SRAM tests.
- They do not yet improve overall throughput because the 80MHz SPI segment covers only a small subset of SWD traffic. ACK/read/turnaround/idle and much of Transfer/TransferBlock still consume GPIO/CMSIS-DAP packet-processing time.

## Waveform Evidence

Captured with Kingst LA5016, channels:

- `CH8 = SWDIO`
- `CH9 = SWCLK`
- `CH10 = SWO`
- `CH11 = nRST`

Files:

- `skill/captures/swd_spi_req80_queue_20260612_135911_500ms.sr`
- `skill/captures/swd_spi_req80_queue_20260612_135911_500ms.dsl`
- `skill/captures/swd_spi_req80_adapter20m_20260612_140118_500ms.sr`
- `skill/captures/swd_spi_req80_adapter20m_20260612_140118_500ms.dsl`

Direct `.sr` statistics:

| Capture | CH9 edges | CH9 rising edges | Median active period | Median active freq |
| --- | ---: | ---: | ---: | ---: |
| spi-req 80MHz, adapter 1MHz | 161796 | 80898 | 105 samples @ 100MHz | 0.952MHz |
| spi-req 80MHz, adapter 20MHz | 161736 | 80868 | 78 samples @ 100MHz | 1.282MHz |

Interpretation:

- Even when OpenOCD requests 20MHz adapter and P4 SPI request burst is configured at 80MHz, the observed SWCLK-heavy transfer body is still around 1.3MHz median.
- This is the concrete reason SPI request-only acceleration does not move the end-to-end SRAM benchmark enough.

## RAM Work-Area Flash Loader Benchmark

OpenOCD source evidence:

- Internal flash: `src/flash/nor/stm32h7x.c` allocates target working areas for `write_algorithm` and source buffer, then uses async flash algorithm.
- External QSPI: `src/flash/nor/stmqspi.c` allocates target working area for QSPI/OCTOSPI read/write code and runs async read/write algorithms.

Test settings:

- `WORKAREASIZE = 0x40000`
- P4 SWD IO mode forced to `gpio`
- Adapter speed: `20000 kHz`
- Internal flash test size: `32768 bytes`
- External QSPI test size: `65536 bytes`

| Region | Program MB/s | Verify MB/s | Readback MB/s | Verify | Readback | Restored |
| --- | ---: | ---: | ---: | --- | --- | --- |
| internal flash | 0.0258 | 0.6994 | 0.1030 | true | true | true |
| external QSPI W25Q128 | 0.0651 | 0.6792 | 0.1033 | true | true | true |

Artifacts:

- `skill/h750_ram_loader_flash_20260612.json`
- `skill/h750_ram_loader_flash_20260612/internal_flash_*.openocd.log`
- `skill/h750_ram_loader_flash_20260612/external_qspi_*.openocd.log`

Conclusion:

- RAM work-area loader programming and verification are now covered by script and confirmed on both internal flash and external QSPI flash.
- QSPI read/program capability is not the bottleneck in this path; end-to-end speed is dominated by current SWD/CMSIS-DAP transport.

## Next Steps

1. Continue upstream CMSIS-DAP/DAPLink parity work feature by feature: queue behavior, `ExecuteCommands`, `Transfer`, `TransferBlock`, SWO, UART/CDC, SWJ sequences, reset, and vendor commands.
2. Move fast path below packet-level command handling: optimize `DAP_TransferBlock` and repeated AP/DP accesses instead of only isolated SWD request bits.
3. Keep GPIO-only and SPI+GPIO modes selectable by vendor command until SPI read/write timing is proven across H750 flash/SRAM/QSPI workloads.
4. Instrument TinyUSB callback time versus DAP execution time with queue depth to decide whether to move DAP execution out of the USB callback into a worker while preserving DAPLink response ordering.
5. For flash speed, use the OpenOCD RAM-loader path as the correctness baseline, then optimize SWD block transfer throughput first; QSPI flash itself has enough bandwidth for this stage.
