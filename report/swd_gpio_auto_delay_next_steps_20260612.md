# SWD GPIO Auto Delay Next Steps Report

Date: 2026-06-12

## Scope

- Added firmware-side automatic GPIO bitbang delay selection when `DAP_SWJ_Clock` is received.
- Kept manual vendor delay override as highest priority. Effective order is manual override, auto table, original CMSIS-DAP fallback.
- Extended vendor delay status with requested clock, auto delays, and effective delays.
- Added cross-platform Python verification command; no PowerShell loop is needed for future runs.
- Built and flashed the ESP32-P4 firmware to COM23.

## Firmware Changes

- `code/hbprobe/main/cmsis_dap/DAP.c`
  - Calls `hbprobe_swd_delay_auto_set(clock, delay)` from `Set_DAP_Clock_Delay()`.
- `code/hbprobe/main/cmsis_dap/DAP.h`
  - `HBPROBE_SWD_DELAY()` now resolves manual override, then auto delay, then fallback.
- `code/hbprobe/main/cmsis_dap/SW_DP.c`
  - Added measured auto-delay table and interpolation.
- `code/hbprobe/main/hbprobe_dap.h`
  - Extended `hbprobe_swd_delay_status_t`.
- `skill/autotune_swd_gpio_delay.py`
  - Added `verify-auto` command for multi-clock capture and summary generation.
- `skill/swd_openocd_stimulus.py`
  - Added `--log` to save OpenOCD stdout/stderr from Python.

## Cross-Platform Commands

```bash
python skill/autotune_swd_gpio_delay.py verify-auto --clocks 100000,500000,1000000,2000000,5000000,10000000 --stimulus all --io-mode gpio --idle-cycles 8 --transfers 4 --samplerate 500MHz --samples 5000000 --threshold 0.9-0.9 --driver kingst-la2016:conn=1.12 --arm-delay 1.0 --capture-timeout 45
python skill/swd_openocd_stimulus.py --io-mode gpio --adapter-khz 1000 --clear-delay --log skill/captures/swd_auto_delay_openocd_1000k_py_20260612.log
python skill/swd_openocd_stimulus.py --io-mode gpio --adapter-khz 5000 --clear-delay --log skill/captures/swd_auto_delay_openocd_5000k_py_20260612.log
```

## Verification Artifacts

- Full JSON: `skill/captures/swd_auto_delay_verify_20260612_122852/verify_results.json`
- Full phase timing table: `skill/captures/swd_auto_delay_verify_20260612_122852/verify_summary.md`
- Waveform files: `skill/captures/*_auto_verify_*_20260612_*.sr` and matching `.dsl`
- OpenOCD logs:
  - `skill/captures/swd_auto_delay_openocd_1000k_py_20260612.log`
  - `skill/captures/swd_auto_delay_openocd_5000k_py_20260612.log`

## Key Timing Results

Median frequencies below are in kHz.

| Requested | Effective delays line/write/read/cycle | line | request | ack | read_data | write_data | idle | seq out/in |
|---:|---|---:|---:|---:|---:|---:|---:|---:|
| 100 kHz | 1632/1634/1625/1683 | 99.2 | 98.0 | 99.0 | 99.5 | 99.0 | 99.5 | 99.7/100.0 |
| 500 kHz | 197/200/199/245 | 481.7 | 386.4 | 388.2 | 476.2 | 487.8 | 481.9 | 476.2/476.2 |
| 1000 kHz | 14/10/6/56 | 952.4 | 689.7 | 713.8 | 952.4 | 998.0 | 952.4 | 952.4/952.4 |
| 2000 kHz | 11/5/6/11 | 952.4 | 714.3 | 714.3 | 950.6 | 1024.6 | 1210.7 | 950.6/952.4 |
| 5000 kHz | 11/5/6/11 | 952.4 | 714.3 | 740.2 | 950.6 | 1024.6 | 1212.1 | 952.4/952.4 |
| 10000 kHz | 11/5/6/11 | 952.4 | 707.7 | 734.2 | 931.1 | 1024.6 | 1210.7 | 952.4/952.4 |

## OpenOCD Smoke

- `adapter speed 1000 kHz`: passed, `SWD DPIDR 0x6ba02477`, STM32H750 AP and CPU examination succeeded.
- `adapter speed 5000 kHz`: passed, `SWD DPIDR 0x6ba02477`, STM32H750 AP and CPU examination succeeded.

## Findings

- The auto table makes 100 kHz accurate and keeps 500 kHz data phases close to target.
- GPIO bitbang cannot physically honor 2/5/10 MHz requested clocks in the current hot path. It saturates around 0.95 to 1.02 MHz for read/write data and around 0.7 MHz for request/ACK.
- Request/ACK/turnaround are slower than steady data bits because they include direction changes and shorter phase groups. A single global delay cannot make all SWD phases exact.
- SPI-assisted SWD should remain separate from this GPIO table. The next real speed step is to stabilize SPI RX/AP-DP transfers or restructure grouped GPIO bit output/input paths, not to further reduce NOP delay.
