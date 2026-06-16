# PRLE Raw Frame Block Size Adjustment - 2026-06-17

## Goal

Keep the optimized 65,024-byte LA USB/PSRAM block unchanged, but reduce PRLE direct raw frame size so high-entropy RAW frames pack efficiently into that block.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Change

Final direct PRLE raw block size:

- old: 32,768 bytes
- new: 32,320 bytes
- direct payload: 6 x 32,320 = 193,920 bytes

Host compatibility:

- old `--payload-bytes 196608` is accepted and mapped to the new 193,920-byte direct payload.
- old default placeholder `--payload-bytes 8388608` is also mapped to the new direct payload for `direct-internal-pair`.

## Why 32,320 Bytes

The fixed USB/PSRAM block remains:

- block bytes: 65,024
- block header: 64
- payload bytes: 64,960

For 16ch `2ch-pair u64 PRLE`, a full-RAW frame has about 144 bytes of per-frame overhead:

```text
frame_size = raw_block_bytes + 144
```

The previous 32,768-byte raw block produced:

```text
frame_size = 32,912
2 * frame_size = 65,824 > 64,960
```

So each 65,024-byte block could carry only one RAW frame, wasting almost half the block.

The new 32,320-byte raw block produces:

```text
frame_size = 32,464
2 * frame_size = 64,928 <= 64,960
```

This leaves only 32 bytes unused in a full high-entropy block.

## Test Results

### High Entropy RAW, 10MHz Internal

Command used `density-highclk`, 10MHz internal PRLE, target 8MiB raw, and 130 x 65,024-byte PSRAM/USB blocks.

Result:

- `direct_block_bytes=32320`
- `direct_payload_bytes=193920`
- `last_frame_bytes=32464`
- first block header: `payload=64928 frames=2`
- `psram_block_padding_bytes=36624`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `usb_stream_xfer_fail_count=0`
- `bad_headers=0`
- `sequence_errors=0`

Before this patch, full RAW used one frame per 65,024-byte block and required about 16MB of USB block storage for an 8MiB raw target. After this patch, high-entropy RAW uses two frames per block and needs only about 8.45MB for the same target plus headers.

### Mixed Entropy, 20MHz External

Command used `density-mixedclk`, 20MHz external source-clocked PRLE.

Result:

- `direct_block_bytes=32320`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `raw_queue_high_watermark=2/6`
- `last_frame_bytes=16575`
- `compression_ratio_x1000=1950`

No regression from the previous 32KB block size.

### Mixed Entropy, 40MHz External

Command used `density-mixedclk`, 40MHz external source-clocked PRLE.

Result:

- `raw_overflow=2235`
- `raw_queue_high_watermark=6/6`
- `encode_overflow=0`
- `psram_overflow=0`
- `encode_avg_us=484`
- `total_avg_us=599`
- `last_frame_bytes=19680`

This confirms the remaining 40MHz mixed issue is still encoder/queue throughput, not fixed-block padding. At 40MHz x 16ch, a 32,320-byte raw block arrives every about 404us, while the measured total encode/write cadence is still about 599us.

### Normal 5MHz Streaming Regression

First run had one intermittent `comp_overflow`, matching the known queue-pressure issue. Immediate retry was clean:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=32/32`
- `raw_direct_pack_avg/max=66/153us`

Normal streaming behavior was not intentionally changed.

## Build

Build passed with ESP-IDF 6.2.

- app size: `0x84a30`
- app partition free: `0x7b5d0`

## Notes

- Exact 8MiB raw target does not fit into an exact 8MiB PSRAM ring once block headers and frame headers are included. For high-entropy data, allocate at least 130 x 65,024 bytes for an 8MiB raw target.
- Direct PRLE stop currently stops based on observed byte threshold, so encoded bytes may end one raw block below the requested target if the target is not aligned to the direct block size. Product capture should round target bytes up to a direct block boundary when "at least N bytes" is required.

## Remaining Work

- Add target rounding for direct PRLE so requested raw bytes are captured as at least the requested amount.
- Continue with entropy routing: high-entropy data should use raw-buffer capture or RAW-fast path, while low/mixed compressible data uses PRLE.
- Reduce 40MHz mixed entropy total block time below the about 404us block interval, or increase direct internal block count enough for bounded bursts only.
