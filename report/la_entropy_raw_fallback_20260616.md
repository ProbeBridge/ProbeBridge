# LA PRLE Entropy Raw Fallback

Date: 2026-06-16

Base commit: `4a250d9 report: retest 16ch channel-major rle feasibility`

## Goal

Implement the product-path behavior for high-entropy PRLE data:

- if a 2-channel pair is not worth encoding as u64 RLE, keep it as RAW pair payload instead of rejecting the frame;
- write mixed RAW/RLE PRLE frames to the PSRAM fixed-block ring;
- when the PSRAM ring fills, request capture stop and leave finalized blocks available for PC drain;
- keep normal LA streaming, RAW pack kernels, BitScrambler, and USB aggregation unchanged.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `capture/la_entropy_raw_fallback_20260616/README.md`
- `capture/la_entropy_raw_fallback_20260616/pwm_prle_blocks.bin`
- `capture/la_entropy_raw_fallback_20260616/pwm_prle.sr`
- `capture/la_entropy_raw_fallback_20260616/spi_prle_blocks.bin`
- `capture/la_entropy_raw_fallback_20260616/spi_prle.sr`

## Implementation

PRLE direct-internal-pair now encodes each 2-channel pair independently:

- first try `WORD_RLE` over u64 words from the 16ch/4-sample group-major layout;
- if RLE aborts or grows to `>= group_count`, emit `RAW` pair payload;
- RAW pair payload is one byte per 4-sample group for that pair, copied directly from the BitScrambler layout with stride 8;
- the same PRLE pair frame can contain mixed `WORD_RLE` and `RAW` channel headers;
- `last_rle_mask` and `last_raw_mask` now reflect the actual pair encodings.

The direct PRLE scratch frame was increased from about 7KB to 36KB so the worst-case all-RAW 32KB input block fits in one PRLE frame.

The fixed PSRAM block append path now allows a single frame to span multiple 32KB staging chunks. This avoids increasing internal DMA staging memory.

PSRAM write failure/full-ring paths now call a task-context PRLE stop request. The PRLE stop task is created for every PRLE run, not only target-byte runs, so a PSRAM-full condition can stop capture cleanly.

PC decode support was extended:

- `LA_ENCODING_RAW = 0`
- PRLE pair RAW payload decode reconstructs 16-bit sigrok samples from the pair byte stream.

## Tests

Build:

```text
idf.py -C code/hbprobe build
PASS
```

Flash:

```text
idf.py -C code/hbprobe -p /dev/cu.usbmodem11301 flash
PASS
```

### Low-Entropy PWM PRLE

Command used PWM source on GPIO26..29 and 40MHz direct-internal-pair PRLE capture.

Key result:

| Field | Result |
|---|---:|
| target_bytes | 1,048,576 |
| direct_completed_blocks / encoded | 32 / 32 |
| raw_overflow / encode_overflow / psram_overflow | 0 / 0 / 0 |
| rle_frame_count / raw_frame_count | 32 / 0 |
| last_rle_mask / last_raw_mask | `0x00ff` / `0x0000` |
| host decode | PASS, `.sr` written |

### SPI PRLE

Current hardware SPI source is still compressible by pair-u64 RLE.

| Field | Result |
|---|---:|
| target_bytes | 1,048,576 |
| direct_completed_blocks / encoded | 32 / 32 |
| raw_overflow / encode_overflow / psram_overflow | 0 / 0 / 0 |
| rle_frame_count / raw_frame_count | 32 / 0 |
| last_rle_mask / last_raw_mask | `0x00ff` / `0x0000` |
| host decode | PASS, `.sr` written |

### Host RAW Pair Decode Self-Test

A constructed PRLE frame containing one RAW pair channel decoded successfully:

```text
decoded [3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0] 8 1
raw_pair_decode_ok
```

This validates the PC-side RAW pair decoder. A real high-entropy hardware source will be added in the next counter-output task.

### PSRAM-Full Stop

Forced a small 64KB PRLE PSRAM ring with a large target.

| Field | Result |
|---|---:|
| psram_buffer_bytes | 65,536 |
| psram_block_count | 1 |
| psram_block_overflow_count | 1 |
| psram_overflow | 2 |
| stop_requested / stop_completed | 1 / 1 |
| raw_overflow / encode_overflow | 0 / 0 |
| finalized ready block | 1 |

The command intentionally exited non-zero because overflow was forced; the firmware state is the expected behavior.

### Normal 5MHz Streaming Regression

First run had an intermittent small `rx_overflow=3`, matching the already known 5MHz occasional raw-ring pressure. Clean retry passed:

| Field | Result |
|---|---:|
| sample_rate | 5MHz |
| rx_overflow / comp_overflow / usb_overflow | 0 / 0 / 0 |
| raw_ring_high_watermark | 3 / 8 |
| comp_ring_high_watermark | 7 / 32 |
| PC throughput | 11.14 MB/s |

## Current Limitation

Worst-case all-RAW pair PRLE frame is about 32.9KB, so only one such frame fits in the current 65,024-byte fixed USB block after headers. The fixed-block USB stream sends the whole block including padding, so high-entropy drain is functionally correct but not bandwidth-efficient yet.

Next product patch should make PRLE USB block transmission length-aware or pack smaller raw chunks so two frames fit per USB block.

## Conclusion

The PRLE direct path no longer treats high entropy as encode failure. It has an explicit mixed RAW/RLE frame path and PSRAM-full stop behavior. Low-entropy RLE and normal 5MHz streaming remain functional. The next task should generate a real counter/high-entropy test source on the loopback IOs to exercise firmware RAW fallback with actual sampled data.
