# LA PRLE Fixed Block Stage Chunks

Date: 2026-06-16

Base commit: `9da0c99 la: tighten prle pair rle loop`

## Goal

Restore the PRLE PSRAM logical block size to the USB-friendly 65024-byte size without requiring two 65024-byte internal DMA staging buffers.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `report/la_prle_optimization_task_list_20260616.md`
- `report/la_prle_fixed_block_stage_chunks_20260616.md`

## Implementation

- Logical PSRAM block size is restored to `HBPROBE_LA_EP_IN_BENCH_DEFAULT_BLOCK_BYTES` = 65024 bytes.
- Internal DMA staging remains `2 x 32768` bytes.
- Each logical PSRAM block can be written by multiple staging chunks:
  - chunk 0: offset 0, length 32768
  - chunk 1: offset 32768, length 32256 for a 65024-byte block
- The block header is written only into chunk 0.
- A logical block becomes READY only after the final chunk has completed its PSRAM write.
- Intermediate chunks return their internal staging buffer to the free queue but do not mark the block READY.
- No normal LA streaming, compression policy, RAW/RLE format, BitScrambler program, or USB host protocol was changed.

## Key Safety Checks

- Fixed-block mode now requires valid logical block bytes, stage bytes, queues, PSRAM ring, and both internal staging buffers.
- Stage metadata includes write offset, write length, and final-chunk marker.
- Release path clears current staging count, stage index list, and stage byte size.
- A frame larger than one staging chunk is rejected before a logical block is opened.

## Test Results

Build:

- Command: `idf.py build`
- Result: pass

Flash:

- First attempt on `/dev/cu.usbmodem0001A00000001`: failed to connect.
- Second attempt on `/dev/cu.usbmodem11101`: pass.

### PRLE 40MHz 16ch Direct Internal Pair

Command shape:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --payload-bytes 196608 \
  --psram-buffer-bytes 4194304 \
  --quiet
```

| Target | Result | Overflows | Logical block | Blocks ready | DMA2D writes | Splits | Encode avg/max | Total avg/max |
|---:|---|---|---:|---:|---:|---:|---:|---:|
| 8MB | pass | raw=0 encode=0 psram=0 | 65024 x 64 | 1 | 2 | 0 | 226/512 us | 228/704 us |
| 16MB | pass | raw=0 encode=0 psram=0 | 65024 x 64 | 2 | 4 | 1 | 224/707 us | 229/1345 us |

8MB detail:

- `direct_completed_blocks=256`
- `direct_encoded_blocks=256`
- `raw_queue_high_watermark=2/6`
- `psram_block_last_payload_bytes=57344`
- `psram_block_header_write_count=1`
- `psram_block_header_error_count=0`
- Header readback: `block_bytes=65024`, `payload=57344`, `frames=256`

16MB detail:

- `direct_completed_blocks=512`
- `direct_encoded_blocks=512`
- `raw_queue_high_watermark=4/6`
- `psram_block_ready_count=2`
- `psram_block_finalized_count=2`
- `psram_block_frame_split_count=1`
- Header readback for block 0: `block_bytes=65024`, `payload=64960`, `frames=290`

## Baseline Comparison

Previous `9da0c99` behavior used 32768-byte logical blocks:

| Case | Old logical block | Old result |
|---|---:|---|
| 40MHz 16ch 8MB | 32768 bytes | pass, 2 finalized blocks, 1 split, no overflow |

New behavior:

| Case | New logical block | New result |
|---|---:|---|
| 40MHz 16ch 8MB | 65024 bytes | pass, 1 finalized block, 0 split, no overflow |

The new path recovers the USB-friendly logical block size without increasing internal staging memory.

## 5MHz Normal Streaming Regression

Normal streaming was not intentionally changed.

First 5MHz run:

- Result: failed with the known intermittent symptom.
- `rx_overflow=3`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=8/8`
- `comp_ring_high_watermark=22/32`

Clean retry:

- Result: pass.
- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=18/32`

This confirms the existing intermittent 5MHz normal streaming issue remains and should stay as a separate pending task.

## Conclusion

The PRLE product path can now emit 65024-byte logical PSRAM blocks while using only two 32768-byte internal DMA staging chunks. The 40MHz 16ch direct-internal-pair PRLE path still has no raw, encode, or PSRAM overflow at 8MB and 16MB targets.

Next recommendation: investigate the intermittent 5MHz normal streaming first-run overflow separately, since it is outside the PRLE fixed-block writer and still reproduces independently.
