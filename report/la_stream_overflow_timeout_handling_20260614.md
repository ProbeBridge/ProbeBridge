# LA Stream Overflow Timeout Handling - 2026-06-14

## Context

The user ran normal streaming capture at 40MHz:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 \
  --seconds 0.1 \
  --timeout-ms 10000 \
  --quiet
```

The firmware started PARLIO RX and the callback path observed about 80MB/s input, but the host eventually failed with a PyUSB timeout traceback.

## Diagnosis

This is not a PARLIO RX clock limit.

Evidence from the reported status:

- `partial_bytes_per_sec` was about 79.6MB/s at 40MHz x 16ch.
- `usb_overflow=0`.
- `raw_ring_high_watermark=8/8`.
- `comp_ring_high_watermark=32/32`.
- `rx_overflow` and especially `comp_overflow` increased heavily.
- Only 32 compressed RAW frames were produced before the pipeline saturated.

The bottleneck is the normal streaming path:

```text
PARLIO partial callback -> ISR copy/raw ring -> RAW pack/encode -> comp ring -> USB aggregate -> PC
```

At 40MHz x 16ch the input is about 80MB/s before frame/header overhead. The current normal streaming path is not designed to sustain that rate. High-rate bounded tests should use direct raw-memory benchmark/readback modes instead.

## Change

Changed `code/hbprobe/tools/hbprobe_bulk.py`:

- Added adaptive LA frame read timeout.
- High-rate captures now use short timeout slices instead of waiting the full user `--timeout-ms` value for the first LA IN frame.
- `la_capture()` catches `USBTimeoutError`, stops LA cleanly, reads status, and reports a clear capture failure.
- If `rx_overflow`, `comp_overflow`, or `usb_overflow` is nonzero after stop, the tool exits with code 2 and prints a lowering-sample-rate recommendation.

No firmware behavior was changed.

## Test Results

### 40MHz Streaming Failure

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 \
  --seconds 0.1 \
  --timeout-ms 10000 \
  --quiet
```

Result:

- No Python traceback.
- Tool stopped capture and exited with code 2.
- Diagnostic:
  - `reason=LA IN timed out after 500 ms`
  - `rx_overflow=259`
  - `comp_overflow=21759`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=8`
  - `comp_ring_high_watermark=32`

### 5MHz Streaming Regression

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 \
  --seconds 0.1 \
  --timeout-ms 10000 \
  --quiet
```

Result:

- Exit code 0.
- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- PC throughput about 11.07MB/s.

## Product Implication

- Normal continuous USB streaming is currently safe around the already-tested low MHz range, not 40MHz x 16ch.
- 40MHz x 16ch is feasible as bounded raw-memory capture/readback, not as the current normal streaming mode.
- The next product-facing change should reject or warn on streaming sample rates above the measured pipeline limit before capture starts, while keeping raw-memory benchmark modes available for burst tests.
