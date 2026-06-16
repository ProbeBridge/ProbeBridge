# LA walking16 dynamic pin check - 2026-06-17

## Goal

Validate the remapped high LA pins dynamically after removing GPIO51 from the
LA input map:

- `GPIO13 -> LA12 / GPIO52`
- `GPIO14 -> LA13 / GPIO53`
- `GPIO15 -> LA14 / GPIO54`
- `GPIO12 -> LA15 / GPIO11`

## Implementation

Added a benchmark/test-only hardware pattern mode:

- Host name: `walking16`
- Firmware kind: `HBPROBE_LA_HW_PATTERN_KIND_WALKING16`
- PARLIO TX width: 16-bit
- Payload: 16 one-hot samples, `0x0001, 0x0002, ... 0x8000`
- Default pattern rate in workflow: 1 MHz

This avoids allocating a full 65536-entry 16-bit counter table while still
exercising every LA channel, including D12..D15, with a deterministic order.

Added workflow command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py walking16-capture
```

The command:

1. Reboots the P4 back to the app.
2. Starts `la-hw-pattern-start --hw-kind walking16`.
3. Captures a direct PSRAM raw-buffer window.
4. Writes `.sr` and `.dsl`.
5. Checks steady-state one-hot order after skipping the startup window.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

## Build And Flash

Build:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: passed.

Flash:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result: passed and returned to app.

## Test Result

Command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py walking16-capture --prefix walking16_remap_20260617
```

Output files:

- `capture/la_counter_gap_20260617/walking16_remap_20260617_raw.bin`
- `capture/la_counter_gap_20260617/walking16_remap_20260617_40msps.sr`
- `capture/la_counter_gap_20260617/walking16_remap_20260617_40msps.dsl`
- `capture/la_counter_gap_20260617/walking16_remap_20260617_analysis.json`

Capture status:

| Field | Result |
|---|---:|
| sample_rate_hz | 40,000,000 |
| pattern_hz | 1,000,000 |
| rx_overflow | 0 |
| edata_out_of_range_count | 0 |
| descriptor_wrap_count | 0 |
| capture_done | 1 |
| readback_safe | 1 |

Walking16 analyzer result after startup skip:

| Field | Result |
|---|---:|
| samples_analyzed | 520,300 |
| runs | 13,008 |
| run_min / avg / max | 25 / 39.998 / 40 |
| expected_run | 40 |
| transition_errors | 0 |
| invalid_states | 0 |
| long_runs | 0 |
| short_runs | 0 |

High-bit dynamic channel result:

| Channel | Edge count | High percentage |
|---:|---:|---:|
| D12 | 1626 | 6.250% |
| D13 | 1626 | 6.250% |
| D14 | 1626 | 6.250% |
| D15 | 1626 | 6.250% |

This validates the remapped high pins dynamically and confirms the one-hot
channel order across LA0..LA15.

## Normal LA Regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 5000000 --seconds 0.5 --timeout-ms 10000 --quiet
```

Result:

| Field | Result |
|---|---:|
| rx_overflow | 0 |
| comp_overflow | 0 |
| usb_overflow | 0 |
| throughput | about 11.28 MB/s |

## Conclusion

The current loopback wiring and firmware mapping now have a passing dynamic
16-channel order test. D12..D15 are no longer only statically mapped; they are
observed toggling in the expected one-hot sequence.
