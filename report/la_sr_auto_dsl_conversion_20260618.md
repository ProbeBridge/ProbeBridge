# LA SR Auto DSL Conversion - 2026-06-18

## Goal

When HBProbe PC tools produce a sigrok `.sr` capture, also produce a DSView `.dsl`
capture by default.

## Change

File changed:

- `code/hbprobe/tools/hbprobe_bulk.py`

Implementation:

- Added `sr_to_dsview_converter_path()`.
- Added `maybe_convert_sigrok_sr_to_dsview()`.
- `write_sigrok_sr()` now calls the DSView converter after writing the `.sr`.
- Output path is the same stem with `.dsl` suffix.
- Existing `.dsl` output is overwritten with converter `--force`.
- Converter path is fixed to the tracked workspace tool:
  - `skill/sr_to_dsview_fast.py`

This covers all current HBProbe `.sr` producers because they share
`write_sigrok_sr()`:

- `la-capture-raw-buffer --sr-output`
- `la-parlio-rle-psram-bench --sr-output`
- `la-capture-auto` when it selects either SR-producing path
- `la-raw-to-sr`

## Failure Behavior

If the converter is missing or conversion fails:

- `.sr` generation still succeeds.
- The tool prints a warning/error to stderr.
- The failed `.dsl` conversion does not abort capture.

## Validation

Syntax check:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py skill/sr_to_dsview_fast.py
```

Functional test:

```bash
rm -f /tmp/hbprobe_auto_dsl_test.sr /tmp/hbprobe_auto_dsl_test.dsl
python3 code/hbprobe/tools/hbprobe_bulk.py la-raw-to-sr \
  --input capture/counter_mapping_20260618/gray16_ext1m_neg.raw \
  --sr-output /tmp/hbprobe_auto_dsl_test.sr \
  --sample-rate 1000000
```

Result:

- `/tmp/hbprobe_auto_dsl_test.sr` created.
- `/tmp/hbprobe_auto_dsl_test.dsl` created automatically.
- Converter printed:
  - `dsview-dsl: output=/tmp/hbprobe_auto_dsl_test.dsl`

Firmware was not rebuilt because this is a host-tool-only change.
