# LA PRLE Async PSRAM Writer

Date: 2026-06-16

Base commit: `55e2548 la: batch prle frames before psram flush`

## Goal

Move PRLE fixed-block PSRAM flush out of the encode task. The encode task should fill an internal staging block and enqueue it, while a dedicated writer task performs the DMA2D/PSRAM copy and marks the PSRAM block ready after the copy completes.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`

## Implementation

- Added two internal DMA-capable PRLE staging slots.
- Added free/ready queues for staging slot ownership.
- Added `la_prle_wr` writer task pinned to core 0.
- `hbprobe_la_prle_begin_block()` now claims both:
  - one PSRAM fixed block
  - one internal staging slot
- `hbprobe_la_prle_finalize_block()` now:
  - writes the block header into the staging slot
  - zero-pads the remaining payload space
  - marks the PSRAM block `IN_FLIGHT`
  - enqueues the staging slot to the writer task
- The writer task:
  - copies the whole staging block to PSRAM using the existing DMA2D path
  - marks the PSRAM block `READY` only after successful copy
  - updates `dma2d_write_count`, `psram_block_finalized_count`, and header write counters
  - returns the staging slot to the free queue
- Stop now waits for the encode task first, then waits for the writer task to drain before checksum/readback and buffer release.
- Host protocol and PRLE block header format did not change.

## Block Size Adjustment

The first implementation attempted two full 65024-byte internal staging slots. Start failed with `ESP_ERR_NO_MEM`:

- `last_error=257`
- internal free: about 150 KB
- largest internal free block: about 86 KB

Two 65024-byte aligned internal DMA allocations do not fit the current fragmented internal heap. To keep true two-slot async ownership, the PRLE fixed block size was changed to 32768 bytes:

- staging slots: `2 x 32768` internal DMA bytes
- PSRAM block header remains 64 bytes
- PRLE payload per block: 32704 bytes
- host reads the actual `block_bytes` field from the header/status

This is a product-path tradeoff: it preserves async writer semantics now, while a future internal RAM cleanup or static LA memory reservation can restore 65024-byte USB-sized blocks.

## Build And Flash

- `idf.py build`: passed
- `idf.py -p /dev/cu.usbmodem11101 flash`: passed

## Test Results

### 20 MHz, 16ch, Direct Internal Pair

| Field | Value |
|---|---:|
| block_bytes | 32768 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| raw_queue_high_watermark | 1 / 6 |
| frame_count | 24 |
| dma2d_write_count | 1 |
| dma2d_write_avg_us / max_us | 699 / 699 |
| psram_block_finalized_count | 1 |
| header_writes / errors | 1 / 0 |
| first block header readback | OK |

### 40 MHz, 16ch, 1 MB Target

| Field | Value |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| raw_queue_high_watermark | 2 / 6 |
| frame_count | 32 |
| dma2d_write_count | 1 |
| dma2d_write_avg_us / max_us | 690 / 690 |
| psram_block_finalized_count | 1 |
| header_writes / errors | 1 / 0 |

### 40 MHz, 16ch, 4 MB Target

| Field | Value |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| raw_queue_high_watermark | 2 / 6 |
| frame_count | 128 |
| dma2d_write_count | 1 |
| dma2d_write_avg_us / max_us | 683 / 683 |
| psram_block_finalized_count | 1 |
| header_writes / errors | 1 / 0 |

### 40 MHz, 16ch, 8 MB Target

| Field | Value |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| raw_queue_high_watermark | 3 / 6 |
| frame_count | 256 |
| psram_block_frame_split_count | 1 |
| dma2d_write_count | 2 |
| dma2d_write_avg_us / max_us | 449 / 749 |
| psram_block_finalized_count | 2 |
| header_writes / errors | 2 / 0 |

Manual second-block header readback at offset 32768:

| Field | Value |
|---|---:|
| sequence | 1 |
| block_idx | 1 |
| flags | 3 |
| block_bytes | 32768 |
| payload_bytes | 24640 |
| frame_count | 110 |
| raw_bytes_encoded | 8388608 |

`flags=3` confirms final + stop on the second block.

## Normal Streaming Regression

Normal 5 MHz streaming remains unchanged by this patch.

First run showed the known intermittent startup queue pressure:

- `rx_overflow=2`
- `comp_overflow=0`
- `usb_overflow=0`

Clean retry passed:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=16/32`

## Conclusion

The PRLE product path now has explicit async ownership between encode and PSRAM write:

- encode owns one staging slot while filling
- writer owns a finalized staging slot while DMA2D copies it to PSRAM
- PSRAM blocks become visible as READY only after writer completion

At 40 MHz x 16ch with the current SPI-like compressible pattern, 1 MB, 4 MB, and 8 MB bounded captures complete without overflow. The 8 MB run confirms multi-block async writer behavior.

The remaining product question is block size. Two 65024-byte staging blocks do not fit current internal heap. The next memory-focused patch should either reserve static LA internal RAM or reduce other internal allocations so fixed blocks can return to the USB-optimized 65024-byte size.
