# ESP32-P4 RGB565 PPA width sweep

Date: 2026-06-24

Route:

```text
code/la_encoder/esp32p4_pair_word_bench/main/ppa_width_sweep
```

Purpose:

```text
Find whether changing the RGB565 proxy surface width can materially reduce
PPA transpose time before continuing encoder optimization.
```

Build/flash:

```bash
. /Users/franklong/esp/esp-idf/export.sh >/tmp/pair_bench_idf_export.log
idf.py -C code/la_encoder/esp32p4_pair_word_bench -p /dev/cu.usbmodem1301 flash monitor
```

Hardware:

```text
ESP32-P4 rev v1.3
USB mode: USB-Serial/JTAG
```

All cases used the same 32256-byte RGB565 buffer and ran 2481 blocks. The
operation was RGB565 transpose with `rotation=270ccw`, `mirror_x=1`,
`mirror_y=0`. All cases verified ok.

## Results

`avg_total_us` includes the blocking PPA API call loop overhead. `avg_ppa_us`
is the sum of per-call timings around `ppa_do_scale_rotate_mirror()`. Values
below are converted from the firmware's milli-us fields.

| width px | row bytes | height | group-aligned | groups/row | avg total us/block | avg PPA us/block | note |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 4 | 8 | 4032 | yes | 1 | 984.204 | 981.686 | old_narrow |
| 8 | 16 | 2016 | yes | 2 | 522.103 | 519.679 | gpr2 |
| 16 | 32 | 1008 | yes | 4 | 303.031 | 300.631 | gpr4 |
| 32 | 64 | 504 | yes | 8 | 306.112 | 303.620 | gpr8 |
| 64 | 128 | 252 | yes | 16 | 307.634 | 305.192 | gpr16 |
| 84 | 168 | 192 | yes | 21 | 327.279 | 324.824 | gpr21 |
| 96 | 192 | 168 | yes | 24 | 312.490 | 310.122 | gpr24 |
| 112 | 224 | 144 | yes | 28 | 341.089 | 338.665 | gpr28 |
| 126 | 252 | 128 | no | 0 | 307.210 | 304.761 | user_252byte_not_group_aligned |
| 128 | 256 | 126 | yes | 32 | 308.340 | 305.900 | gpr32_near_user |
| 144 | 288 | 112 | yes | 36 | 303.024 | 300.580 | gpr36 |
| 168 | 336 | 96 | yes | 42 | 330.295 | 327.839 | gpr42 |
| 192 | 384 | 84 | yes | 48 | 361.817 | 359.365 | gpr48 |
| 224 | 448 | 72 | yes | 56 | 407.436 | 405.018 | gpr56 |
| 252 | 504 | 64 | yes | 63 | 305.289 | 302.832 | gpr63_current |
| 288 | 576 | 56 | yes | 72 | 334.673 | 332.236 | gpr72 |
| 336 | 672 | 48 | yes | 84 | 302.349 | 299.875 | gpr84 |
| 384 | 768 | 42 | yes | 96 | 333.317 | 330.972 | gpr96 |
| 448 | 896 | 36 | yes | 112 | 374.079 | 371.616 | gpr112 |
| 504 | 1008 | 32 | yes | 126 | 298.998 | 296.574 | gpr126 |
| 672 | 1344 | 24 | yes | 168 | 372.496 | 370.078 | gpr168 |
| 1008 | 2016 | 16 | yes | 252 | 296.837 | 294.399 | gpr252 |
| 2016 | 4032 | 8 | yes | 504 | 520.844 | 518.387 | gpr504 |

Best measured width:

```text
best_width_px=1008
best_group_width_px=1008
avg_total=296.837 us/block
avg_ppa=294.399 us/block
```

## Interpretation

The user-suggested `252 byte / 126 RGB565 pixel` case is valid for raw RGB565
PPA measurement but it is not compatible with the earlier requirement that a
row contain whole 8-byte BitScrambler groups. It splits group rows because
`252 % 8 != 0`. It also was not faster than the current `252 px x 64` folded
case.

The best group-aligned width is `1008 px`, corresponding to:

```text
row_bytes = 2016
groups_per_row = 252
height = 16
```

This preserves whole 8-byte group movement and gives a 16-byte contiguous time
segment per PPA output row. That is still directly readable as `2 x u64` by the
encoder.

Width tuning alone only reduced PPA from roughly `305 us/block` to roughly
`297 us/block` in the pure PPA sweep. This is below the 403.2 us/block capture
period for RGB565 proxy PPA, but not enough to make a conservative Gray8 x2
estimate fit under 403.2 us/block.

## 2x block Gray8 compute-scale simulation

The sweep was rerun with:

```text
PWS_BLOCK_SCALE=2
total_bytes=64512
total_pixels=32256
total_groups=8064
```

This uses RGB565 PPA with twice the original input bytes, so it processes the
same number of pixels as a future Gray8 PPA pass over one 32256-byte logical LA
block. It is conservative for memory traffic because RGB565 moves 64512 bytes
of input/output payload while the target Gray8 path would move 32256 bytes.

All cases verified ok.

| width px | row bytes | height | group-aligned | groups/row | avg total us/block2 | avg PPA us/block2 | note |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 4 | 8 | 8064 | yes | 1 | 1903.357 | 1900.948 | old_narrow |
| 8 | 16 | 4032 | yes | 2 | 979.175 | 976.765 | gpr2 |
| 16 | 32 | 2016 | yes | 4 | 530.669 | 528.233 | gpr4 |
| 32 | 64 | 1008 | yes | 8 | 529.954 | 527.555 | gpr8 |
| 64 | 128 | 504 | yes | 16 | 536.584 | 534.205 | gpr16 |
| 84 | 168 | 384 | yes | 21 | 586.416 | 584.016 | gpr21 |
| 96 | 192 | 336 | yes | 24 | 562.145 | 559.746 | gpr24 |
| 112 | 224 | 288 | yes | 28 | 545.451 | 543.057 | gpr28 |
| 126 | 252 | 256 | no | 0 | 537.682 | 535.278 | user_252byte_not_group_aligned |
| 128 | 256 | 252 | yes | 32 | 538.003 | 535.599 | gpr32_near_user |
| 144 | 288 | 224 | yes | 36 | 550.729 | 548.327 | gpr36 |
| 168 | 336 | 192 | yes | 42 | 546.663 | 544.262 | gpr42 |
| 192 | 384 | 168 | yes | 48 | 549.996 | 547.616 | gpr48 |
| 224 | 448 | 144 | yes | 56 | 611.110 | 608.705 | gpr56 |
| 252 | 504 | 128 | yes | 63 | 535.837 | 533.461 | gpr63_current |
| 288 | 576 | 112 | yes | 72 | 529.921 | 527.505 | gpr72 |
| 336 | 672 | 96 | yes | 84 | 581.038 | 578.639 | gpr84 |
| 384 | 768 | 84 | yes | 96 | 651.294 | 648.886 | gpr96 |
| 448 | 896 | 72 | yes | 112 | 745.098 | 742.707 | gpr112 |
| 504 | 1008 | 64 | yes | 126 | 532.295 | 529.888 | gpr126 |
| 672 | 1344 | 48 | yes | 168 | 529.394 | 526.999 | gpr168 |
| 1008 | 2016 | 32 | yes | 252 | 526.565 | 524.143 | gpr252 |
| 2016 | 4032 | 16 | yes | 504 | 523.808 | 521.440 | gpr504 |
| 4032 | 8064 | 8 | yes | 1008 | 974.726 | 972.252 | gpr1008 |

Best measured 2x-block width:

```text
best_width_px=2016
best_group_width_px=2016
avg_total=523.808 us/block2
avg_ppa=521.440 us/block2
```

For the currently selected `fold=252` geometry:

```text
RGB565 proxy, 1x compute: 1008 x 16, avg_total=296.837 us
RGB565 2x block, same width: 1008 x 32, avg_total=526.565 us
RGB565 2x block, Gray8-equivalent width: 2016 x 16, avg_total=523.808 us
```

This is materially better than the naive `2 * 302 us = ~604 us` estimate from
the full-path RGB565 measurement, but still above the 403.2 us logical block
period.
