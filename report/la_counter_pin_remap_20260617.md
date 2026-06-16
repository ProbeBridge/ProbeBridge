# LA counter pin remap - 2026-06-17

## Reason

`GPIO7/GPIO8` are reserved by the MIPI interface and cannot be used for the
remaining counter/LA loopback bits. `GPIO51` is also removed from the LA test
mapping.

The user supplied the replacement wiring:

- `GPIO13 -> GPIO52`
- `GPIO14 -> GPIO53`
- `GPIO15 -> GPIO54`
- `GPIO12 -> GPIO11` for D15

The earlier D9 failure was traced to a loose `GPIO21 -> GPIO48` wire. After
the wire was fixed, D9 toggled normally.

## Firmware Mapping

LA input channel mapping is now:

| LA channel | Input GPIO |
|---:|---:|
| D0 | GPIO39 |
| D1 | GPIO40 |
| D2 | GPIO41 |
| D3 | GPIO42 |
| D4 | GPIO43 |
| D5 | GPIO44 |
| D6 | GPIO45 |
| D7 | GPIO46 |
| D8 | GPIO47 |
| D9 | GPIO48 |
| D10 | GPIO49 |
| D11 | GPIO50 |
| D12 | GPIO52 |
| D13 | GPIO53 |
| D14 | GPIO54 |
| D15 | GPIO11 |

Counter pattern output mapping is now:

| Counter bit | Output GPIO | LA input |
|---:|---:|---:|
| 0 | GPIO26 | GPIO39 |
| 1 | GPIO27 | GPIO40 |
| 2 | GPIO28 | GPIO41 |
| 3 | GPIO29 | GPIO42 |
| 4 | GPIO30 | GPIO43 |
| 5 | GPIO31 | GPIO44 |
| 6 | GPIO32 | GPIO45 |
| 7 | GPIO33 | GPIO46 |
| 8 | GPIO20 | GPIO47 |
| 9 | GPIO21 | GPIO48 |
| 10 | GPIO22 | GPIO49 |
| 11 | GPIO6 | GPIO50 |
| 12 | GPIO13 | GPIO52 |
| 13 | GPIO14 | GPIO53 |
| 14 | GPIO15 | GPIO54 |
| 15 | GPIO12 | GPIO11 |

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`

## Build

`python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`

Result: passed.

The firmware was flashed with:

`python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`

## Counter12 Test

Command:

`python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py counter12-capture --prefix counter12_remap_20260617`

Output files:

- `capture/la_counter_gap_20260617/counter12_remap_20260617_40msps.sr`
- `capture/la_counter_gap_20260617/counter12_remap_20260617_40msps.dsl`
- `capture/la_counter_gap_20260617/counter12_remap_20260617_analysis.json`
- `capture/la_counter_gap_20260617/counter12_remap_20260617_skip5k_analysis.json`

Raw capture status:

| Field | Result |
|---|---:|
| rx_overflow | 0 |
| edata_out_of_range_count | 0 |
| descriptor_wrap_count | 0 |
| capture_done | 1 |
| readback_safe | 1 |

Full-window analyzer result:

| Field | Result |
|---|---:|
| transition_errors | 3 |
| long_runs | 5 |
| short_runs | 0 |

The remaining full-window errors are at the beginning of capture, before the
pattern/capture phase has settled.

Steady-state analyzer result with `--skip-samples 5000 --skip-tail-samples 1000`:

| Field | Result |
|---|---:|
| transition_errors | 0 |
| long_runs | 0 |
| short_runs | 0 |
| run_min / avg / max | 23 / 39.998 / 40 |

D9 is now active:

| Channel | Edge count | High percentage |
|---:|---:|---:|
| D9 | 26 | 48.830% |

This confirms the previous D9 issue was the loose `GPIO21 -> GPIO48` wire.

## Note

The current `counter12` payload still only increments the low 12 bits. The
new D12..D15 pins are mapped and driven by the 16-bit PARLIO TX bus, but they
are not yet dynamically toggled by this counter12 test. A separate counter16
or walking-high-bit pattern should be added to validate D12..D15 dynamically.
