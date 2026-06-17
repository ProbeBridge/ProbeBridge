# CMSIS-DAP Command Histogram for Dedicated-IO SWD

Date: 2026-06-17

## Scope

This report records the CMSIS-DAP command composition seen while OpenOCD performs H750 SRAM write/read/verify through the current ESP32-P4 DAPLink v2 bulk endpoint path.

The previous LA marker capture showed:

- Low-level `SWD_Transfer` to `SWD_Transfer` gap: about 0.5 us average.
- DAP command-window gap on GPIO33 marker: about 100-145 us typical.

This task adds firmware-side counters to distinguish whether OpenOCD is issuing mostly short `DAP_Transfer`, larger `DAP_TransferBlock`, or `DAP_ExecuteCommands` atomic command batches.

## Code Changes

- `code/hbprobe/main/hbprobe_profile.h`
  - Added CMSIS-DAP command histogram fields to `hbprobe_profile_status_t`.
- `code/hbprobe/main/hbprobe_profile.c`
  - Added counters for:
    - `DAP_ExecuteCommands` subcommand count.
    - `DAP_Transfer` request count.
    - `DAP_TransferBlock` request count.
- `code/hbprobe/main/cmsis_dap/DAP.c`
  - Added `hbprobe_profile_execute_commands(cnt)` at `ID_DAP_ExecuteCommands` entry.
- `skill/benchmark_swd_spi_openocd.py`
  - Added the new profile status fields to the vendor profile parser.

No SWD hot-path timing implementation was changed by this task.

## Build / Flash

Firmware was rebuilt and flashed successfully:

```text
idf.py -C code\hbprobe build
idf.py -C code\hbprobe -p COM23 flash
```

Build warnings were limited to existing PSRAM benchmark unused-function warnings in `main.c`.

## Test Commands

```text
python skill\benchmark_swd_spi_openocd.py --io-mode dedicated --adapter-khz 10000 --size 4096 --profile-div 1 --timeout 30 --out skill\swd_spi_rw_benchmark\cmdhist_4k.json --work-dir skill\swd_spi_rw_benchmark\cmdhist_4k

python skill\benchmark_swd_spi_openocd.py --io-mode dedicated --adapter-khz 10000 --size 65536 --profile-div 1 --timeout 60 --out skill\swd_spi_rw_benchmark\cmdhist_64k.json --work-dir skill\swd_spi_rw_benchmark\cmdhist_64k
```

## Results

| Test | Write MB/s | Read MB/s | Verify | USB packets | Queue delta | DAP_Transfer count/min/avg/max req | DAP_TransferBlock count/min/avg/max req | DAP_ExecuteCommands |
|---|---:|---:|---|---:|---|---|---|---|
| 4KB SRAM | 0.3302 | 0.5485 | OK | 155 | 155/155/155 executed/popped/released | 126 / 1 / 11 / 175 | 9 / 121 / 125 / 126 | 0 |
| 64KB SRAM | 0.5656 | 0.5845 | OK | 427 | 427/427/427 executed/popped/released | 263 / 1 / 58 / 175 | 144 / 120 / 125 / 126 | 0 |

Timing summary, converted with 360 MHz CPU cycle counter:

| Test | Avg packet inter-gap | Avg packet execution | SWD transfers | Avg SWD transfer | Avg SWD gap |
|---|---:|---:|---:|---:|---:|
| 4KB SRAM | 650.42 us | 138.20 us | 2,911 | 5.514 us | 0.519 us |
| 64KB SRAM | 258.09 us | 502.29 us | 34,334 | 5.619 us | 0.506 us |

The console one-shot summary reported `queue_max_used = 4` for both runs, but this value is not currently persisted in the JSON result file.

## Interpretation

OpenOCD is using `DAP_TransferBlock` for the sustained memory phase, but each block is still only about 120-126 SWD requests. It is not using CMSIS-DAP `DAP_ExecuteCommands` atomic command batching in this path.

The firmware-side low-level SWD path is not the dominant gap:

- `SWD_Transfer` average time is about 5.6 us at 10 MHz configured SWD.
- Inter-transfer gap inside a DAP command is about 0.5 us.
- The large visible gaps are between USB/CMSIS-DAP command windows.

Therefore, the next high-value optimization is above the bitbang/dedicated-IO layer:

1. Increase effective CMSIS-DAP command-window size.
2. Confirm whether OpenOCD's CMSIS-DAP backend can use `DAP_ExecuteCommands` or deeper async command pipelining.
3. Persist `queue_max_used` into benchmark JSON, then capture long 64KB/512KB traces to prove whether queue depth is actually filled under load.
4. Compare current OpenOCD CMSIS-DAP request packing against official DAPLink multi-queue behavior in `G:\daplink_hs\daplink`.

## Evidence Files

- `skill/swd_spi_rw_benchmark/cmdhist_4k.json`
- `skill/swd_spi_rw_benchmark/cmdhist_4k/dedicated_spi0k_adapter10000k.openocd.log`
- `skill/swd_spi_rw_benchmark/cmdhist_64k.json`
- `skill/swd_spi_rw_benchmark/cmdhist_64k/dedicated_spi0k_adapter10000k.openocd.log`

## Next Step

Before changing SWD wave timing again, inspect and modify the OpenOCD CMSIS-DAP bulk path so SRAM reads/writes use larger command windows or real queued/atomic transfers. The immediate target is to reduce the DAP command-window gap, not the 0.5 us low-level `SWD_Transfer` gap.
