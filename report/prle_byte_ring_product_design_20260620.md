# PRLE Byte Ring Product Design

Date: 2026-06-20

## Decision

Product PRLE capture should move from the current fixed 65024B PSRAM block ring to a PSRAM byte ring.

Internal USB DMA bounce buffers are explicitly out of scope for this direction because internal RAM is scarce. The design relies on:

- fewer USB IN submissions,
- larger contiguous USB transfers,
- already cache-synced PSRAM regions,
- PSRAM bandwidth validated by previous benchmarks.

## Current Limitation

The current direct-block product path is effectively:

```text
internal raw block
-> encoder worker
-> one PRLE frame
-> one 65024B PSRAM logical block
-> USB sends header + payload for that block
```

For 40MHz / 7ch PRLE, each frame is often about 5-7KB. Using one 65024B PSRAM block per frame wastes most of the PSRAM ring capacity.

Observed pattern:

```text
frame_count ~= psram_block_finalized_count
PRLB block header frame_count = 1
```

So the current path is a live-stream ring, not an efficient 30MB bounded capture store.

## Product Target

New PRLE storage path:

```text
encoder worker frame
-> append frame bytes to PSRAM byte ring
-> cache-sync completed byte ranges
-> USB task aggregates ready contiguous ranges up to a safe transfer size
-> EP85/EP86 stream to host
```

The PSRAM ring should store actual PRLE bytes, not fixed-size mostly-empty blocks.

## Frame Format

Each encoder output must remain self-describing:

- magic
- header length
- sequence
- sample rate
- active/channel masks
- raw sample count / raw byte count
- payload length
- RLE/RAW pair masks
- flags

The USB stream can then be a concatenation of frames or a small transport header plus concatenated frames. Host can parse frames by length.

## Byte Ring Requirements

The byte ring needs:

- `write_offset`
- `sync_offset`
- `read_offset`
- `free_bytes`
- monotonic frame sequence
- wrap marker or padding record when a frame cannot fit at the ring tail
- bounded-full stop when free space falls below a guard threshold

Frame append state:

```text
FREE -> WRITING -> NEED_SYNC -> READY -> IN_USB -> FREE
```

Implementation may track this by segment descriptors rather than per-byte state.

## Cache Sync

Cache sync should be segment-based.

Recommended first implementation:

- segment size: 16KB or 32KB
- sync completed segments asynchronously
- USB task may only submit READY segments
- if a frame spans segments, both segments must be READY before that frame is emitted

The existing PSRAM bandwidth measurements suggest PSRAM write/read bandwidth is sufficient. The main product gain is reducing USB submission count and avoiding fixed-block waste.

## USB Aggregation

USB task should aggregate contiguous READY bytes:

```text
min(ready_contiguous_bytes, usb_max_transfer_bytes)
```

Suggested first cap:

- 16KB or 32KB for stability
- later test 65024B after host and device stability are proven

No internal DMA bounce buffer is used in this plan.

## Expected Benefits

- PSRAM bounded depth becomes proportional to compressed bytes, not fixed 65024B slots.
- Ring wrap rate drops sharply.
- USB submission count drops versus one transfer per small PRLE frame.
- Host/HBView gets a cleaner byte stream: concatenated length-delimited frames.

## Risks

- Direct PSRAM to USB DMA may still have hardware/cache visibility issues. This design does not use bounce buffers, so validation must prove direct PSRAM READY ranges are stable.
- Descriptor ownership must be exact: a byte range cannot be overwritten until USB completion.
- Segment wrapping and partial-frame handling must be carefully tested.

## Next Implementation Plan

1. Keep existing fixed-block PRLE path as a diagnostic fallback.
2. Add a new product byte-ring mode behind an explicit flag or command path.
3. Reuse current encoder frame output; do not change hot RLE algorithm first.
4. Append frames into PSRAM byte ring with segment sync metadata.
5. Stream READY contiguous ranges over EP85/EP86.
6. Validate 40MHz / 7ch, then longer bounded-full cases.

