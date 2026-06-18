# LA RLE 200us Benchmark vs Current Live Pipeline, 2026-06-18

## Question

Why did an earlier RLE benchmark show about 200 us per 32,320 B block, while
the current live PRLE backend reports about 476 us average encode time?

## Short Answer

The numbers are from different measurement scopes.

The about-200 us result was from `la-word-rle-bench` with
`pair-word-direct-dual-entropy`. That benchmark uses synthetic SPI-like data in
internal RAM and splits one raw block across two cores by channel-pair range.
It measures only the pair-u64 RLE scan/entropy kernel.

The current about-476 us result is from `la-parlio-rle-psram-bench` in
`direct-internal-block` mode. Each worker owns a whole raw block and encodes all
8 channel pairs for that block on one core, then submits the internal output
stage to DMA2D/PSRAM. It is much closer to the product pipeline and includes
live queue/cache/stage effects around the encode path.

## Evidence

Earlier benchmark report:

- `report/la_pair_byte_rle_ab_benchmark_20260618.md`
- Scenario: 10 MHz SPI-like synthetic pattern, 64 B burst, 8-bit gap
- Kernel: `pair-u64 dual entropy`
- Result: `201 / 219 us`
- Scope statement: synthetic 16ch/4s group-major data in internal RAM; no
  PARLIO, PSRAM, USB streaming, or production encoder path changed.

Related frame assembly report:

- `report/la_prle_frame_assembly_ab_20260618.md`
- Regression smoke for `pair-word-direct-dual-entropy`
- Result: `208 / 259 us per 32,320 B block`

Current live backend report:

- `report/la_dma2d_slot_ring_20260618.md`
- Mode: `direct-internal-block`
- Result: `encode_avg/max=476/1403 us`
- DMA2D avg/max: `16/764 us`
- No CH2 slot-full wait windows in the marker capture, so the remaining
  pressure is dominated by encode latency/tail latency rather than DMA slot
  availability.

## Code Path Difference

The old benchmark path:

- `hbprobe_la_run_word_rle_group_word_bench()`
- `pair-word-direct-dual-entropy`
- calls `hbprobe_la_word_rle_scan_16x4_pair_u64_dual()`
- worker0 handles pairs 0..3
- worker1 handles pairs 4..7
- both workers cooperate on one block
- result is recorded as `scan_avg_us`

The current live block path:

- `hbprobe_la_prle_block_encode_task()`
- calls `hbprobe_la_prle_encode_pair_word_rle_frame_direct()`
- one worker processes a whole raw block
- that one worker handles all 8 active channel pairs for that block
- output is a complete PRLE frame in an internal output stage
- then the worker submits that stage to DMA2D/PSRAM

This alone explains most of the factor:

- old: two cores per block, about 4 pairs per core
- current: one core per block, 8 pairs per worker

So a 200 us dual-core per-block kernel becoming roughly 400-500 us in a
single-core-per-block online encoder is expected.

## Other Contributors

1. The live path starts from real PARLIO/BitScrambler raw blocks. It must
   perform raw cache sync before CPU reads the DMA buffer.
2. The live path writes the full PRLE frame, including headers, per-pair policy,
   RAW/RLE payload selection, output stage management, and block accounting.
3. The current worker model pipelines different blocks across cores instead of
   splitting the same block across cores. That improves throughput, but it does
   not reduce individual block encode latency.
4. The input data shape is not guaranteed identical. The synthetic SPI-like
   benchmark used controlled burst/gap patterns; current live tests use the
   active hardware pattern and product framing.
5. Tail latency remains visible: current max is about 1.4 ms even though the
   average is 476 us.

## What Is Not The Main Cause Now

DMA2D is not the main average bottleneck in the current slot-ring run:

- DMA2D average is about 16 us.
- CH2 slot-full wait marker had no detected windows in the 1 s capture.

## Correct Next Optimization Direction

The path that best matches the earlier 200 us result is to bring the same
"split one block across both cores by pair groups" model into the live pipeline:

1. Keep raw block ownership and output stage in internal RAM.
2. For each raw block, assign pairs 0..3 to one core and 4..7 to the other.
3. Emit each pair group into fixed internal subranges or scratch slots.
4. Merge/finalize the PRLE frame header without a full compact copy when
   possible.
5. Submit the completed internal stage to DMA2D/PSRAM asynchronously.

This should reduce per-block encode latency toward the old 200 us class while
keeping the current DMA2D pipeline.

## Remaining Uncertainty

The exact ratio still needs an apples-to-apples test on the same firmware:

- rerun `la-word-rle-bench --word-path pair-word-direct-dual-entropy` now;
- run current `direct-internal-block` immediately after;
- use the same pattern parameters and 32,320 B block size;
- compare the pure kernel, frame assembly, cache sync, and DMA2D submit parts
  separately.

