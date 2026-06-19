# LA capture product default report - 2026-06-19

## Base

- Base commit: `1e614ab la: stop prle capture on psram full`
- Goal: stop treating the old normal streaming path as the default user-facing LA capture mode.
- Decision: `la-capture` now routes to the product capture governor by default. The old `raw ring -> encode -> comp ring -> USB aggregate` path is kept only as legacy diagnostics.

## Files changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Behavior change

`la-capture` now does:

1. Print `la-capture-route: mode=product-auto`.
2. Run the existing entropy probe.
3. Select one product path:
   - high entropy: direct PSRAM raw-buffer bounded capture
   - low entropy: block-worker PRLE PSRAM capture with USB stream/drain

The legacy normal streaming path is still available, but only with:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture --legacy-streaming ...
```

For high raw bandwidth, legacy streaming is still guarded. Users must pass `--force-streaming` as an explicit diagnostic override.

`la-capture-pattern` remains on the legacy path because it is an older normal-streaming pattern helper, not the product high-rate LA entry.

## Important fix

The entropy probe now explicitly configures the RX clock:

```text
ctrl_la_raw_mem_set_clock(rx_clock, rx_clk_gpio, rx_sample_edge)
```

This prevents `la-capture-auto` from inheriting stale clock settings from a previous test.

For PRLE product capture, `la-capture` also raises the internal PRLE PSRAM ring to at least 8 MB:

```text
LA_PRLE_PRODUCT_PSRAM_BYTES = 8 * 1024 * 1024
```

This keeps the default user command on the already validated PRLE ring size even when the generic benchmark default remains smaller.

The product PRLE default was also changed from `direct-internal-pair` to `direct-internal-block`.

Reason:

- `direct-internal-block` is the currently verified product path.
- `direct-internal-pair` returned `ESP_ERR_INVALID_SIZE (0x104)` during start in the current configuration.
- The block-worker path starts cleanly and uses the two-worker PRLE encoder already validated in recent PRLE tests.

## Tests

### Python/static checks

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `git diff --check -- code/hbprobe/tools/hbprobe_bulk.py`: pass

### Legacy 40 MHz guard

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --legacy-streaming --sample-rate 40000000 --seconds 0.1 --quiet
```

Result:

- exit code: `2`
- rejected before capture
- message clearly says legacy streaming cannot sustain this configuration
- message recommends removing `--legacy-streaming` or using direct raw-buffer mode

### Product default, 5 MHz short run

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 --seconds 0.02 \
  --entropy-probe-bytes 65536 \
  --stream-drain-seconds 1 \
  --timeout-ms 10000 --quiet
```

Result:

| Field | Value |
| --- | ---: |
| route | `product-auto` |
| entropy decision | `rle-useful` |
| selected mode | `block-worker-prle-usb-stream` |
| result class | `streaming_live` |
| psram_buffer_bytes | 8388608 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| psram block overflow | 0 |
| USB submit/complete | 6 / 6 |
| sorted sequence errors | 0 |

### Product default, 40 MHz short run

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 --seconds 0.02 \
  --entropy-probe-bytes 65536 \
  --stream-drain-seconds 1 \
  --timeout-ms 10000 --quiet
```

Result:

| Field | Value |
| --- | ---: |
| route | `product-auto` |
| entropy decision | `rle-useful` |
| selected mode | `block-worker-prle-usb-stream` |
| result class | `streaming_live` |
| psram_buffer_bytes | 8388608 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| psram block overflow | 0 |
| USB submit/complete | 49 / 49 |
| sorted sequence errors | 0 |

## Product implication

The old normal streaming path no longer blocks LA productization. It can remain as a diagnostic path while product LA capture uses the newer governed model:

- PRLE stream when compression is useful.
- Raw-buffer bounded capture when entropy is high.
- Bounded-full result when PSRAM capture depth is exhausted.
- Explicit overflow result only for actual capture/transport failures.

## Remaining work

- Add sample continuity validation on PRLE decoded output.
- Add PC-side trigger point search and window extraction as the default trigger implementation.
- Keep legacy normal streaming available only for diagnostics unless a future product need appears.
