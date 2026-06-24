# ESP32-P4 BitScrambler pair2_time2 Benchmark - 2026-06-24

## Purpose

Evaluate whether BitScrambler RAM-to-RAM passes can reduce CPU pair gather
cost by producing a two-group time-contiguous pair layout before token/mix
encoding.

The retained benchmark is a layout + load-only route. It does not yet integrate
the full token encoder.

## BitScrambler Limits Checked

Checked against ESP-IDF `bitscrambler.rst`, `tools/bsasm.py`, and the local
official ESP32-P4 TRM Chapter 59:

- Input source bits from DMA are only the current 64-bit input register
  (`0..63`).
- One instruction bundle can have only one `read` and one `write`.
- Read/write sizes are limited to `0/8/16/32` bits.
- Output register is 32 bits.
- ESP32-P4 BitScrambler instruction memory is small enough that byte-by-byte
  state-preserving transposes are not practical.

The initial native 1-pass idea needed source bits `64..127` for two native
16-channel groups, so it was removed instead of leaving a failed branch.

## Implemented Route

Directory:

```text
code/la_encoder/esp32p4_pair_word_bench/main/bs_loopback_pair2_time2
```

Active CMake route:

```text
bs_loopback_pair2_time2/bs_pair2_time2_benchmark.c
```

Bitscrambler programs:

```text
bs_half0_16ch_4s_half4_compact.bsasm
bs_half1_16ch_4s_half4_compact.bsasm
bs_half4_compact_to_time2.bsasm
```

Pass sequence per 32256-byte raw sample block:

1. Native 16ch sample-major -> compact half0 pairs 0..3.
2. Native 16ch sample-major -> compact half1 pairs 4..7.
3. Compact half4 -> two-group time2 layout.

Final valid output is 32256 bytes:

```text
half0: pairs 0..3, 16128 bytes
half1: pairs 4..7, 16128 bytes
```

Within each half, every two 4-sample groups produce 8 bytes:

```text
p0[g0], p0[g1], p1[g0], p1[g1],
p2[g0], p2[g1], p3[g0], p3[g1]
```

The CPU load function reads one pair2 word with four aligned `u32` loads and
forms two pair `u64` values:

```text
even = x0[15:0] | x1[15:0]<<16 | x2[15:0]<<32 | x3[15:0]<<48
odd  = x0[31:16] | x1[31:16]<<16 | x2[31:16]<<32 | x3[31:16]<<48
```

This reduces the two-pair gather source loads from 16 byte loads to 4 word
loads.

## Build

Command:

```text
python .\flash_pair_word_bench.py --build-only
```

Result: pass.

The three `.bsasm` files also pass direct `bsasm.py` assembly for ESP32-P4.
Each program assembles to 3 instructions and no LUT words.

## Board Test

Command:

```text
python .\flash_pair_word_bench.py -p COM23
```

Input mode:

```text
random16, seed=0x12345678
frame_count=2481
block_bytes=32256
sample_rate target=40 MHz
```

Raw 40 MHz block interval:

```text
16128 samples / 40 MHz = 403.2 us/block
```

Result:

```text
complete_repack=ok
last_bytes_half0=16129
last_bytes_half1=16129
last_bytes_time2=32257
verify=ok
checksum=0xdddf4737
```

Timing:

```text
repack frames=2481
repack total_us=992689
program_load_us=78985
bitscrambler_run_us=901232
avg_ns_per_block=400116
avg_program_load_ns_per_block=31835
avg_bs_run_ns_per_pass=121084
```

Load-only on final layout:

```text
complete_load=ok
load_only total_us=373644
avg_ns_per_block=150602
avg_ns_per_pair_word=37
pair2_load_ops=5001696
u32_load_ops=20006784
checksum=0xfec9b822
```

## Interpretation

The 3-pass layout is functionally correct and produces the intended pair2
time-contiguous layout.

Performance is not sufficient as a full product path by itself:

```text
3 * 121.084 us BitScrambler run = 363.252 us/block
program load overhead             = 31.835 us/block
total measured repack             = 400.116 us/block
40 MHz input budget               = 403.2 us/block
```

So this route leaves almost no time for token/mix encoding. The load-only
portion confirms that once this layout exists, CPU pair loading is much cheaper
than the earlier half4 byte-stride gather, but producing the layout with three
serial BitScrambler passes consumes the budget.

## Next Optimization Direction

This test suggests the main bottleneck remains data layout formation, not the
pair-word load after a better layout exists.

Potential next routes:

1. Avoid per-block program reloads, if a two-BitScrambler or peripheral-attached
   arrangement can keep programs resident.
2. Pipeline the three passes with capture/encode only if there is an independent
   data path that prevents the same BitScrambler instance from serializing all
   work.
3. Revisit whether a two-pass layout can be made acceptable by trading a small
   compression-ratio loss for fewer Bitscrambler passes.
