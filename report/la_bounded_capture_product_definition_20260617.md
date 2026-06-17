# LA Bounded Capture Product Definition and RLE Review - 2026-06-17

## Scope

This report fixes the LA product target so later work does not drift back to a
pure USB realtime-streaming assumption.

The target is:

```text
16ch LA capture
-> adaptive mixed RAW/RLE encode
-> PSRAM capture storage
-> USB readout during or after capture
```

USB realtime streaming is a useful mode, but it is not required for high-rate
capture. If the compressed stream is still larger than USB HS can drain, the
device should keep sampling until the configured PSRAM capture storage is full,
stop capture cleanly, and then upload the saved data to the PC.

No firmware behavior was changed in this task.

## Product Definition

### Capture Result Classes

The LA capture API should report one of these outcomes:

| Result | Meaning | Data completeness |
|---|---|---|
| `streaming_live` | USB drain keeps up while capture continues | complete so far |
| `bounded_complete` | target sample/time length reached before PSRAM fills | complete |
| `bounded_full` | PSRAM capture storage filled, capture stopped cleanly | complete up to saved depth |
| `capture_overflow` | front-end, encoder, or PSRAM writer failed to keep up | incomplete |

`bounded_full` is not a capture failure. It means the selected waveform was too
high-entropy or too long for continuous streaming, but the saved sample window is
valid.

### Required Product Behavior

The device must not predict the global RAW/RLE ratio before capture. It should
decide locally per block and per pair lane:

```text
low entropy pair lane  -> pair-u64 RLE
high entropy pair lane -> RAW
all high entropy block -> group-raw or direct raw-buffer path
```

PSRAM storage is the primary high-rate capture sink:

1. Capture into app-owned internal/direct payload blocks.
2. Encode mixed RAW/RLE blocks into PSRAM capture blocks.
3. Mark each PSRAM block with sequence, valid length, flags, and sync state.
4. USB task drains ready blocks asynchronously.
5. If the writer catches the oldest undrained block in bounded mode, stop
   capture and return `bounded_full`.
6. After stop, continue USB upload until all saved blocks have been sent.

USB bandwidth only determines whether the capture can run indefinitely. It must
not be treated as the primary success/failure criterion for bounded high-rate
capture.

## Current Product Path

Current best 16ch path:

```text
PARLIO 16-bit sample-major
-> BitScrambler 16ch/4sample group layout
-> 2-channel-pair u64 entropy/RLE/RAW mix
-> PSRAM fixed blocks
-> optional LA EP IN readout
```

The current code path is centered on:

- `hbprobe_la_prle_encode_task()` in `code/hbprobe/main/hbprobe_la.c`
- `hbprobe_la_prle_pair_encode_range()`
- `hbprobe_la_word_rle_emit_16x4_pair_u64()`
- `hbprobe_la_prle_pair_entropy_raw_precheck()`
- `hbprobe_la_prle_append_frame_to_block()`
- `hbprobe_la_prle_append_group_raw_frame_to_block()`

Important fixed parameters in the current firmware:

| Item | Current value |
|---|---:|
| direct internal PRLE block | 32320 B |
| default direct payload | 6 x 32320 B |
| PRLE PSRAM stage | 32 KiB |
| PRLE PSRAM block | LA EP benchmark block size, currently 65024 B |
| PRLE stage count | 3 |
| entropy precheck sample | 64 u64 words |
| entropy RAW threshold | 3/4 transitions |
| encode task priority | 12 |
| pair worker priority | 13 |
| PSRAM writer priority | 11 |

## RLE Algorithm Review

### What The Hot RLE Kernel Actually Does

The product pair-u64 RLE kernel does not expand individual bits.

`hbprobe_la_word_rle_emit_16x4_pair_u64()` reads one 2-channel pair byte from
each of eight consecutive 16ch/4s groups and forms one `u64`:

```text
u64 word = group0[pair]
         | group1[pair] << 8
         | ...
         | group7[pair] << 56
```

Then it compares adjacent `u64` values and emits:

```text
value:u64 + run_length:varint
```

This is close to the simplest useful RLE inner loop for the current
BitScrambler layout:

- eight strided byte loads per `u64`
- one `u64` compare
- one branch for same/different
- varint only on run boundary
- early abort when encoded output reaches RAW pair length

So the large code size is not because the main RLE algorithm is doing bit-level
work. Much of the code is format handling, fallback, benchmarking, dual-core
coordination, block staging, and status/profiling.

### Why It Is Still Expensive

The unavoidable cost comes from the current memory layout:

```text
BitScrambler output: 8 bytes per 4-sample group
byte[pair] contains two channels x four samples
```

For pair-u64 RLE, each word needs bytes at offsets:

```text
pair + 0, pair + 8, pair + 16, ... pair + 56
```

This is not a contiguous `uint64_t` load. The CPU must gather eight bytes to
construct one logical RLE unit. That is still far cheaper than true
channel-major materialization, but it is not as cheap as RLE over a naturally
contiguous word stream.

Measured reference from earlier reports:

| Path | 32 KiB avg | 40MHz 32KiB interval | Status |
|---|---:|---:|---|
| CPU materialized channel-major + RLE | about 1084 us | about 410 us | not feasible |
| direct per-channel u64 from 16x4 layout | about 330 us | about 410 us | feasible, small margin |
| 2-channel-pair u64 from 16x4 layout | about 205 us | about 410 us | best kernel baseline |

The pair-u64 arithmetic itself is therefore not the main open question. The
current product-chain problem is that the measured end-to-end hot path includes
more than the inner RLE scan:

| Stage | Known issue |
|---|---|
| entropy precheck | useful and cheap, but still duplicates part of scanning |
| high-entropy fallback | RAW lane extraction can dominate when many pairs are RAW |
| mixed frame assembly | temporary slots plus `memmove()` compact path |
| group-raw frame append | avoids compacting but stresses block append/finalize |
| PSRAM staging | stage acquire/copy/finalize spikes can block encoder |
| direct-final PSRAM trial | regressed by moving writer/cache/USB work into encoder |

### Is The RLE Code Maximally Efficient?

No. The core pair-u64 compare loop is reasonably close to optimal for the
current 16x4 layout, but the full encoder is not yet optimal.

Confirmed good decisions:

- Do not bit-expand.
- Do not materialize true 16ch channel-major in CPU.
- Keep `2ch-pair u64` as the primary hot codec.
- Keep entropy precheck; measured cost was about 6-10 us in prior tests.
- Keep async PSRAM writer/cache sync/USB readout. Direct-final PSRAM was worse.

Likely remaining inefficiencies:

1. Entropy precheck and RLE scan both gather strided pair words. For RLE-allowed
   pairs this is duplicated work.
2. `hbprobe_la_prle_pair_encode_range()` writes each pair payload into fixed
   per-pair slots, then `memmove()` compacts the final frame.
3. RAW fallback for a pair copies one strided byte per group into a contiguous
   RAW pair payload.
4. Fully high-entropy blocks already have a group-raw fast path, but append and
   block finalization dominate.
5. Current block geometry is optimized for USB EP throughput, not necessarily
   for 32320-byte PRLE input block cadence.

## Next Engineering Step

The next step should not be "write mixed payload directly to final PSRAM block".
That was tested and regressed:

- `report/la_prle_direct_final_psram_trial_20260617.md`
- direct-final moved PSRAM/cache/USB work into the encode task
- total avg regressed from about 1785 us to about 2087 us

Instead, implement a PSRAM capture governor and bounded result model first.

### Step 1: Capture Governor

Add explicit status and state for:

- capture result class
- PSRAM block free/ready/in-flight/filling counts
- writer caught reader / buffer full condition
- stop reason: target reached, trigger post-samples reached, PSRAM full,
  front-end overflow, encode overflow, writer overflow
- saved sample count and saved byte count
- first/last block sequence saved

Behavior:

```text
if PSRAM has free block:
    continue capture
elif bounded mode:
    request stop, mark bounded_full, preserve all finalized blocks
else if ring/pretrigger mode:
    overwrite oldest only if that mode explicitly allows it
else:
    mark capture_overflow
```

This makes high-entropy RAW-heavy captures a valid bounded product mode instead
of a streaming failure.

### Step 2: RLE Efficiency Audit Patch

Before changing protocol again, add counters around the existing RLE encoder:

- precheck cycles per pair
- RLE emit cycles per pair
- RAW fallback cycles per pair
- compact/memmove bytes and cycles
- group-raw append bytes and cycles
- stage acquire wait cycles
- stage finalize cycles
- per-block result: RLE mask, RAW mask, group-raw flag, frame bytes

This will answer whether optimization should target:

- pair word gather
- duplicate precheck/RLE pass
- RAW fallback extraction
- frame compact
- PSRAM stage/block geometry

### Step 3: Remove Duplicate Work Without Moving Backend Work Into Encoder

Candidates, in priority order:

1. Combine entropy precheck with RLE emit for borderline pairs.
   - For high-entropy pairs, precheck still exits early to RAW.
   - For RLE-allowed pairs, reuse the sampled prefix as the first RLE state
     instead of scanning it again.
2. Replace fixed per-pair slots + `memmove()` compact with a two-pass
   size-then-emit path for mixed frames.
   - First pass computes encoded lengths and masks.
   - Reserve exact frame layout once.
   - Second pass emits directly to final frame scratch/stage.
   - This avoids slot fragmentation and compacting, but does not move USB/cache
     work into the encoder.
3. Tune PRLE input block size versus 65024-byte PSRAM/USB block size.
   - Current all group-raw frame is about 32368 B including header.
   - Two such frames almost fill one 65024-byte USB block, causing frequent
     finalization.
   - Test whether a slightly smaller PRLE raw block gives cleaner block packing
     without hurting PARLIO cadence.

## Decision

The product definition is now:

```text
Adaptive bounded LA capture with optional realtime USB drain.
```

The product success criterion for 40MHz x 16ch is:

```text
front-end + encoder + PSRAM writer keep up until target or PSRAM-full stop
```

not:

```text
USB must stream indefinitely at the compressed output rate
```

The RLE kernel is not obviously wasteful at the inner-loop level. The next
performance work should measure and reduce duplicated scanning, RAW fallback
extraction, frame compacting, and block staging cadence.
