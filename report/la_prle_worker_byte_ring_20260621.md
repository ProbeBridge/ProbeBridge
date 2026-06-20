# LA PRLE Worker Byte Ring

Date: 2026-06-21

Base commit: `59aab5a la: split prle psram ring by worker`

## Goal

Reduce PSRAM/USB block waste in the PRLE product path without changing the
BitScrambler, RLE encoder, RAW/RLE policy, host frame protocol, or adding a
writer aggregation task.

The previous worker-split block ring used one 65024B PSRAM block per encoded
frame. At 40MSps/7ch mixed PRLE this could stop around 303ms because each block
often carried only about 8KB useful payload.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`

## Implementation

- Added `HBPROBE_LA_PRLE_WORKER_BYTE_RING`.
- Each encoder worker keeps its own open PSRAM block inside its worker-owned
  half of the PSRAM ring.
- Encoded PRLE frames are appended directly into that worker's open block using
  encoder-owned DMA2D.
- No PSRAM per-frame marker was added.
- The existing outer block format is preserved:
  - 64B PRLE block header
  - one or more existing PRLE pair/raw frames
- The host protocol is unchanged. Existing host parsing already iterates frames
  using block `payload_bytes` and per-frame header length.

## Completion Safety

USB still only reads blocks whose RAM-only state is `READY`.

For the byte-ring path:

1. Worker opens a block and leaves it in `FILLING`.
2. Each frame payload is DMA2D-copied into the block payload area.
3. When the block is full or the worker exits, the worker drains its own DMA2D
   slots.
4. Only after payload DMA2D completion does the worker CPU-write the 64B block
   header and cache-sync it.
5. Then the block state changes from `FILLING` to `READY`.
6. The USB task can only claim `READY` blocks.

Therefore USB cannot see a frame header and treat the frame as complete while
payload DMA2D is still running.

## Tests

Build:

- `idf.py build`: pass

Flash:

- flashed main HBProbe P4 through `/dev/cu.usbmodem11101`: pass

Test source:

- second P4 testbench on `/dev/cu.usbmodem11401`
- `counter16 40000000 1 1`

## Results

| Test | Result | Overflows | Frames | PSRAM blocks | Written bytes |
| --- | --- | --- | ---: | ---: | ---: |
| 40MHz, 7ch, 0.2s | pass | raw=0, encode=0, psram=0 | 496 | 71 | 4,211,497 |
| 40MHz, 7ch, 1s | pass | raw=0, encode=0, psram=0 | 2480 | 363 | 21,297,585 |
| 5MHz, 16ch, 1s | pass | raw=0, encode=0, psram=0 | 310 | 40 | 2,287,239 |

Key 40MHz/7ch 1s counters:

- observed bytes: 80,325,497
- encoded raw bytes: 79,994,880
- observed rate: 79.700 MB/s
- encoded rate: 79.372 MB/s
- compressed written rate: 21.132 MB/s
- `psram_block_finalized_count=363`
- `psram_block_frame_split_count=361`
- `psram_block_header_error_count=0`
- `usb_stream_submit_count=363`
- `usb_stream_complete_count=363`
- `usb_stream_xfer_fail_count=0`
- `sorted_sequence_errors=0`

The unsorted host `sequence_errors` counter can be nonzero with two async IN
endpoints because blocks can arrive interleaved. The sorted sequence check
remained clean.

## Conclusion

The worker byte-ring fixes the immediate PSRAM block utilization problem. A
40MHz/7ch 1s bounded PRLE capture now completes without raw, encode, PSRAM, or
USB transfer overflow.

This keeps the product path simple:

- two worker-owned PSRAM halves
- no shared tail between workers
- no writer aggregation task
- one USB drain task polling completed blocks
- RAM-only READY state remains the USB visibility boundary

## Next Work

- Validate longer 40MHz/7ch captures until PSRAM bounded stop.
- Add host-side full sample continuity validation for PRLE blocks after sorted
  reassembly.
- Use the same byte-ring path for HBView long capture and verify GUI drain
  behavior against the CLI.
