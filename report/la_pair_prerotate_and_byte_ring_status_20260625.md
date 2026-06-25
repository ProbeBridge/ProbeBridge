# LA pair pre-rotate and worker byte-ring status - 2026-06-25

## Scope

Record the current investigation status for two related PRLE product-path
questions:

- why input-only BitScrambler raw readback currently needs
  `raw byte offset = 1` to decode static 16-bit patterns correctly;
- whether the PSRAM byte-ring path previously existed, and whether the current
  refactored code still contains it.

## Pair pre-rotate finding

The current input-only debug capture uses the runtime-generated PRLE
BitScrambler program in `code/hbprobe/main/hb_la_input.c`, not the static
`la_rx_chmajor_4s_16ch.bsasm` file.

The static `.bsasm` file describes the pure expected layout:

```text
byte0: ch0/ch1 samples0..3
byte1: ch2/ch3 samples0..3
...
byte7: ch14/ch15 samples0..3
```

The host debug decoder assumes this same layout:

```text
group_bytes[pair] -> logical pair
pair = channel >> 1
```

However, the runtime BitScrambler generator currently includes the
`dd25c1b` PRLE channel-map fix:

```c
const uint32_t output_pair = global_bit / 8U;
const uint32_t logical_pair =
    (output_pair + (HB_LA_PAIR_COUNT - 1U)) &
    (HB_LA_PAIR_COUNT - 1U);
```

For 8 pairs this maps output bytes as:

```text
byte0 = logical pair7
byte1 = logical pair0
byte2 = logical pair1
...
byte7 = logical pair6
```

That exactly matches the latest symptom:

- decoding from byte offset 0 looks like a one-pair/channel-2 rotation;
- decoding from byte offset 1 makes fixed `static16` patterns appear correct.

This means `raw byte offset = 1` is not, by itself, proof of a PARLIO/GDMA
first-byte hardware phase. It is first explained by the runtime program's
intentional pair pre-rotation being visible to the input-only raw debug reader.

## Why this existed

Commit `dd25c1b` (`la: fix prle runtime bitscrambler channel map`) added this
pre-rotation after PRLE runtime captures showed raw pair0 behaving as physical
pair1. The report `la_prle_runtime_bitscrambler_channel_map_20260620.md`
records:

- direct raw-buffer static path was correct with the wiring;
- PRLE runtime path before the fix showed D0/D1 frequencies matching pair1;
- pre-rotating runtime pair lanes made 4-channel and 16-channel PRLE
  `counter16` captures decode correctly.

So the current code did not invent the pre-rotation during the 2026-06-25 file
split. The refactor carried forward an older runtime-PRLE compensation.

## Current ambiguity

The current evidence does not yet prove whether `dd25c1b` is still required.
It proves only that input-only debug raw readback and the runtime PRLE program
now disagree about what raw byte 0 means.

There are two plausible cases:

1. The old pre-rotation is still needed by the PRLE encoder/host path. In this
   case `la-debug-reorder` must decode runtime-debug output with a pair-rotated
   layout, not by blind byte offset.
2. The old pre-rotation is stale after later PARLIO/BitScrambler/start-order
   fixes. In this case disabling the pre-rotation should make debug offset 0
   correct and should not break PRLE `counter16`/`walking16` readback.

Static fixed patterns are insufficient to distinguish these cases because
starting at byte offset 1 can hide a per-group pair rotation while borrowing
pair7 from the next group. Dynamic `walking16`, `gray16`, or low-rate
`counter16` must be used.

## Required next experiment

Add a temporary runtime option or build flag to disable the pair pre-rotation:

```text
runtime normal:    byte0=pair7, byte1=pair0, ...
runtime no-rotate: byte0=pair0, byte1=pair1, ...
```

Then test both builds with the same RP2350 or P4 TX source:

- `la-debug-reorder` on `static16`, `walking16`, and low-rate `counter16`;
- PRLE direct readback with `--prle-force-group-raw` first, then mixed RLE/RAW;
- compare decoded frame sequence and channel order after normal host parsing.

The correct fix depends on that matrix:

- if no-rotate passes both debug and PRLE, remove the `dd25c1b` pre-rotation;
- if no-rotate passes debug but fails PRLE, keep runtime pre-rotation and teach
  debug decode/status to report the runtime layout explicitly;
- if both fail dynamically, the origin problem is not only pair rotation and
  direct-block group boundary logic must be rechecked.

## PSRAM byte-ring history

The worker byte-ring path did exist.

The path was implemented in commit `59b5809`:

```text
59b5809 la: pack prle frames into worker byte rings
```

Its report is `report/la_prle_worker_byte_ring_20260621.md`, based on
`59aab5a` (`la: split prle psram ring by worker`).

The design at that point was:

- split the PRLE PSRAM block range by encoder worker;
- worker 0 owns the first half;
- worker 1 owns the second half;
- each worker keeps its own open 65024-byte PSRAM block in its half;
- encoded PRLE frames are appended into that worker's open block;
- a 64-byte outer PRLE block header covers one or more PRLE frames;
- only finalized READY blocks are visible to the USB drain task;
- the single USB drain task polls both worker-owned ranges and host-side
  ordering remains sequence-based.

This was not a fully arbitrary byte stream over the whole PSRAM allocation. It
was a worker-owned byte/record ring inside 65024-byte outer USB/PSRAM blocks,
which fixed the immediate waste from `one encoded frame -> one 65024B block`.

The recorded validation included:

- 40MHz / 7ch / 1s: pass;
- raw, encode, PSRAM, and USB transfer overflows all zero;
- `frame_count=2480`;
- `psram_block_finalized_count=363`;
- `usb_stream_submit_count=363`;
- `usb_stream_complete_count=363`;
- sorted sequence errors zero.

The follow-up report
`report/la_prle_bounded_stop_and_continuity_20260621.md` also records a
40MHz / 7ch bounded-full run with:

- `frame_count=5238`;
- `psram_block_finalized_count=767`;
- `usb_stream_submit_count=767`;
- `usb_stream_complete_count=767`;
- missing sequences zero;
- sorted sequence errors zero.

## Current refactored-code status

The current checked `HEAD` code no longer contains the worker byte-ring product
path in active source files.

Current active files show a simplified fixed-block path:

- `code/hbprobe/main/hb_la_encoder.c` allocates one PSRAM buffer and computes
  `s_psram_block_count = psram_bytes / HB_LA_PRLE_PSRAM_BLOCK_BYTES`;
- each encoded frame is written to
  `s_psram + block_idx * HB_LA_PRLE_PSRAM_BLOCK_BYTES`;
- `hbprobe_la.c` exposes PSRAM control readback;
- `HBPROBE_REQ_LA_PRLE_STREAM_START/STOP` are not handled by the active
  `hbprobe_la.c`;
- `hbprobe_la_usb_in_complete()` returns `false`.

The old implementation is still visible in `code/hbprobe/main/hbprobe_la.c.bak`
and in git history, but it is not present in the current split
`hb_la_encoder.c` / `hb_la_input.c` / `hbprobe_la.c` active path.

## Practical implication

For the current refactor, restoring the product path means two separate tasks:

1. Resolve the runtime pair pre-rotation question with dynamic captures before
   changing encoder assumptions.
2. Port the `59b5809` worker byte-ring plus USB drain logic from the old
   monolithic `hbprobe_la.c` into the split modules, instead of redesigning it
   from scratch.


## 2026-06-25 restoration update

The split-module refactor has now restored the product byte-ring-to-USB path in
the active source files:

- `code/hbprobe/main/hb_la_encoder.c` owns the PSRAM block state machine,
  worker-owned PSRAM block ranges, READY/IN_FLIGHT/FREE transitions, and dual
  USB IN endpoint submission;
- `code/hbprobe/main/hbprobe_la.c` exposes the stream start/stop control
  requests and includes a fixed-random synthetic raw source for product-path
  validation before a real RP2350/PARLIO transmitter is ready;
- `code/hbprobe/tools/la_product_usb_verify.py` is the formal product
  verification CLI. It uses fixed dual endpoints, asynchronous host receive,
  and PC-side block/header/sequence/payload validation. It intentionally has no
  fake USB stream option and no single-endpoint product mode.

The synthetic source fills each raw sample block with a deterministic LCG byte
stream. This currently drives the encoder into the all-pair raw fast path,
because the entropy precheck marks all eight pairs as raw fallback.

On the P4 board flashed from this refactor, product-path validation passed:

- 16 MiB target:
  - result: PASS;
  - host bad headers, duplicate sequences, missing sequences, sorted sequence
    errors, and payload mismatches: all zero;
  - host USB throughput: about 28.6 MB/s;
  - firmware USB throughput: about 29.8 MB/s;
  - firmware encoded/written throughput: about 39.6 MB/s.
- 64 MiB target:
  - result: PASS;
  - host bad headers, duplicate sequences, missing sequences, sorted sequence
    errors, and payload mismatches: all zero;
  - host USB throughput: about 31.7 MB/s;
  - firmware USB throughput: about 32.1 MB/s;
  - firmware encoded/written throughput: about 33.9 to 34.0 MB/s.

The previous 64 MiB failure was not data loss. The failing items were
device-side ready/submit/complete event-order diagnostics. Those diagnostics
assumed monotonically increasing event observation, which is not valid with two
encoder workers and two USB IN endpoints. A later sequence can become READY
before an earlier one if header write/cache sync timing differs, and USB
completion order is also endpoint-concurrent. Product validation now treats the
PC-side sorted sequence set and payload comparison as authoritative. The device
side keeps timing, bandwidth, block counts, and transport error counters only.

## Encoder and PSRAM write scheduling

The current encoder/PSRAM path is not an intra-worker asynchronous pipeline.
Each worker currently performs:

1. cache sync the raw input block;
2. encode one frame into that worker's stage buffer;
3. submit the frame copy to DMA2D;
4. wait for that DMA2D copy to complete;
5. update counters and move to the next raw block.

There is coarse parallelism because worker 0 and worker 1 can run independently,
but a single worker does not submit DMA2D and immediately encode the next block.

The measured encoder time is short in the current random-input test because it
does not exercise the per-pair raw gather path. For all-pair raw fallback the
encoder takes the fast path:

```c
if (entropy_raw_mask == all_pairs_mask) {
    memcpy(dst + HB_LA_FRAME_HEADER_BYTES, raw, raw_len);
    return true;
}
```

So the reported `encode_avg_us` is mostly entropy sampling, header write, and a
linear `memcpy` of the raw block into the frame buffer. It is not the cost of
splitting each raw pair independently.

DMA2D PSRAM copy is already relatively fast in this measurement. Adding an
intra-worker async DMA2D pipeline would require at least a double stage/frame
buffer ring per worker, plus extra state for outstanding copies and PSRAM block
finalization. Since the current bottleneck question is more likely input-pattern
dependent encoder work than DMA2D PSRAM copy, that pipeline is intentionally
deferred.

## Worst-case encoder input design

The current deterministic random raw block is useful for validating all-pair
raw direct-copy behavior, but it is not a worst-case encoder workload. A useful
worst-case test should force the encoder away from the all-pair raw fast path
and make it spend CPU on pair splitting and/or failed RLE attempts.

Recommended synthetic input modes:

- `all_raw_direct`: the current high-entropy random block. This validates the
  simplest product path and establishes the lower-complexity throughput floor.
- `mixed_raw_rle`: some pairs are high entropy and some pairs are stable or
  low-transition. Expected result: only selected pairs use raw fallback, so the
  raw fallback pairs must go through per-pair gather instead of whole-frame
  `memcpy`, while stable pairs use compact RLE.
- `rle_abort_to_raw`: each pair starts with enough short runs to make the RLE
  attempt do meaningful work, then exceeds or approaches the raw-pair length so
  the encoder aborts and falls back to per-pair raw. This is the expensive case:
  CPU pays for RLE scanning plus raw gather.
- `checker_by_pair`: alternating or pseudo-random 64-bit pair words arranged so
  every active pair changes frequently but not identically. This stresses the
  word-RLE transition scanner and fallback decision.
- `boundary_mix`: frame patterns chosen so encoded lengths land near PSRAM
  block boundaries. This stresses byte-ring frame split/finalize behavior in
  addition to encoder cost.

The worst-case validation should report at least:

- `raw_mask` and `rle_mask` per mode, so the intended path is confirmed;
- per-worker encode average/max time;
- DMA2D PSRAM copy average/max time;
- finalized PSRAM block count and frame split count;
- PC-side sequence and payload correctness.

Until those modes are added, the current 64 MiB PASS should be read as a
correctness and transport validation for the all-raw direct-copy case, not as a
complete encoder worst-case performance result.
