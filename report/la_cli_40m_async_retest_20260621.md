# LA CLI 40MHz Async Retest

Date: 2026-06-21

## Purpose

Retest 40MHz PRLE product capture with the Python CLI asynchronous USB receive path enabled. The previous sweep accidentally used the synchronous PRLE stream reader, so its USB result did not represent the already-tuned high-throughput CLI path.

Firmware was not changed in this task.

## Test Commands

First retest, async flag only:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-product-capture \
  --sample-rate 40000000 \
  --seconds 2 \
  --active-channels <N> \
  --enabled-channels <mask> \
  --product-storage-bytes 31457280 \
  --summary-json capture/cli_40m_async_sweep_20260621_211056_2s/chNN_40m_async_2s.json \
  --no-product-artifacts \
  --prle-async-stream \
  --no-active-status-poll \
  --quiet \
  --timeout-ms 30000
```

This enabled async, but the CLI safety rule changed the default 65024B stream chunk to 512B:

```python
if args.prle_async_stream and stream_chunk_size == 65024:
    stream_chunk_size = 512
    async_depth = 16
```

That path produced 50k~64k host chunks per run and was not the intended high-throughput 64KB async test.

Second retest, explicit large async chunks:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-product-capture \
  --sample-rate 40000000 \
  --seconds 2 \
  --active-channels <N> \
  --enabled-channels <mask> \
  --product-storage-bytes 31457280 \
  --summary-json capture/cli_40m_async64k_sweep_20260621_211315_2s/chNN_40m_async64k_2s.json \
  --no-product-artifacts \
  --prle-async-stream \
  --stream-chunk-size 65536 \
  --async-depth 8 \
  --stream-drain-seconds 4 \
  --no-active-status-poll \
  --quiet \
  --timeout-ms 30000
```

The target was 2s at 40MHz, i.e. 160,000,000 raw front-end bytes, which is over 5x the 30MiB PSRAM raw depth for 16ch.

## Async Flag Only, 512B Chunk Result

| Ch | Result | Raw sample window | Written | USB completed | USB B/s | Claim fail | Overflow |
|---:|---|---:|---:|---:|---:|---:|---|
| 5 | streaming_live | 2.000s | 40.87MB | 32.54MB | 7.66MB/s | 0 | none |
| 6 | streaming_live | 2.000s | 41.00MB | 32.82MB | 7.71MB/s | 0 | none |
| 7 | bounded_full | 1.739s | 40.36MB | 31.28MB | 7.35MB/s | 6 | none |
| 8 | bounded_full | 1.714s | 39.81MB | 31.33MB | 7.36MB/s | 8 | none |
| 9 | bounded_full | 1.113s | 26.79MB | 26.82MB | 5.61MB/s | 9 | none |
| 10 | bounded_full | 1.098s | 26.35MB | 26.38MB | 6.20MB/s | 0 | none |

This mode fixed the previous `submit=0` symptom, but the 512B host chunk size makes it unsuitable as the product throughput reference.

## Large-Chunk Async Result

| Ch | Result | Raw sample window | Written | USB completed | Claim fail | Overflow | Pair mix |
|---:|---|---:|---:|---:|---:|---|---|
| 5 | streaming_live | 2.000s | 40.93MB | 40.97MB | 0 | none | 1 RLE + 2 RAW |
| 6 | streaming_live | 2.000s | 40.91MB | 40.95MB | 0 | none | 1 RLE + 2 RAW |
| 7 | streaming_live | 2.000s | 46.44MB | 46.49MB | 0 | none | 2 RLE + 2 RAW |
| 8 | streaming_live | 2.000s | 46.43MB | 46.48MB | 0 | none | 2 RLE + 2 RAW |
| 9 | capture_overflow | 1.100s | 26.44MB | 26.47MB | 0 | raw_overflow=1 | 3 RLE + 2 RAW |
| 10 | bounded_full | 1.098s | 26.58MB | 26.61MB | 0 | none | 3 RLE + 2 RAW |

Notes:

- 5~8ch now complete as `streaming_live` with `psram_full_stop=0`.
- 9ch hit a single `raw_overflow` with `encode_overflow=0`, `psram_overflow=0`; this is a front-end/raw-queue long-tail failure, not USB failure.
- 10ch drains all written PRLE data but still stops early as `bounded_full`, meaning the live stream/reclaim rate during capture is not enough for this signal/policy at 10ch.
- The host/device stream no longer shows the previous `submit=0` failure. `claim_fail=0` in the large-chunk async runs.

## Why The Earlier Test Did Not Use The Tuned Path

The earlier `la-product-capture` sweep did not pass `--prle-async-stream`, so the log showed:

```text
async=0
```

The first async rerun passed `--prle-async-stream`, but because the chunk size was left at the default 65024B, the CLI intentionally switched to a 512B "safe" chunk path. That avoided the synchronous reader but did not exercise the high-throughput 64KB async path. Explicitly passing `--stream-chunk-size 65536` avoided that conversion and used the large async transfer path.

## Conclusion

The CLI asynchronous receive path is functional and materially changes the result:

- 40MHz 5~8ch mix mode can stream live for the 2s test window with no overflow.
- 40MHz 9/10ch mix mode is still not live-stable under this counter16-like signal and current policy.
- USB peak capability is not contradicted by the earlier low-throughput result; the earlier result used the wrong host receive mode.

The remaining limit for 9/10ch is not raw USB physical bandwidth alone. It is the combined live product path: PRLE output rate, PSRAM block reclaim timing, and raw queue long-tail timing.

## Next Steps

1. Make `la-product-capture` choose the large async stream path by default for PRLE streaming, or expose a product-safe preset that maps to `--prle-async-stream --stream-chunk-size 65536 --async-depth 8`.
2. Re-test 9/10ch with a longer run and a few repeats to separate rare raw-queue long tails from deterministic capacity limits.
3. For HBView, mirror the large-async CLI model: USB receive thread keeps 64KB transfers outstanding, while parsing and disk/cache writes run off the USB thread.
4. Update UI policy: 40MHz unlimited can be enabled for 5~8ch only after using the large-async receive model; 9/10ch should remain bounded or require more RAW/less MIX/lower sample rate until proven stable.
