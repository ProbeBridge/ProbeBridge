# LA PC Trigger Window Extraction

Date: 2026-06-19

## Goal

Implement product-path D15 coarse trigger handling where firmware only records/stops on a coarse GPIO edge, and the PC reads the bounded raw buffer, searches decoded samples, and emits a sample-accurate pre/post trigger window.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

## Implementation

- `la-capture-raw-buffer` now supports PC-side trigger window extraction for `--trigger gpio`.
- `la-capture-auto` high-entropy/raw-buffer path reuses the same trigger-capable raw-buffer capture and now records `trigger_info` in its summary JSON.
- The PC reads the safe bounded raw-buffer window, decodes `16x4` BitScrambler group-major data into 16-bit sample words, and scans the trigger channel edge.
- The search still scans from the start of readback, but uses `gpio_trigger_bytes_snapshot` as a coarse anchor:
  - `search_start = firmware_snapshot_sample - pre_samples - trigger_search_margin_samples`
  - select the first matching edge at or after `search_start`
  - record `first_edge_sample`, `search_start_sample`, and `selected_by` for audit
- Trigger cropped outputs are written beside the full capture:
  - `_trigger.raw`
  - `_trigger.sr`
  - `_trigger.dsl`
  - `_trigger.json`
- Firmware coarse stop post window is increased by `2 * trigger_search_margin_samples` when PC trigger search is enabled. This keeps enough samples after the PC-selected precise edge.
- Added workflow command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py gray16-trigger-capture
```

## Validation

Syntax checks:

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `python3 -m py_compile skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`: pass

Manual Gray16 + D15 trigger tests:

| Rate | Result | rx_overflow | edata OOR | Gray errors | Trigger count | Trigger sample | Firmware snapshot | Delta samples | Trigger window |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 10MS/s | pass | 0 | 0 | 0 | 1 | 50543 | 49148 | 1395 | 1024 pre / 4096 post |
| 20MS/s | pass | 0 | 0 | 0 | 1 | 40948 | 32764 | 8184 | 1024 pre / 4096 post |
| 40MS/s | pass | 0 | 0 | 0 | 1 | 87291 | 91996 | -4705 | 1024 pre / 4096 post |

Representative output files:

- `capture/hb_gray16_sample_10000k_20260619_032828_trigger.dsl`
- `capture/hb_gray16_sample_20000k_20260619_032855_trigger.dsl`
- `capture/hb_gray16_sample_40000k_20260619_032913_trigger.dsl`

Workflow smoke test:

- `gray16-trigger-capture --sample-rate 10000000 --prefix smoke_trigger_10m_reset`: pass
- Output: `capture/la_gray16_trigger_20260619/hb_smoke_trigger_10m_reset_trigger.dsl`

## Notes

- A `--no-reset-first` workflow smoke run after prior high-speed tests produced Gray validation errors despite zero overflow. The default workflow intentionally resets back to the app first, and the reset-first run passed.
- This patch does not implement firmware sample-accurate trigger search. Firmware remains coarse GPIO trigger plus bounded raw buffer stop; sample-accurate edge selection is done on PC.
- The current trigger window extraction supports the `16x4` raw layout.

## Next Work

- Reuse this PC-side trigger window output in any future higher-level product commands that wrap raw-buffer capture.
- Add regression tests for trigger search on non-Gray periodic data.
- Later, add optional PC-side protocol decoders and richer trigger conditions without changing the firmware capture path.
