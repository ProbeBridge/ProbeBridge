# DAP Packet Size Sweep for Dedicated-IO SWD

Date: 2026-06-17

## Goal

Reduce the CMSIS-DAP/OpenOCD command-window overhead found in the previous command histogram task.

The previous result showed:

- 64KB SRAM benchmark at 10MHz SWD, `DAP_PACKET_SIZE=512`
- Write: 0.5656 MB/s
- Read: 0.5845 MB/s
- `DAP_TransferBlock`: 144 blocks, average 125 requests per block
- `DAP_ExecuteCommands`: 0
- DAP queue max used: 4

## Source Findings

OpenOCD source inspected:

- `G:\daplink_hs\openocd-hb\src\jtag\drivers\cmsis_dap.c`
- `G:\daplink_hs\openocd-hb\src\jtag\drivers\cmsis_dap.h`

Relevant behavior:

- OpenOCD reads `DAP_ID_PACKET_SIZE` and reallocates the CMSIS-DAP packet buffer if the adapter reports a different size.
- `DAP_TransferBlock` is selected only when all queued SWD operations use the same SWD command and there are at least 4 operations.
- `DAP_TransferBlock` response size is approximately `4 + read_count * 4`.
- With a 512-byte DAP logical packet, read blocks naturally top out around 126 transfers.
- OpenOCD's CMSIS-DAP pending FIFO is capped by `MAX_PENDING_REQUESTS = 4`, even though the firmware reports `DAP_PACKET_COUNT = 8`.
- No OpenOCD `DAP_ExecuteCommands` path was found in the current CMSIS-DAP backend.

Firmware source inspected:

- `code/hbprobe/main/cmsis_dap/DAP.c`
- `code/hbprobe/main/cmsis_dap/DAP_config.h`
- `code/hbprobe/main/cmsis_dap/DAP_queue.c`
- `code/hbprobe/main/main.c`

P4-side observations:

- `DAP.c` accepts `DAP_PACKET_SIZE` up to 32768.
- DAP bulk OUT staging buffer is 4096 bytes, so 1024 and 2048 byte logical DAP packets fit.
- DAP queue memory scales as `DAP_PACKET_COUNT * DAP_PACKET_SIZE`.

## Changes Made

- `DAP_PACKET_SIZE` changed from 512 to 2048 in `code/hbprobe/main/cmsis_dap/DAP_config.h`.
- `skill/benchmark_swd_spi_openocd.py` now persists `queue_max_used` into each JSON result object, not only the console summary.

## Build / Flash

Both 1024B and 2048B experimental firmware builds completed successfully and were flashed to COM23.

Warnings remained limited to existing unused PSRAM benchmark variables/functions in `main.c`.

## Benchmark Results

Command:

```text
python skill\benchmark_swd_spi_openocd.py --io-mode dedicated --adapter-khz 10000 --size 65536 --profile-div 1 --timeout 60 --out <result.json> --work-dir <work-dir>
```

| DAP packet size | Write MB/s | Read MB/s | Verify | USB/DAP packets | Queue max used | DAP_Transfer count/avg/max req | DAP_TransferBlock count/avg/max req | Avg packet inter-gap |
|---:|---:|---:|---|---:|---:|---|---|---:|
| 512 | 0.5656 | 0.5845 | OK | 427 | 4 | 263 / 58 / 175 | 144 / 125 / 126 | 258.09 us |
| 1024 | 0.6040 | 0.5931 | OK | 298 | 4 | 262 / 114 / 255 | 16 / 212 / 213 | 373.55 us |
| 2048 | 0.6013 | 0.6083 | OK | 283 | 4 | 262 / 127 / 255 | 1 / 129 / 129 | 363.51 us |

Notes:

- 1024B and 2048B both work over the current USB HS bulk implementation.
- Larger logical DAP packets reduce total packet count, but the throughput improvement is small.
- `DAP_Transfer` remains capped at 255 requests by CMSIS-DAP command format.
- `DAP_TransferBlock` usage drops unexpectedly at 2048B because OpenOCD's queued SWD operations are often mixed commands, so the block-transfer fast path is not selected.

## Interpretation

Increasing `DAP_PACKET_SIZE` helps but does not solve the main bottleneck.

The 512B case was limited partly by response packet size for homogeneous read blocks. Moving to 1024B/2048B removes part of that limit, but the transfer stream still contains many mixed SWD commands, forcing OpenOCD to use `DAP_Transfer` rather than `DAP_TransferBlock`.

Because `DAP_ExecuteCommands` is not used by OpenOCD here, increasing firmware support for atomic commands alone will not improve this path unless OpenOCD is changed to emit them.

## Current State

Current firmware setting after this task:

```c
#define DAP_PACKET_SIZE 2048U
#define DAP_PACKET_COUNT 8U
```

The 2048B configuration is the best measured read result in this sweep, but only marginally better than 1024B. It should be treated as experimental until Keil/J-Link-style host compatibility is checked.

## Evidence Files

- Baseline 512B:
  - `skill/swd_spi_rw_benchmark/cmdhist_64k.json`
  - `skill/swd_spi_rw_benchmark/cmdhist_64k/dedicated_spi0k_adapter10000k.openocd.log`
- 1024B:
  - `skill/swd_spi_rw_benchmark/pkt1024_64k.json`
  - `skill/swd_spi_rw_benchmark/pkt1024_64k/dedicated_spi0k_adapter10000k.openocd.log`
- 2048B:
  - `skill/swd_spi_rw_benchmark/pkt2048_64k.json`
  - `skill/swd_spi_rw_benchmark/pkt2048_64k/dedicated_spi0k_adapter10000k.openocd.log`

## Next Step

Stop tuning SWD bit timing for now. The next useful task is OpenOCD-side queue packing:

1. Add diagnostics in `openocd-hb` to classify why queued operations are split or marked `swd_cmds_differ`.
2. For memory read/write bursts, check whether OpenOCD can keep longer homogeneous `DAP_TransferBlock` windows.
3. Evaluate adding a CMSIS-DAP `DAP_ExecuteCommands` emitter in OpenOCD for mixed SWD command sequences.
4. Separately verify whether Keil accepts `DAP_PACKET_SIZE=2048`; if not, make packet size selectable by build option or vendor command.
