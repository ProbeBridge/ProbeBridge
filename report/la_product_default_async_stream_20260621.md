# LA Product Default Async Stream

Date: 2026-06-21

## Goal

Make the product PRLE capture path use the already validated asynchronous USB receive path by default.

## Change

Updated `code/hbprobe/tools/hbprobe_bulk.py` only.

- Added product defaults:
  - `LA_PRLE_PRODUCT_ASYNC_STREAM_CHUNK_SIZE = 65536`
  - `LA_PRLE_PRODUCT_ASYNC_DEPTH = 8`
- `la-product-capture` / product governor now sets:
  - `prle_async_stream = true`
  - `stream_chunk_size = 65536` when the user did not override it
  - `async_depth = 8` when the user did not override it
- Runtime log now prints:
  - `async_stream`
  - `async_depth`
  - `stream_chunk_size`

## Notes

The generic `la-parlio-rle-psram-bench` safety behavior is unchanged. Its 512-byte async fallback remains available for low-level diagnostics. The product path explicitly opts into the 64KB-class async receive path because previous CLI testing showed this is the correct mode for high-rate PRLE streaming.

No firmware, encoder, BitScrambler, PRLE frame format, or USB endpoint allocation changed.

## Verification

`python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py` passed.
