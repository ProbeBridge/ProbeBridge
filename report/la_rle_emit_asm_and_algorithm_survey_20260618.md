# LA RLE Emit Assembly And Algorithm Survey - 2026-06-18

## Scope

Base commit: `960ed5e la: add prle cache counter profiling`.

Goal:

- inspect the current PRLE `rle_emit` hot path in C and RISC-V assembly
- identify concrete optimization opportunities
- survey RLE papers/open-source codecs for ideas that are realistic on ESP32-P4

No firmware behavior was changed in this task.

## Current Code Path

Relevant code:

- `code/hbprobe/main/hbprobe_la.c:237`
  - `HBPROBE_LA_HOT_ATTR` is already `IRAM_ATTR __attribute__((optimize("O3")))`.
- `code/hbprobe/main/hbprobe_la.c:4915`
  - `hbprobe_la_word_rle_emit_16x4_pair_u64()`
- `code/hbprobe/main/hbprobe_la.c:4846`
  - `hbprobe_la_word_rle_put_u64_run()`
- `code/hbprobe/main/hbprobe_la.c:2391`
  - `hbprobe_la_varint_put()`
- `code/hbprobe/main/hbprobe_la.c:5178`
  - dual-core pair-range production encoder calls the emit path
- `code/hbprobe/main/hbprobe_la.c:5798`
  - direct block/frame benchmark path also calls the same emit path

The current 16ch/4s BitScrambler layout stores each 4-sample group as 8 pair bytes. For one 2-channel pair, the pair-u64 RLE unit gathers 8 pair bytes:

```c
value = p[0] | p[8] << 8 | p[16] << 16 | p[24] << 24 |
        p[32] << 32 | p[40] << 40 | p[48] << 48 | p[56] << 56;
p += 64;
```

So one RLE compare unit represents:

- 8 groups
- 32 samples
- 2 channels
- 8 payload bytes before RLE

For the current `32320 B` direct block:

- `group_count = 4040`
- `word_count = 505` per 2-channel pair
- 8 pairs total for 16 channels
- at 40MHz, one block interval is about `404 us`

With two cores splitting pairs, each core still has to process roughly 4 pairs, or about `2020` pair-u64 units per block, plus frame/header/staging overhead.

## Assembly Findings

Command used:

```bash
. /Users/franklong/esp/esp-idf/export.sh
riscv32-esp-elf-nm -an code/hbprobe/build/hbprobe.elf | \
  rg "hbprobe_la_word_rle_emit_16x4_pair_u64|hbprobe_la_word_rle_put_u64_run|hbprobe_la_varint_put"
riscv32-esp-elf-objdump -d -S \
  --start-address=0x4ff069b6 --stop-address=0x4ff06bc8 \
  code/hbprobe/build/hbprobe.elf
```

Symbols:

- `0x4ff03b74 t hbprobe_la_varint_put`
- `0x4ff03f18 t hbprobe_la_word_rle_put_u64_run`
- `0x4ff069b6 t hbprobe_la_word_rle_emit_16x4_pair_u64.constprop.0`

The function is in `.iram0.text`. The helper symbols still exist, but the `constprop` emit function has inlined the hot `put_u64_run` / `varint_put` logic.

Important instructions in the hot loop:

- each pair-u64 input unit uses 8 `lbu` loads from offsets `0,8,16,24,32,40,48,56`
- the 64-bit value is represented as two 32-bit registers on RV32
- building the value needs multiple `slli` and `or` instructions
- equality uses a low-word compare first, then a high-word compare
- the `run < UINT32_MAX` test is still emitted as a hot-path branch, even though the current block can only have about 505 words per pair
- when a run ends, the inlined output path still performs:
  - capacity check for the 8-byte value
  - write low word
  - write high word
  - capacity check for the varint count
  - generic varint loop setup
  - abort threshold check

The current C code has already removed the old `have_current` branch by preloading the first word before entering the loop. That earlier optimization was valid and should remain.

## What Is Expensive

The cost is not mainly instruction-cache placement:

- hot function is IRAM
- hot function is already compiled with `optimize("O3")`
- recent cache-counter profiling showed the RLE input loop has acceptable cache locality compared with PSRAM writer/finalization scopes

The synchronous `rle_emit` cost comes from:

1. **Data layout gather**
   - current 16ch/4s layout forces 8 byte loads and shifts per pair-u64 compare unit
   - RV32 has no single 64-bit load/compare here

2. **Run termination overhead**
   - every emitted run pays capacity checks, output stores, varint count generation, and abort check
   - mixed SPI-like data can produce many short runs

3. **Generic count coding**
   - current varint is good for compactness, but branchy
   - for `run < 128`, which is common, a specialized one-byte fast path should be cheaper

4. **Current frame semantics**
   - per-pair RLE either emits `(u64 value, run count)` records or falls back to pair RAW
   - mixed dense regions inside a pair are not represented as literal sub-blocks, so high-transition sections either waste RLE effort or force RAW for the whole pair

## External Algorithm Survey

### PackBits / Literal-Run Blocks

PackBits-style RLE uses block headers that distinguish verbatim/literal spans from repeated runs. Michael Dipperstein's RLE discussion describes why literal blocks avoid expansion on short runs and how PackBits encodes copy blocks and run blocks separately: https://michaeldipperstein.github.io/rle.html

Relevance:

- very relevant for mixed SPI/UART data
- avoids per-singleton RLE records
- suggests a PRLE v2 format with `literal block` and `run block` packets per pair
- requires host decoder support if used in product frames

### WAH / EWAH Word-Aligned Bitmap RLE

FastBit's WAH description emphasizes word-aligned compression for CPUs operating on words rather than bytes: https://sdm.lbl.gov/fastbit/compression.html

EWAHBoolArray supports 16/32/64-bit word sizes and notes that 64-bit words generally favor performance over compactness: https://github.com/lemire/ewahboolarray

Relevance:

- validates the current decision to operate on word-sized units instead of bits
- supports staying with pair-u64 units for speed
- suggests a frame format with word-aligned literal/fill containers instead of varint per run

### Roaring Bitmap Hybrid Containers

The Roaring paper notes that many bitmap compression schemes rely on RLE, but unsorted/high-entropy data benefits from hybrid uncompressed/packed/RLE containers. It reports much faster behavior than traditional RLE bitmap alternatives in many cases: https://arxiv.org/abs/1603.06549

CRoaring explicitly targets high-performance low-level implementation close to hardware and uses hardware-specific optimized paths: https://github.com/RoaringBitmap/CRoaring

Relevance:

- reinforces the product definition: use RLE where useful, use raw-buffer/raw containers where entropy is high
- per-pair or per-segment adaptive containers are more promising than forcing one encoding for an entire capture

### StreamVByte / Control-Data Separation

StreamVByte separates integer control bytes from encoded data bytes and is designed around SIMD decoding: https://arxiv.org/abs/1709.08990 and https://github.com/fast-pack/streamvbyte

Relevance:

- the control/data separation idea is useful for a future host-friendly frame format
- the SIMD performance result is not directly portable to ESP32-P4
- run counts in this LA path are small enough that a simple one-byte fast path likely beats importing a full integer codec

### TurboRLE

TurboRLE reports high RLE throughput with element-width variants and SIMD acceleration: https://github.com/powturbo/Turbo-Run-Length-Encoding

Relevance:

- useful as a reference point: high-performance RLE chooses element widths and SIMD paths
- not directly portable to ESP32-P4 because the fastest paths rely on SIMD
- the repository is GPL-2.0, so product firmware should not copy code from it

## Optimization Plan

### 1. Specialize Current Pair-U64 Emit

Low risk, no protocol change.

Changes to benchmark first:

- remove `run < UINT32_MAX` from the hot loop for this fixed-block encoder
  - current maximum run is bounded by `word_count`, not by `UINT32_MAX`
- use pointer-based output instead of `offset + dst` arithmetic on every run
  - keep `uint8_t *out`
  - keep `uint8_t *limit`
  - keep `uint8_t *abort_limit = dst + raw_pair_len`
- inline a run-count fast path:
  - if `run < 128`, write one count byte directly
  - only call a slow varint helper for larger runs
- combine capacity checks for the common short-run case:
  - common record size is `8 + 1 = 9` bytes
  - check `out + 9 <= limit` once
- keep the existing generic varint helper for uncommon long runs

Expected benefit:

- small to moderate
- likely best when mixed data has many short RLE runs
- should be measured; this is not guaranteed to fix 40MHz margin alone

### 2. Test Unrolled Gather Variants

Medium risk, no protocol change.

Benchmark variants:

- unroll 2 pair-u64 units per loop
- unroll 4 pair-u64 units per loop
- keep current scalar loop as baseline

Goal:

- reduce loop branch cost
- give the compiler more room to schedule `lbu/slli/or` work

Risk:

- previous quartet experiment showed that reducing passes can still lose if ALU/register pressure rises
- accept only if benchmark proves faster on P4

### 3. Add PackBits/WAH-Style Segment Codec Benchmark

Higher payoff, likely host protocol extension if promoted to product.

Frame idea per 2-channel pair:

- `RUN_U64`: header + repeated u64 value + run length
- `LITERAL_U64`: header + count + literal u64 words
- optional `RAW_PAIR_BYTES`: header + count + raw pair bytes for dense segments

Why:

- mixed SPI-like data often has long idle regions and dense bursts
- current whole-pair RLE vs whole-pair RAW decision is too coarse
- literal blocks avoid `9 bytes per unique 8-byte word` expansion and avoid late full-pair fallback

This directly borrows the useful part of PackBits/WAH/Roaring: adaptive literal/run containers.

### 4. Improve Input Layout If BitScrambler Allows It

Highest structural payoff, but depends on BitScrambler/PPA feasibility.

Ideal input for current RLE:

- one pair-u64 unit stored contiguously as 8 bytes
- then the hot loop becomes one or two aligned word loads plus compare
- eliminates the current 8 strided byte loads and shift/or tree

If BitScrambler cannot output this layout directly, PPA/DMA2D macroblock experiments may still be worth testing, but only if the transform cost is lower than the current gather cost.

### 5. Keep High Entropy Out Of PRLE Streaming

Product behavior should remain:

- low entropy: PRLE to PSRAM/USB blocks
- high entropy: bounded raw-buffer capture
- if PSRAM fills before host drains, stop sampling and report overflow; do not silently drop

This matches the Roaring-style hybrid lesson: raw containers are the correct answer for high-entropy data.

## Recommended Next Patch

Do not immediately rewrite the product encoder. Add a benchmark-only RLE emit A/B mode first:

1. `current_pair_u64_emit`
2. `specialized_pair_u64_emit`
   - no impossible max-run branch
   - pointer output
   - one-byte run-count fast path
3. `unroll2_pair_u64_emit`
4. `unroll4_pair_u64_emit`
5. `segment_literal_run_pair_u64_emit`
   - benchmark protocol only
   - compare output size and encode time

Use the existing internal-RAM synthetic SPI-like data, with the same `32320 B` block and dual-core pair split. Report:

- avg/max us per block
- cycles per pair-u64 unit
- emitted bytes
- RLE/RAW/literal segment counts
- compression ratio
- 40MHz realtime margin

Target:

- keep current known-good pair-u64 format as production baseline
- accept the specialized emit only if byte-for-byte equivalent and faster
- only promote segment literal/run format after host decoder and captured waveform validation exist

## Bottom Line

The current `rle_emit` is already reasonably optimized C in IRAM/O3, but it is still paying for a layout-mismatch gather and a generic per-run output format. The most pragmatic CPU-only improvement is a specialized emitter with a short-run fast path. The larger product improvement is not another pure RLE variant; it is a PackBits/WAH/Roaring-style hybrid segment frame that can represent dense bursts as literals/raw and idle regions as runs.
