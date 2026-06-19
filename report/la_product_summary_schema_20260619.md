# LA Product Summary Schema - 2026-06-19

## Scope

Goal: unify user-facing LA capture summaries before HBView integration.

This patch does not change firmware, PARLIO, BitScrambler, PRLE encoding, USB streaming, or capture protocol. It only changes host-side result construction in `hbprobe_bulk.py`.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Schema

Added `LA_PRODUCT_SUMMARY_SCHEMA_VERSION = 1` and a shared summary builder:

```python
la_product_summary(...)
```

Every product summary now exposes these stable fields:

- `schema`
- `schema_version`
- `command`
- `selected_mode`
- `result_class`
- `overflow_class`
- `recommended_action`
- `decision_reason`
- `sample_rate_hz`
- `active_channels`
- `requested_target_bytes`
- `target_bytes`
- `storage_bytes`
- `captured_bytes`
- `readout_bytes`
- `rates`
- `overflows`
- `trigger`
- `artifacts`

The existing legacy fields are preserved for compatibility. Raw-buffer direct capture now includes `product_summary` in its result object. `la-capture-auto` writes the unified fields at top level. Direct PRLE benchmark writes the unified schema when `--summary-json` is supplied and also attaches it to status as `product_summary`.

## Mode Mapping

Raw-buffer mode:

```text
selected_mode = direct-psram-raw-buffer
```

PRLE product stream:

```text
selected_mode = block-worker-prle-usb-stream
```

## Overflow Classification

The schema distinguishes:

- `none`
- `front_end_overflow`
- `front_end_or_queue_overflow`
- `encoder_overflow`
- `capture_storage_overflow`
- `usb_transfer_error`
- `internal_device_error`
- `capture_incomplete`
- path-specific fallback classes

This lets HBView show actionable advice instead of treating all failures as generic capture failure.

## HBView Artifacts

The `artifacts` object records:

- raw output
- sigrok `.sr`
- DSView `.dsl`
- PRLE raw block output
- trigger-window raw/sr/dsl/json outputs

This is intended as the first stable CLI contract for HBView. GUI integration can call the CLI, read summary JSON, then load the listed artifacts.

## Tests

Static check:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result: pass.

Schema smoke:

- imported `hbprobe_bulk.py`;
- built one synthetic raw-buffer product summary;
- built one synthetic PRLE product summary;
- asserted the required common fields exist.

Result:

```text
product-summary-schema-smoke: ok
```

## Conclusion

The LA host tool now has a common product summary schema for raw-buffer and PRLE paths. Existing scripts remain compatible because legacy fields are still emitted.

## Next

Proceed to HBView CLI integration: add a stable command wrapper/output mode that HBView can call directly before GUI work starts.
