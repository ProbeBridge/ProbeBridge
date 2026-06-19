# LA HBView CLI Capture Wrapper - 2026-06-19

## Scope

Goal: add a CLI-first HBView integration path before GUI work.

This patch does not change firmware or LA capture internals. It wraps the existing `la-capture-auto` product governor and writes stable artifacts plus a product summary JSON.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## New Command

```bash
hbprobe_bulk.py la-hbview-capture \
  --sample-rate <Hz> \
  --hbview-output-dir capture \
  --capture-name <name> \
  [existing la-capture-auto options]
```

The wrapper sets fixed output paths:

- `<name>.json`
- `<name>.raw` for raw-buffer mode
- `<name>.prle` for PRLE mode
- `<name>.sr`
- generated `.dsl` via `skill/sr_to_dsview_fast.py` when available
- trigger-window artifacts when `--trigger pc` is supplied

It leaves capture routing to `la-capture-auto`:

- high-entropy input -> direct PSRAM raw-buffer capture
- low-entropy input -> PRLE PSRAM stream

## Trigger

The wrapper does not force trigger mode by default. HBView or CLI users should request PC-side trigger explicitly:

```bash
--trigger pc --trigger-channel <0..15> --edge rising|falling|either
```

This avoids accidentally treating the parser's default `post_samples` as a trigger request.

## Summary Contract

The output JSON uses the unified product schema:

```text
schema = hb_la_product_summary
schema_version = 1
```

HBView should consume:

- `selected_mode`
- `result_class`
- `overflow_class`
- `recommended_action`
- `trigger`
- `artifacts`

The wrapper prints a final concise line:

```text
hbview-capture-result: class=... mode=... overflow=... action=... summary=...
```

## Tests

Static checks:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
hbprobe_bulk.py --help | rg "la-hbview-capture|hbview-output-dir|capture-name"
```

Result: pass.

Import smoke:

```text
hbview-cli-import-smoke: ok
```

Hardware smoke:

```bash
tb: walking16 20000000 1 0
hbprobe_bulk.py la-hbview-capture \
  --sample-rate 20000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --seconds 0.005 \
  --target-bytes 262144 \
  --entropy-probe-bytes 262144 \
  --hbview-output-dir capture/hbview_smoke_20260619 \
  --capture-name hbview_walking16_20m_smoke2 \
  --trigger pc --trigger-channel 0 --edge rising \
  --pre-samples 32 --post-samples 128 \
  --no-active-status-poll \
  --quiet --timeout-ms 10000
```

Result:

- selected mode: `block-worker-prle-usb-stream`
- result class: `streaming_live`
- overflow class: `none`
- PRLE decode: `8 blocks`, `8 frames`, `129024 samples`, `frame_seq_errors=0`
- trigger: PC-side channel 0 rising edge, sample 2
- PRLE USB submit/complete: `8/8`
- no raw/encode/psram overflow

Artifact check from summary JSON:

```text
dsl_output True
prle_output True
sr_output True
trigger_dsl_output True
trigger_json_output True
trigger_raw_output True
trigger_sr_output True
```

## Fix During Test

The first smoke exposed an artifact path mismatch: `write_sigrok_sr()` prefixes names with `hb_`, so the auto summary initially reported the requested `.sr` path instead of the actual generated path. The wrapper now uses the child PRLE product summary artifacts, which contain the actual written paths.

## Conclusion

`la-hbview-capture` is ready as the CLI contract for HBView's first integration step. HBView can invoke this command and load files from the `artifacts` object in the summary JSON.

## Next

Run PRLE bounded-full tests against the 30 MiB product ring and verify upload-after-stop ordering/completeness.
