# CLI PRLE async 40MHz/7ch host diagnostics

Date: 2026-06-20

## Scope

Goal was to make host-side CLI receive long 40MHz / 7 physical channel PRLE stream reliably before porting the same receive model into HBView.

No ESP32-P4 firmware hot path was modified in this task.

## Files changed

- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added stale EP drain before PRLE stream start.
  - Added async timeout accounting instead of treating timeout as fatal.
  - Added per-endpoint ordered delivery for libusb async completions.
  - Added deferred parsing option during active streaming/drain.
  - Added bad-header and missing-sequence examples.
  - Added a conservative 512B threaded reader backend for PRLE async diagnostics.
- `code/hbprobe/tools/hb_prle_stream_rx.cpp`
  - Narrow C++/libusb diagnostic receiver for the current PRLE direct-internal-block product path.

## Test setup

Common capture:

```bash
la-capture --sample-rate 40000000 --seconds 1 \
  --active-channels 7 --enabled-channels 0,1,2,3,4,5,6 \
  --prle-async-stream --stream-ep-count 2
```

Firmware-side PRLE capture remained healthy in successful long-stream attempts:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `prle_seq_ready/submit/complete` contiguous on device
- 40MHz / 7ch produced about 2480 PRLE frames for 1s when host kept up

## Results

| Host path | Chunk | Outstanding model | Result |
| --- | ---: | --- | --- |
| Python async | 65024B | multi outstanding | Throughput enough, but missing PRLE block sequences after PSRAM ring wrap. |
| Python async | 8192B | multi outstanding | Same missing/bad-header behavior. |
| Python async | 512B | depth 8 | 0.25s can pass, 1s still misses after multiple wraps. |
| Python async | 512B | depth 1 | Clean byte stream, but host too slow; bounded full before 1s. |
| Python threaded | 512B | one reader thread per EP | Clean byte stream, but host too slow; bounded full before 1s. |
| C++ threaded | 512B | one reader thread per EP | Clean byte stream, but only 854 blocks in 1s target; bounded full likely. |
| C++ threaded | 1024B | one reader thread per EP | Throughput enough, but `missing=29`, `bad_headers=255`. |
| C++ threaded | 65024B | one reader thread per EP | Throughput enough, but `missing=46`, `bad_headers=123`. |

Representative C++ 512B result:

```text
blocks=854 seqs=854 missing=0 bad_headers=0 bytes=5586689
```

Representative C++ 65024B result:

```text
blocks=2434 seqs=2434 missing=46 bad_headers=123 bytes=16267742
```

## Interpretation

Host-only tuning found a hard tradeoff:

- 512B reads preserve PRLE byte stream integrity, but Python and simple C++ synchronous threads do not keep up with 40MHz/7ch.
- Larger reads keep up, but the received stream contains chunks starting inside PRLE frame/channel payload instead of at the `PRLB` block header. This begins after PSRAM ring wrap and is reproducible in both Python and C++.

This means the current failure is not an HBView parser issue and not only a Python async issue. The host receives enough bytes, but some bytes are not framed as valid PRLE blocks when using high-throughput bulk reads from the current device stream path.

## Likely cause

The current PRLE USB stream path submits PSRAM block pointers directly to TinyUSB/DWC2:

```c
xfer_ptr = s_prle_psram + block * s_prle_psram_block_bytes;
usbd_edpt_xfer(..., xfer_ptr, wire_len);
```

The corruption pattern is consistent with the current direct-PSRAM USB source path plus live PSRAM ring reuse/cache/DMA visibility behavior. Host-side sequence diagnostics show the device metadata marks all sequences ready/submitted/completed, but high-throughput host reads still see payload fragments without top-level PRLE headers.

## Recommendation

Request approval for the smallest firmware-side diagnostic/product fix:

- Enable the existing PRLE USB stream internal DMA bounce path:
  `HBPROBE_LA_PRLE_USB_STREAM_BOUNCE=1`
- It already copies each PRLE block from PSRAM into an internal DMA-capable USB buffer before `usbd_edpt_xfer`.
- Expected internal RAM cost is about two PRLE USB stream buffers, roughly 16KB if the current max PRLE wire frame remains about 8KB per endpoint.
- Retest 40MHz/7ch with 65024B host reads after bounce.

If bounce fixes the stream, HBView should implement the C++ receive model with:

- two LA IN endpoint readers,
- no UI work in read callbacks,
- parser and disk writer on separate queues,
- PRLE sequence validation before display.

## Build/check

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `clang++ -std=c++17 -O2 code/hbprobe/tools/hb_prle_stream_rx.cpp ...`: pass

