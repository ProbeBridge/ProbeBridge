# LA PRLE PC entropy/RLE diagnostics - 2026-06-19

Base commit: `656fa67de9d1fdcec556715848b39aa632996cf1`
(`la: tune tx testbench drive strength`).

## Goal

Verify the current PRLE entropy/RLE policy on the PC without guessing from
waveform names. The diagnostic should answer whether Gray/counter data should
force many RAW pairs, and whether current firmware has accidentally become
RLE-only.

## Files changed

- `code/hbprobe/tools/la_prle_entropy_diag.c`

This is a standalone host C diagnostic. It does not change firmware, USB
protocol, BitScrambler code, PRLE output format, or capture behavior.

## Implementation

The tool ports the relevant firmware logic from `hbprobe_la.c`:

- `hbprobe_la_prle_direct_raw_pair()`
- `hbprobe_la_prle_pair_entropy_raw_precheck()`
- `hbprobe_la_word_rle_emit_16x4_pair_u64()`
- `hbprobe_la_prle_emit_16x4_pair_raw()`
- final per-pair RAW/RLE fallback rule

It supports:

- generated `gray16`
- generated `counter16`
- generated `counter8clk`
- generated simple `spi-dense`
- existing raw-buffer files via `--raw-file`

The generated patterns produce the current 16ch/4-sample group-major layout and
apply the same direct raw-pair rotation used by firmware.

## Build checks

Native macOS build:

```sh
cc -O3 -std=c11 -Wall -Wextra -pedantic \
  code/hbprobe/tools/la_prle_entropy_diag.c \
  -o /tmp/la_prle_entropy_diag
```

RISC-V compile-to-assembly check:

```sh
/Users/franklong/.espressif/tools/riscv32-esp-elf/esp-15.2.0_20251204/riscv32-esp-elf/bin/riscv32-esp-elf-gcc \
  -O3 -std=c11 -Wall -Wextra -S \
  code/hbprobe/tools/la_prle_entropy_diag.c \
  -o /tmp/la_prle_entropy_diag_rv32.s
```

Result: both checks passed. The RISC-V assembly file has 1319 lines.

QEMU/Spike were not installed. We did not install them because they would not
model ESP32-P4 IRAM/cache/PSRAM/DMA2D/dual-core behavior closely enough to be a
reliable performance proxy.

## Results

Command:

```sh
/tmp/la_prle_entropy_diag --source gray16 --repeat 10000 --quiet
/tmp/la_prle_entropy_diag --source counter16 --repeat 10000 --quiet
/tmp/la_prle_entropy_diag --source counter8clk --repeat 10000 --quiet
/tmp/la_prle_entropy_diag --raw-file capture/la_drive_strength_20260619/hb_gray16_40m_drive00.raw --repeat 10000 --quiet
/tmp/la_prle_entropy_diag --raw-file capture/counter16_sweep_20260619/hb_counter16_d0_20m_sample_40m.raw --repeat 10000 --quiet
```

| Source | entropy_raw_mask | rle_mask | raw_mask | group_raw_direct | payload_len | ratio_x1000 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| generated gray16 | `0x04` | `0xfb` | `0x04` | 0 | 6360 | 5071.7 |
| generated counter16 | `0x04` | `0xfb` | `0x04` | 0 | 7080 | 4555.9 |
| generated counter8clk | `0x04` | `0xfb` | `0x04` | 0 | 6360 | 5071.7 |
| raw-buffer `hb_gray16_40m_drive00.raw` | `0x18` | `0xe7` | `0x18` | 0 | 9355 | 3448.0 |
| raw-buffer `hb_counter16_d0_20m_sample_40m.raw` | `0x18` | `0xe7` | `0x18` | 0 | 9762 | 3304.2 |

Native macOS timing is included only as a smoke/perf trend. It is not a P4
cycle estimate.

## Pair detail

Generated `gray16`:

| logical pair | raw pair | transitions/sample | force RAW | final |
| ---: | ---: | ---: | ---: | --- |
| 0 | 7 | 0/63 | 0 | RLE |
| 1 | 0 | 0/63 | 0 | RLE |
| 2 | 1 | 63/63 | 1 | RAW |
| 3 | 2 | 24/63 | 0 | RLE |
| 4 | 3 | 6/63 | 0 | RLE |
| 5 | 4 | 1/63 | 0 | RLE |
| 6 | 5 | 0/63 | 0 | RLE |
| 7 | 6 | 0/63 | 0 | RLE |

Actual raw-buffer `hb_gray16_40m_drive00.raw`:

| logical pair | raw pair | transitions/sample | force RAW | final |
| ---: | ---: | ---: | ---: | --- |
| 0 | 7 | 2/63 | 0 | RLE |
| 1 | 0 | 2/63 | 0 | RLE |
| 2 | 1 | 2/63 | 0 | RLE |
| 3 | 2 | 63/63 | 1 | RAW |
| 4 | 3 | 48/63 | 1 | RAW |
| 5 | 4 | 13/63 | 0 | RLE |
| 6 | 5 | 6/63 | 0 | RLE |
| 7 | 6 | 2/63 | 0 | RLE |

## Conclusions

1. Current firmware is not RLE-only by default.

   Host selector 7 is only enabled by `--prle-force-rle`. In normal/default
   mode the firmware computes `entropy_raw_force_mask`, forces high-entropy
   pairs to RAW, and only attempts RLE on the remaining pairs.

2. `raw_mask=0x0004` is plausible for ideal generated Gray/counter data under
   the current pair-u64 entropy definition.

   The generated `gray16`, `counter16`, and `counter8clk` all produce
   `entropy_raw_mask=0x04`, `rle_mask=0xfb`, `raw_mask=0x04`. Therefore the
   previous assumption that Gray/counter must force many RAW pairs was wrong for
   this specific pair-u64 layout.

3. Existing raw-buffer captures do not exactly match the synthetic layout.

   The checked 40MHz raw-buffer Gray/counter files produce `raw_mask=0x18`,
   not `0x04`. This indicates that actual capture alignment/mapping/phase
   differs from the current synthetic generator, or that the first raw block in
   the file starts at a different BitScrambler grouping phase.

4. The next debug target is alignment/mapping, not a new RLE policy.

   Before optimizing the encoder again, we should make one firmware-captured
   PRLE block and the PC-generated input block byte-identical at the
   16ch/4s group-major level. Then the PC diagnostic can predict exactly the
   firmware `rle_mask/raw_mask/run_count/encoded_len`.

## Recommended next step

Add a firmware/host diagnostic that dumps the first direct-internal raw block
used by PRLE before encoding, then run `la_prle_entropy_diag --raw-file` on
that exact block. This avoids ambiguity from raw-buffer capture start phase and
lets us compare the PC result directly with firmware status:

- `last_rle_mask`
- `last_raw_mask`
- `profile_pair_rle_emit_count`
- `profile_pair_raw_emit_count`
- `profile_pair_raw_entropy_count`
- `frame_len`

After that, optimize only the stage that is proven slower than the b76e74a
baseline.
