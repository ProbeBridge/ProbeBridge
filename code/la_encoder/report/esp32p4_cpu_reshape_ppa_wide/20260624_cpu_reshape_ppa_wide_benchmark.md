# ESP32-P4 CPU reshape + wide RGB565 PPA benchmark

Date: 2026-06-24

Route: `code/la_encoder/esp32p4_pair_word_bench/main/cpu_reshape_ppa_wide`

## Purpose

Test whether the original one-pass BitScrambler output layout
`raw[group * 8 + pair]` can be reshaped cheaply by CPU using aligned `u64`
stores, then transposed by PPA as a wider RGB565 image.

This route does not modify hbprobe firmware.

## Layout

Input block size remains the hbprobe LA DMA block:

- `BENCH_DMA_BLOCK_BYTES = 32256`
- `BENCH_GROUP_COUNT = 4032`
- one group = 8 pair bytes = 16 channels x 4 samples

CPU reshape:

```c
dst[(group & 3) * 8064 + (group >> 2) * 8] =
    *(uint64_t *)&raw[group * 8];
```

The reshaped RGB565 image is:

- input: `4032 x 4` pixels, RGB565
- output after PPA rotate/flip: `4 x 4032` pixels, RGB565
- selected transform: rotation `270ccw`, `mirror_x=1`, `mirror_y=0`

After PPA, each output row is 8 bytes:

- row = `(group >> 2) * 4 + pair2`
- col = `group & 3`
- each pixel contains two adjacent pair bytes

This row can be loaded as one aligned `u64`, but it is a pair2/interleaved
unit, not the existing single-pair `u64` word format.

## Commands

```powershell
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

Serial capture: COM23, 115200 baud, reset via RTS.

## Board result

Board:

- ESP32-P4 revision v1.0
- CPU frequency: 360 MHz
- PSRAM: 32 MB, 200 MHz
- input: `random16`, seed `0x12345678`
- logical duration: 1 s
- frames: `2481`

Raw log summary:

```text
reshape_probe verify=ok
ppa_rgb565_wide variant=cw_horizontal_mirror rotation=270ccw mirror_x=1 mirror_y=0 ret=0x0 us=1901 verify=ok
ppa_rgb565_wide_selected ret=0x0 valid=1 rotation=270ccw mirror_x=1 mirror_y=0 ppa_us=1901

result name=cpu_reshape_u64_mod4_only frames=2481 total_us=448202 verify=ok
result name=cpu_reshape_u64_mod4_ppa_blocking frames=2481 total_us=2885201 ppa_us=2425284 encode_us=451140 verify=ok
result name=ppa_out_row_u64_load_only frames=2481 total_us=167908 verify=ok
result name=ppa_out_row_u32_load_only frames=2481 total_us=223762 verify=ok
complete=ok reshape_verify=0 ppa_verify=0
```

Per block:

| Path | Time |
| --- | ---: |
| CPU aligned `u64` reshape only | `180.654 us/block` |
| CPU reshape inside PPA run | `181.838 us/block` |
| PPA wide RGB565 transpose only | `977.543 us/block` |
| CPU reshape + blocking PPA total | `1162.919 us/block` |
| PPA output direct row `u64` load only | `67.678 us/block` |
| PPA output direct `u32` load only | `90.190 us/block` |

## Conclusion

The aligned CPU reshape itself is viable: about `181 us/block`, much lower than
the earlier full CPU pair gather path.

The wide RGB565 PPA geometry is not viable on this board as tested. PPA takes
about `978 us/block`, which is well above the 40 MHz block period
(`403.2 us/block`).

The output-side direct loads are cheap. If a hardware route can produce this
layout faster, direct pair2-row `u64` token encoding or direct `u32` token
encoding is realistic. With RGB565, however, the natural unit is adjacent two
pairs over four groups. It is not the current single-pair `u64` format unless
CPU performs extra byte-lane deinterleave.
