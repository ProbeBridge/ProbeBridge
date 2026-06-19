# LA Failure Guidance - 2026-06-19

## Scope

Goal: make LA failure/result messages actionable for CLI and HBView.

This patch is host-side only. Firmware capture paths are unchanged.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

The unified product summary now includes:

```text
user_message
```

The CLI now prints:

```text
capture-guidance: class=... overflow=... action=... message='...'
```

The guidance is emitted from:

- direct raw-buffer capture
- direct PRLE benchmark/product stream
- `la-capture-auto`
- `la-hbview-capture`

## Guidance Classes

PRLE realtime pressure:

```text
Lower sample rate, reduce active channel pairs, or force high-activity pairs to RAW.
For high-entropy signals, use direct raw-buffer bounded capture.
```

Raw front-end pressure:

```text
Lower sample rate or check external clock/input signal integrity.
```

Bounded-full:

```text
Capture storage reached its configured depth and stopped cleanly.
Saved data is valid; upload/readout can continue.
```

Internal/device errors:

```text
Retry after LA reset and report firmware logs if reproducible.
```

## Tests

Static check:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result: pass.

Synthetic guidance check:

```text
prle-enc encoder_overflow lower_sample_rate_reduce_channels_or_force_more_pairs_raw
raw-front front_end_overflow lower_sample_rate_or_check_input_clock
full none capture_depth_exceeded_upload_saved_data
```

Result: pass.

## Conclusion

LA CLI/HBView summaries now carry both machine-readable `recommended_action` and human-readable `user_message`. This closes the current product-loop requirement that failures should tell users whether to lower sample rate, reduce channels, force more pairs to RAW, use raw-buffer bounded capture, or treat the event as an internal error.
