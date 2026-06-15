# LA PRLE Internal Block Builder

Date: 2026-06-16

Base commit: `1908991 tools: add dsview decoder presets to sr converter`

## Goal

Reduce 40 MHz PRLE product-path overflow by avoiding many tiny PSRAM/DMA2D writes. The encode path now accumulates PRLE frames into one internal DMA-capable fixed block and flushes the full block to PSRAM only when the block is finalized.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`

## Implementation

- Added `psram_block_staging`, allocated as one fixed PRLE block in internal DMA-capable RAM:
  - alignment: `HBPROBE_LA_CACHE_LINE_SIZE`
  - caps: `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`
  - size: current fixed PSRAM block size, 65024 bytes in these tests
- `hbprobe_la_prle_append_frame_to_block()` now copies each compressed frame into the internal staging block instead of immediately writing it to PSRAM.
- `hbprobe_la_prle_finalize_block()` now:
  - writes the fixed block header into the staging block
  - zero-pads unused payload bytes
  - flushes the full fixed block to PSRAM in one `hbprobe_la_prle_copy_to_psram()` call
  - marks the block READY only after the full-block PSRAM copy succeeds
- Host protocol and fixed block header format did not change.

Timing counter note:

- `psram_write_avg_us/max_us` now stays near zero for normal appended frames because append is an internal RAM copy.
- `dma2d_write_avg_us/max_us` is the useful full-block PSRAM flush timing.

## Build And Flash

- `idf.py build`: passed
- `idf.py -p /dev/cu.usbmodem11101 flash`: passed

## Test Results

### PRLE 20 MHz, Direct Internal Pair, 16 Channels

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 20000000 \
  --active-channels 16 \
  --seconds 0.02 \
  --payload-bytes 196608 \
  --psram-buffer-bytes 1048576 \
  --quiet --timeout-ms 10000
```

Result:

| Field | Value |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| direct_edata_out_of_range_count | 0 |
| raw_queue_high_watermark | 1 / 6 |
| frame_count | 24 |
| encode_avg_us / max_us | 258 / 477 |
| total_avg_us / max_us | 265 / 583 |
| dma2d_write_count | 1 |
| dma2d_write_avg_us / max_us | 619 / 619 |
| fixed block header readback | OK |

### PRLE 40 MHz, Direct Internal Pair, 16 Channels, 1 MB Target

| Field | Value |
|---|---:|
| target_bytes | 1048576 |
| raw_bytes_encoded | 1048576 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| raw_queue_high_watermark | 2 / 6 |
| frame_count | 32 |
| encode_avg_us / max_us | 295 / 729 |
| total_avg_us / max_us | 304 / 790 |
| dma2d_write_count | 1 |
| dma2d_write_avg_us / max_us | 626 / 626 |
| fixed block header readback | OK |

### PRLE 40 MHz, Direct Internal Pair, 16 Channels, 4 MB Target

| Field | Value |
|---|---:|
| target_bytes | 4194304 |
| raw_bytes_encoded | 4194304 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| raw_queue_high_watermark | 2 / 6 |
| frame_count | 128 |
| encode_avg_us / max_us | 280 / 735 |
| total_avg_us / max_us | 284 / 807 |
| dma2d_write_count | 1 |
| dma2d_write_avg_us / max_us | 604 / 604 |
| fixed block header readback | OK |

### PRLE 40 MHz, Direct Internal Pair, 16 Channels, 8 MB Target

| Field | Value |
|---|---:|
| target_bytes | 8388608 |
| raw_bytes_encoded | 8388608 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| raw_queue_high_watermark | 2 / 6 |
| frame_count | 256 |
| encode_avg_us / max_us | 269 / 667 |
| total_avg_us / max_us | 272 / 720 |
| dma2d_write_count | 1 |
| dma2d_write_avg_us / max_us | 623 / 623 |
| fixed block header readback | OK |

Previous 40 MHz product-path runs overflowed because every small PRLE frame carried PSRAM/DMA2D write overhead. After batching, 40 MHz 1/4/8 MB targets all completed without overwrite risk or raw queue overflow.

## Normal Streaming Regression

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 \
  --seconds 1 \
  --quiet --timeout-ms 10000
```

First run showed the known intermittent startup pressure:

- `rx_overflow=2`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=8/8`

Clean retry passed:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=10/32`

The code changed in this patch is limited to the PRLE PSRAM fixed-block path, not the normal streaming path.

## Conclusion

Batching PRLE frames in internal DMA RAM before PSRAM flush removes the dominant per-frame PSRAM write overhead. The current direct-internal-pair PRLE path can now handle 40 MHz x 16ch bounded captures for at least 8 MB of raw input with no raw overflow or descriptor overwrite risk on the tested SPI-like pattern.

The next product-path optimization should be the async PSRAM writer only after adding USB readout pressure, because the current synchronous single flush is already enough for highly compressible PRLE blocks but may become visible when mixed RAW/RLE blocks fill fixed PSRAM blocks more frequently.
