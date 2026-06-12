# SWD GPIO phase delay autotune report - 2026-06-12

## Goal

Do not assume SWJ line reset, SWD request/write, ACK/read, and turnaround/idle share the same bitbang timing path.

This update separates GPIO bitbang delay into four runtime-selectable classes:

- `line`: `SWJ_Sequence()` line reset / SWJ switch path
- `write`: `SW_WRITE_BIT()` request, SWD_Sequence output, write data, write parity
- `read`: `SW_READ_BIT()` ACK, read data, read parity, SWD_Sequence input
- `cycle`: `SW_CLOCK_CYCLE()` turnaround and idle cycles

Runtime override selector values:

- `0`: clear all overrides
- `1`: line
- `2`: write
- `3`: read
- `4`: cycle
- `5`: set all overrides

`0xffffffff` means no override; the phase falls back to the nominal `DAP_SWJ_Clock` delay calculation.

## Implementation

Firmware:

- Added vendor requests:
  - `HBPROBE_REQ_SET_SWD_DELAY = 0x0B`
  - `HBPROBE_REQ_GET_SWD_DELAY = 0x0C`
- Added `PIN_DELAY_SWCLK()` based on direct NOP macro expansion for small delays and looped NOP for larger delays.
- Replaced the single `PIN_DELAY()` SWD path with phase-specific delay macros.
- Kept GPIO-only and SPI+GPIO SWD I/O mode selectable by vendor command.
- Removed the unused duplicated `SWD_TransferFast()` expansion to stay within binary size limits.

Scripts:

- Added `skill/autotune_swd_gpio_delay.py`.
- Extended `skill/swd_openocd_stimulus.py` with delay options.

Useful commands:

```powershell
python skill/autotune_swd_gpio_delay.py status
python skill/autotune_swd_gpio_delay.py measure --stimulus all --clock 1000000 --idle-cycles 8 --transfers 4 --samplerate 500MHz --samples 10000000 --threshold 0.9-0.9
python skill/autotune_swd_gpio_delay.py autotune --phase read_data --target-khz 1000 --clock 1000000
python skill/swd_openocd_stimulus.py --io-mode gpio --adapter-khz 1000 --line-delay 14 --write-delay 10 --read-delay 6 --cycle-delay 56
```

## Build and flash

- Build: passed with ESP-IDF 6.0.
- Flash: passed on `COM23`.
- Image size: `0xa7750`, app partition free space `0x588b0` (35%).

OpenOCD smoke test after delay overrides:

- Command: `python skill/swd_openocd_stimulus.py --io-mode gpio --adapter-khz 1000 --spi-khz 1000`
- Result: pass.
- OpenOCD reported `clock speed 1000 kHz`.
- H750 DPIDR: `0x6ba02477`.
- H750 Cortex-M7 detected.

## Baseline phase timing

Nominal `DAP_SWJ_Clock = 1 MHz`, no delay overrides:

| Phase | Median freq |
|---|---:|
| line_reset | 666.667 kHz |
| transfer-read request | 533.049 kHz |
| transfer-read turnaround host->target | 559.597 kHz |
| transfer-read ACK | 539.957 kHz |
| transfer-read read_data | 666.667 kHz |
| transfer-read read_parity | 529.381 kHz |
| transfer-read turnaround target->host | 467.946 kHz |
| transfer-read idle | 783.699 kHz |
| transfer-write request | 544.070 kHz |
| transfer-write ACK | 588.235 kHz |
| transfer-write write_data | 666.667 kHz |
| transfer-write write_parity | 512.821 kHz |
| transfer-write idle | 783.699 kHz |
| SWD_Sequence output | 645.161 kHz |
| SWD_Sequence input | 666.667 kHz |

Important note: the first write stimulus used DP ABORT as the first transaction after SWJ switch and got invalid ACK. The script now primes with an uncaptured DP IDCODE read and uses DP SELECT writes for write-phase capture.

Baseline evidence:

- `skill/captures/swd_phase_line_1000k_20260612_112247.sr`
- `skill/captures/swd_phase_transfer-read_1000k_20260612_112252.sr`
- `skill/captures/swd_phase_transfer-write_1000k_20260612_112502.sr`
- `skill/captures/swd_phase_sequence-out_1000k_20260612_112302.sr`
- `skill/captures/swd_phase_sequence-in_1000k_20260612_112308.sr`

Each `.sr` has a matching `.dsl`, `.phase.txt`, and `.phase.json` where generated after the script fix.

## Autotune result at nominal 1 MHz

Final runtime delay overrides:

```text
line_delay  = 14
write_delay = 10
read_delay  = 6
cycle_delay = 56
```

Autotune evidence:

- `skill/captures/swd_delay_autotune_read_data_1000k_20260612_112558.json`
- `skill/captures/swd_delay_autotune_write_data_1000k_20260612_112625.json`
- `skill/captures/swd_delay_autotune_idle_1000k_20260612_112702.json`
- `skill/captures/swd_delay_autotune_line_reset_1000k_20260612_112724.json`

## Final phase timing with overrides

Nominal `DAP_SWJ_Clock = 1 MHz`, overrides `line=14, write=10, read=6, cycle=56`:

| Phase | Bits | Median period | Median low | Median high | Duty | Median freq |
|---|---:|---:|---:|---:|---:|---:|
| line_reset | 128 | 1074 ns | 398 ns | 678 ns | 63.0% | 931.099 kHz |
| transfer-read request | 32 | 1400 ns | 522 ns | 828 ns | 61.3% | 714.286 kHz |
| transfer-read turnaround host->target | 4 | 1437 ns | 636 ns | 627 ns | 49.6% | 695.894 kHz |
| transfer-read ACK | 12 | 1337 ns | 773 ns | 552 ns | 41.7% | 747.943 kHz |
| transfer-read read_data | 128 | 1000 ns | 624 ns | 378 ns | 37.7% | 1000.000 kHz |
| transfer-read read_parity | 4 | 1301 ns | 822 ns | 640 ns | 43.8% | 768.640 kHz |
| transfer-read turnaround target->host | 4 | 1876 ns | 661 ns | 1252 ns | 65.4% | 533.049 kHz |
| transfer-read idle | 32 | 1000 ns | 498 ns | 502 ns | 50.2% | 1000.000 kHz |
| transfer-write request | 32 | 1376 ns | 548 ns | 802 ns | 59.4% | 726.744 kHz |
| transfer-write turnaround host->target | 4 | 1376 ns | 624 ns | 627 ns | 50.1% | 726.744 kHz |
| transfer-write ACK | 12 | 1300 ns | 774 ns | 578 ns | 42.8% | 769.231 kHz |
| transfer-write turnaround target->host | 4 | 1777 ns | 710 ns | 1278 ns | 64.3% | 562.746 kHz |
| transfer-write write_data | 128 | 1013 ns | 372 ns | 652 ns | 63.7% | 987.167 kHz |
| transfer-write write_parity | 4 | 1476 ns | 534 ns | 802 ns | 60.0% | 677.507 kHz |
| transfer-write idle | 32 | 1000 ns | 498 ns | 502 ns | 50.2% | 1000.000 kHz |
| SWD_Sequence output | 64 | 1002 ns | 373 ns | 652 ns | 63.6% | 998.004 kHz |
| SWD_Sequence input | 64 | 1026 ns | 648 ns | 378 ns | 36.8% | 974.659 kHz |

Final evidence:

- `skill/captures/swd_phase_line_1000k_20260612_112735.sr`
- `skill/captures/swd_phase_transfer-read_1000k_20260612_112740.sr`
- `skill/captures/swd_phase_transfer-write_1000k_20260612_112746.sr`
- `skill/captures/swd_phase_sequence-out_1000k_20260612_112751.sr`
- `skill/captures/swd_phase_sequence-in_1000k_20260612_112756.sr`
- `skill/captures/swd_phase_measure_summary_20260612_112759.json`

## Findings

- The user observation is confirmed. Line reset, read, write, turnaround, and idle do not share the same effective SWCLK timing.
- A single global delay tuned from line reset is not valid.
- SWD_Transfer data phases are the right calibration reference:
  - `read_data` can be tuned to 1.000 MHz at `read_delay=6`.
  - `write_data` can be tuned close to 1 MHz at `write_delay=10`.
- ACK/read parity and request/write parity remain slower than the bulk data phase even after data-phase tuning because their paths include extra GPIO direction/sample/control overhead and phase transitions.
- Turnaround target->host is still the slowest phase. Its median is about 533-563 kHz at these settings because it includes GPIO direction changes and not just two delay slots.

## Next steps

- Add a firmware-side formula table that computes `line/write/read/cycle` delay from requested `DAP_SWJ_Clock`, using the measured per-phase models instead of one global delay.
- Run the same phase measurement at 100 kHz, 500 kHz, 2 MHz, 5 MHz, and 10 MHz to fit piecewise delay models.
- For high requested SWD rates, optimize turnaround target->host and parity paths separately; they now dominate the short non-data phases.
- Keep SPI-assisted SWD separate from this GPIO-only calibration; SPI mode has a different timing model and should use its own phase captures.
