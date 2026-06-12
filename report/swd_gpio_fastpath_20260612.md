# SWD GPIO Zero-Delay Fast Path Report

Date: 2026-06-12

## Scope

- Investigated why requested SWD clocks above 2 MHz did not reduce GPIO bitbang delay.
- Added an automatic high-speed delay point that can reach zero delay without forcing all clocks above 2 MHz to zero.
- Added a GPIO-only zero-delay fast path and verified it with logic-analyzer captures and OpenOCD smoke tests.

## Root Cause

The previous auto-delay table ended at 2 MHz:

`{ line=11, write=5, read=6, cycle=11 }`

`hbprobe_swd_delay_auto_set()` reused the last table entry for every request at or above 2 MHz, so 5 MHz and 10 MHz never got smaller delay values.

A manual `--all-delay 0` capture before this change showed that removing NOPs alone was not enough. With the old generic path still doing delay dispatch, 10 MHz request produced only about:

| Phase | Median frequency |
|---|---:|
| line_reset | 0.95 MHz |
| request | 0.71-0.75 MHz |
| read_data | 0.95 MHz |
| write_data | 0.95 MHz |
| idle | 1.29 MHz |

Evidence:

- `skill/captures/swd_phase_transfer-read_10000k_20260612_124010.sr`
- `skill/captures/swd_phase_transfer-write_10000k_20260612_124012.sr`

## Changes

- `code/hbprobe/main/cmsis_dap/SW_DP.c`
  - Added a 10 MHz auto-delay anchor `{0, 0, 0, 0}`.
  - Kept interpolation between 2 MHz and 10 MHz, so 5 MHz uses small nonzero delay `{3, 1, 2, 3}` rather than being forced to zero.
  - Added `DAP_Data.fast_clock` recomputation when auto/manual delays change.
  - Added GPIO-only raw fast path when all effective delays are zero.
  - Optimized the fast path by skipping repeated SWDIO writes and unrolling 32-bit read/write data phases.
- `code/hbprobe/main/hbprobe_dap.h`
  - Extended delay status with `fast_clock`.
- `skill/autotune_swd_gpio_delay.py`
  - Reads the extended 64-byte delay status.
  - Includes `fast_clock` in auto-delay verification summaries.

## Verification

Build and flash:

```bash
ninja -C build
idf.py -p COM23 flash
```

Delay status after OpenOCD 10 MHz:

```json
{
  "requested_hz": 10000000,
  "effective_line_delay": 0,
  "effective_write_delay": 0,
  "effective_read_delay": 0,
  "effective_cycle_delay": 0,
  "fast_clock": 1
}
```

Final retained 10 MHz GPIO-only fast-path timing:

| Stimulus | Phase | Median frequency |
|---|---|---:|
| line | line_reset | 1.99 MHz |
| transfer-read | request | 1.33 MHz |
| transfer-read | ack | 1.27 MHz |
| transfer-read | read_data | 1.25 MHz |
| transfer-read | idle | 1.99 MHz |
| transfer-write | request | 1.33 MHz |
| transfer-write | ack | 1.33 MHz |
| transfer-write | write_data | 2.00 MHz |
| transfer-write | idle | 1.82 MHz |

Evidence:

- `skill/captures/swd_phase_line_10000k_20260612_125423.sr`
- `skill/captures/swd_phase_transfer-read_10000k_20260612_125236.sr`
- `skill/captures/swd_phase_transfer-write_10000k_20260612_125247.sr`
- `skill/captures/swd_phase_measure_summary_20260612_125425.json`
- `skill/captures/swd_phase_measure_summary_20260612_125238.json`
- `skill/captures/swd_phase_measure_summary_20260612_125249.json`

OpenOCD smoke tests all passed with `SWD DPIDR 0x6ba02477`:

| Requested adapter speed | Result | Log |
|---:|---|---|
| 1 MHz | PASS | `skill/captures/swd_gpio_fastpath_openocd_1000k_20260612.log` |
| 5 MHz | PASS | `skill/captures/swd_gpio_fastpath_openocd_5000k_20260612.log` |
| 10 MHz | PASS | `skill/captures/swd_gpio_fastpath_openocd_10000k_20260612.log` |

## Notes

- A more aggressive intermediate version reached 2 MHz read-data clocks but returned `DAP_TRANSFER_ERROR` / first ACK decode `7`; it was not retained.
- The retained version keeps 10 MHz GPIO-only operation functional, but actual SWD read phases are still far below the requested clock because each bit still requires SWCLK GPIO write, SWDIO GPIO read, data accumulation, and loop/phase control.
- Further gains likely require either a stable SPI-assisted RX path or a more specialized read sampler with a verified target timing margin.
