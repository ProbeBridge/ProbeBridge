# LA Bounded Capture Governor Result Classes - 2026-06-19

## Scope

This task completes the near-term product semantics layer for LA capture result
classification. It does not change firmware sampling, RLE, RAW pack, USB
aggregation, BitScrambler, or the LA frame protocol.

The goal is to make the host-visible result unambiguous:

- `streaming_live`
- `bounded_complete`
- `bounded_full`
- `capture_overflow`

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added host-side result classifiers:

- `la_streaming_result_class()`
- `la_raw_buffer_result_class()`
- `la_prle_stream_result_class()`

Integrated output points:

- `la-capture` prints `capture-result: class=streaming_live` on clean normal
  streaming.
- `la-capture-raw-buffer` prints `raw-buffer-summary: result_class=...`.
- `la-capture-auto` prints `capture-governor-result: class=...` and writes
  `result_class` into the summary JSON.

Classification rules:

| Class | Meaning |
|---|---|
| `streaming_live` | Normal/PRLE stream completed without overflow. |
| `bounded_complete` | Direct raw-buffer bounded capture completed and requested depth fit. |
| `bounded_full` | Requested high-entropy depth exceeded safe PSRAM depth; capture was clamped and valid data remains readable. |
| `capture_overflow` | RX overflow, out-of-range DMA pointer, buffer overflow, unsafe readback, physical overwrite, or incomplete capture. |

## Tests

### A. High-Entropy Bounded Complete

Command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --target-bytes 524288 \
  --payload-bytes 4194304 \
  --rx-bytes 32768 \
  --entropy-probe-bytes 65536 \
  --entropy-threshold-x1000 999999999 \
  --summary-json capture/hb_governor_bounded_complete_20260619.json \
  --quiet
```

Result:

- selected mode: `direct-psram-raw-buffer`
- result class: `bounded_complete`
- requested target: `524288`
- target: `524288`
- `psram_full_overflow=0`
- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- `readback_safe=1`

### B. High-Entropy Bounded Full

Command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --target-bytes 2097152 \
  --payload-bytes 4194304 \
  --rx-bytes 32768 \
  --entropy-probe-bytes 65536 \
  --entropy-threshold-x1000 999999999 \
  --summary-json capture/hb_governor_bounded_full_20260619.json \
  --quiet
```

Result:

- selected mode: `direct-psram-raw-buffer`
- result class: `bounded_full`
- requested target: `2097152`
- safe target after guard: `1048576`
- `psram_full_overflow=1`
- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- `readback_safe=1`

This is the desired product behavior: do not report the capture as failed when
high-entropy data exceeds safe bounded depth. Stop cleanly and report
`bounded_full`.

### C. Normal Streaming Regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 \
  --seconds 0.2 \
  --timeout-ms 10000 \
  --quiet
```

Result:

- result class: `streaming_live`
- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- observed PC throughput: about `11.51 MB/s`

## Conclusion

The product-level bounded capture governor now has explicit host-visible result
classes. High-entropy capture that does not fit the configured PSRAM-safe depth
is reported as `bounded_full`, not as a failed capture, while true data loss or
unsafe readback is reserved for `capture_overflow`.

This completes the current 1-4 near-term execution scope. PRLE mixed RAW/RLE
decoder validation remains outside the near-term scope per the latest decision.
