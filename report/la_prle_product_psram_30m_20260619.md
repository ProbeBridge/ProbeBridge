# LA PRLE product PSRAM depth report - 2026-06-19

## Base

- Base commit: `e3d06ca la: route capture through product governor`
- Goal: make the product PRLE path use at least a 30 MiB PSRAM ring by default.

## Files changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Change

The product PRLE PSRAM lower bound changed from 8 MiB to 30 MiB:

```python
LA_PRLE_PRODUCT_PSRAM_BYTES = 30 * 1024 * 1024
```

This applies to the `la-capture` product governor PRLE path:

- entropy probe uses at least 30 MiB PRLE PSRAM ring
- low-entropy `block-worker-prle-usb-stream` capture uses at least 30 MiB PRLE PSRAM ring
- explicit larger `--psram-buffer-bytes` still wins
- direct raw-buffer high-entropy payload size is unchanged

## Reason

The product behavior for high-rate LA should prioritize preserving captured samples over attempting fragile low-latency streaming. A 30 MiB PRLE ring gives substantially more burst depth before `bounded_full`, while the bounded-full logic still prevents overwrite when USB cannot drain fast enough.

## Expected depth

For 16-channel raw input, uncompressed input rate is:

| Sample rate | Raw input rate | 30 MiB raw-equivalent depth |
| ---: | ---: | ---: |
| 5 MHz | 10 MB/s | about 3.15 s |
| 20 MHz | 40 MB/s | about 0.79 s |
| 40 MHz | 80 MB/s | about 0.39 s |

With useful PRLE compression, practical capture depth is longer. If data is high entropy, `la-capture` should select direct raw-buffer bounded capture instead of PRLE streaming.

## Product target and spec reminder

Current LA product target:

- User-facing capture entry should be `la-capture` product governor, not legacy normal streaming.
- 16-channel LA should support up to 40 MHz sample-rate class on the current P4 board.
- Low-entropy data uses PRLE into PSRAM blocks and streams/drains over two LA EP IN endpoints.
- High-entropy data should use direct PSRAM raw-buffer bounded capture.
- If USB cannot drain live data fast enough, the device must preserve samples in PSRAM, stop before overwrite, report `bounded_full`, and continue uploading completed blocks.
- Legacy normal streaming remains diagnostic only.

## Tests

Checks run:

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `git diff --check`: pass

### 5 MHz product default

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
| selected mode | `block-worker-prle-usb-stream` |
| result class | `streaming_live` |
| psram_buffer_bytes | 31457280 |
| psram block count | 1912 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| psram block overflow | 0 |
| USB submit/complete | 6 / 6 |
| sorted sequence errors | 0 |

### 40 MHz product default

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
| selected mode | `block-worker-prle-usb-stream` |
| result class | `streaming_live` |
| psram_buffer_bytes | 31457280 |
| psram block count | 1912 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| psram block overflow | 0 |
| USB submit/complete | 49 / 49 |
| sorted sequence errors | 0 |

## Product note

This is a PC-side product default. It does not change firmware protocol or PSRAM allocation policy. Firmware still reports allocation failure through PRLE status if the board cannot provide the requested contiguous PSRAM block.

After allocation, the board reported about 1.7 MiB free PSRAM remaining. This is acceptable for the LA-focused product path, but future features that require large PSRAM buffers must either reuse the LA ring or explicitly stop LA first.

## Next plan

1. Add sample-continuity validation for PRLE decoded output, not only block sequence validation.
2. Make PC-side trigger search/window extraction the default trigger implementation using D15/coarse trigger metadata.
3. Test longer 40 MHz PRLE product captures until `bounded_full` and confirm upload-after-stop preserves ordered blocks.
4. Add a product-facing summary that reports effective capture depth, compression ratio, bounded-full reason, and recommended user action.
