# SWD dedicated IO default path update - 2026-06-15

## Scope

- Treat `HBPROBE_SWD_IO_DEDICATED` as the default SWD mode after initialization.
- Remove per-toggle `hbprobe_dedicated_io_fast_enabled()` checks from the SWD transfer hot path.
- Keep GPIO/SPI fallback paths available, but do not route the dedicated hot path through their generic pin macros.

## Code changes

- `code/hbprobe/main/cmsis_dap/SW_DP.c`
  - `SWD_Transfer()` now immediately dispatches to `SWD_TransferFast()` when `hbprobe_swd_io_mode_get() == HBPROBE_SWD_IO_DEDICATED`.
  - `SWD_TransferFast()` uses dedicated-only CSR helpers for SWCLK/SWDIO/OE instead of `PIN_*` macros.
  - `SWJ_Sequence()` and `SWD_Sequence()` use the dedicated-only path whenever the current IO mode is dedicated, independent of `DAP_Data.fast_clock`.
  - Effective SWD delays are cached when the adapter clock/delay override changes. The hot path no longer recomputes `HBPROBE_SWD_DELAY()` for every bit.
  - Low-frequency nonzero delays still use a compact noinline IRAM delay helper. A `delay == 1` case is handled inline, but the final 10 MHz table uses zero delay.

## Build and flash

- Build: pass.
- Flash on `COM23`: pass.
- Final image size: `0xbcc50`; app partition free: `0x433b0`.

## Final default state

`python code/hbprobe/tools/hbprobe_bulk.py swd-status`

- `io_mode = 5`
- `dedicated_enabled = 1`
- `dedicated_out_mask = 7`
- `dedicated_in_mask = 7`
- `dedicated_init_err = 0`

`python code/hbprobe/tools/hbprobe_bulk.py swd-delay`

- `requested_hz = 10000000`
- `auto_line/write/read/cycle_delay = 0/0/0/0`
- `effective_line/write/read/cycle_delay = 0/0/0/0`
- `fast_clock = 1`

## SRAM benchmark

Final default firmware, OpenOCD adapter speed 10 MHz:

- 512 KiB AXI SRAM test at `0x24000000`
- DPIDR: `0x6ba02477`
- write: `0.756821 s`, `0.693 MB/s`
- read: `0.754554 s`, `0.695 MB/s`
- verify: OK
- Result: `skill/h750_ram_rw_10000k_dedicated_default0_512k_20260615/result.json`

Final default firmware capture stimulus also passed:

- 64 KiB AXI SRAM test
- write: `0.648 MB/s`
- read: `0.695 MB/s`
- verify: OK
- Result: `skill/h750_ram_rw_10000k_dedicated_default0_capture64k_20260615/result.json`

## Waveform evidence

The final waveform recapture attempt failed because the Kingst device returned `LIBUSB_ERROR_ACCESS` / `No devices found` after the OpenOCD stimulus had completed successfully. The equivalent all-delay-zero waveform was captured immediately before changing the default table to zero, and the final firmware now has that same effective delay state by default.

Waveform files:

- SR: `skill/captures/swd_dedicated_override0_10m_64k_500m_20260615_112130.sr`
- DSView: `skill/captures/swd_dedicated_override0_10m_64k_500m_20260615_112130.dsl`
- Burst TXT: `skill/captures/swd_dedicated_override0_10m_64k_500m_20260615_112130.bursts.txt`
- Burst CSV: `skill/captures/swd_dedicated_override0_10m_64k_500m_20260615_112130.bursts.csv`

Waveform summary:

- samplerate: 500 MHz
- SWCLK rising edges: 14346
- in-burst median period: `110 ns`
- in-burst median frequency: `8.93 MHz`
- line-reset segment: `10.00 MHz`
- min observed in-burst period: `72 ns`
- inter-burst median gap: `0.522 us`
- max observed inter-burst gap: `1.305 ms`
- SWDIO stable around SWCLK rising: `14275/14346`, `99.5%`
- 64 KiB SRAM stimulus during capture: verify OK

## Root cause and conclusion

- The previous generic pin macros performed a mode check on each SWCLK/SWDIO operation. That is inappropriate once the probe has entered dedicated IO mode.
- The first dedicated-only rewrite accidentally used a noinline delay call per half cycle for `delay == 1`, which reduced the SWCLK burst median to about `8.33 MHz` and 512 KiB SRAM throughput to about `0.64 MB/s`.
- With the final zero-delay default, 512 KiB SRAM throughput is about `0.69 MB/s`, and the hot transfer function no longer references `g_hbprobe_dedicated_io_enabled`.
- Remaining throughput loss is dominated by CMSIS-DAP/OpenOCD short SWD transfers and inter-burst gaps, not per-toggle dedicated-mode checks.

## Next steps

- Keep dedicated IO as the assumed default path for SWD timing work.
- For higher throughput, the next meaningful targets are CMSIS-DAP command queue depth, OpenOCD transfer packing, and RAM-loader based flash/SRAM operations.
- If exact 10 MHz waveform matching is required for every SWD phase, calibrate per-phase line/request/ACK/read/write timing from captures instead of using one global delay.
