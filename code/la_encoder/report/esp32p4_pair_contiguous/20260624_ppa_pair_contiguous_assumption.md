# ESP32-P4 folded Gray8 PPA assumption benchmark

Date: 2026-06-24

Code route:
`code/la_encoder/esp32p4_pair_word_bench/main/ppa_pair_contiguous`

## Purpose

Current ESP32-P4 silicon in hand does not support the required Gray8 PPA input
path. This benchmark uses RGB565 PPA only as a temporary geometry proxy, then
feeds the encoder a CPU-built buffer with the byte layout expected from a future
Gray8-capable ESP32-P4 v3.2.

The question being tested is:

```text
If PPA can output folded Gray8 rows where each row is a time-contiguous
pair-byte segment, is the remaining RLE/raw-mix encoder fast enough?
```

## Native input

The PARLIO RX + BitScrambler output is an `8 x 4032` byte matrix:

```text
M[pair, group] = raw[group * 8 + pair]
```

Each row is one 4-sample group:

```text
groupN: p0 p1 p2 p3 p4 p5 p6 p7
```

## Correct folded reshape

The reshape must move whole 8-byte group rows sideways. With `fold = 63`:

```text
segment_groups = 4032 / 63 = 64
input width    = 8 * 63 = 504 bytes
input height   = 64 rows
```

Mapping:

```text
seg = group / 64
y   = group % 64

folded[y, seg * 8 + pair] = M[pair, group]
```

This differs from `group % fold` striping. Striping creates `g0, g63, g126...`
or similar non-contiguous timelines after transpose. The correct reshape keeps
each PPA output row as a contiguous time segment.

## Assumed Gray8 PPA output

After Gray8 transpose, the desired output is:

```text
gray8_out[seg * 8 + pair, y] = M[pair, seg * 64 + y]
```

So each row is directly readable by the encoder:

```text
row 0:   p0 groups 0..63
row 1:   p1 groups 0..63
...
row 8:   p0 groups 64..127
...
row 496: p0 groups 3968..4031
```

The encoder treats the 63 row segments for the same pair as one logical stream:

```text
pair0 = row0, row8, row16, ..., row496
pair1 = row1, row9, row17, ..., row497
```

Because each segment has 64 bytes, the encoder can use direct aligned `u64`
loads, eight words per segment and 504 words per full pair stream. It can also
test `u32` units, sixteen words per segment and 1008 words per stream.

The benchmark keeps one prebuilt assumed Gray8 output block in internal RAM and
reuses it during the timed loop. This avoids spending another 96 KB on three
input variants; the benchmark is measuring transform/encode throughput, not
input entropy variation across blocks.

The printed `reshape_milli` phase is the CPU cost to build the folded PPA input
from the native `8 x 4032` BitScrambler output. Keep it in the budget unless a
later capture or DMA path can produce the folded input directly.

## RGB565 proxy and timing caveat

On current silicon, the benchmark builds the same folded input geometry and runs
RGB565 PPA:

```text
RGB565 input  = 252 x 64 pixels
RGB565 output = 64 x 252 pixels
```

RGB565 carries two Gray8 bytes per pixel. Future Gray8 PPA would process twice
as many pixels for the same 32256 input bytes. Therefore the benchmark prints:

```text
ppa_rgb565
ppa_gray8_x2_est
total_rgb565
total_gray8_x2_est
```

The `x2` number is a conservative pixel-throughput estimate, not a guarantee.
If PPA is mostly pixel/macroblock limited, Gray8 could approach 2x RGB565 time.
If it is mostly memory-bandwidth limited, the increase may be smaller because
the total bytes moved are the same.

## Interpretation

Use this route to decide whether the encoder side is worth pursuing for the
future Gray8-capable chip. The important pass/fail comparison is against the
40 MHz block period:

```text
4032 groups * 4 samples / 40 MHz = 403.2 us/block
```

## 2026-06-24 board run

Hardware and console:

```text
ESP32-P4 rev v1.3
USB mode: USB-Serial/JTAG
port: /dev/cu.usbmodem1301
```

The pair-word bench project was switched from UART console to USB Serial/JTAG
because this board only has the chip's built-in USB Serial/JTAG connected.

Build/flash command:

```bash
. /Users/franklong/esp/esp-idf/export.sh >/tmp/pair_bench_idf_export.log
idf.py -C code/la_encoder/esp32p4_pair_word_bench -p /dev/cu.usbmodem1301 flash monitor
```

Geometry printed by firmware:

```text
frame_count=2481
block_bytes=32256
groups=4032
samples=16128
fold=63
segment_groups=64
gray8_in_bytes=504x64
rgb565_in=252x64
rgb565_out=64x252
assumed_gray8_out=64x504
u64_words_per_segment=8
u64_words_per_stream=504
u32_words_per_segment=16
u32_words_per_stream=1008
```

Verification:

```text
folded_input_probe verify=ok
assumed_gray8_probe verify=ok
ppa_rgb565_folded_selected ret=0x0 valid=1 rotation=270ccw mirror_x=1 mirror_y=0
complete=ok u64_verify=0 u32_verify=0
```

Per-block timing:

| Path | reshape us/block | PPA RGB565 us/block | PPA Gray8 x2 estimate us/block | encoder us/block | total RGB565 us/block | total Gray8 x2 estimate us/block |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| u64 token mix | 175.116 | 310.644 | 621.288 | 567.136 | 1057.416 | 1368.060 |
| u32 token mix | 174.522 | 310.285 | 620.570 | 1013.270 | 1502.496 | 1812.781 |

Encode-only reference on the prebuilt assumed Gray8 output:

| Path | total us | frames | encoder us/block |
| --- | ---: | ---: | ---: |
| u64 token mix | 1353186 | 2481 | 545.419 |
| u32 token mix | 2470334 | 2481 | 995.701 |

Conclusion for the current setting:

```text
block period at 40 MHz = 403.2 us
```

The RGB565 PPA proxy alone is below the 403.2 us block period, so width
`252 RGB565 pixels` / `504 Gray8 bytes` is not obviously starving PPA for this
single transform. The full path is not fast enough: u64 is about
1057.416 us/block with measured RGB565 PPA and about 1368.060 us/block if
Gray8 PPA scales as 2x RGB565. The encoder is already the largest measured
phase on u64.

The x2 Gray8 number remains an estimate. RGB565 processes half as many pixels,
but moves the same total bytes as the target Gray8 geometry. If PPA is
pixel-throughput limited, Gray8 may approach the x2 estimate; if it is mostly
memory/burst limited, the real Gray8 delta may be smaller.

## 2026-06-24 width sweep and fold252 run

A pure RGB565 PPA width sweep found the fastest measured group-aligned proxy
surface at:

```text
RGB565 input  = 1008 x 16 pixels
RGB565 output = 16 x 1008 pixels
row_bytes     = 2016
groups/row    = 252
```

The user-suggested `252 byte / 126 pixel` case was measured too, but it is not
8-byte group-aligned and was not faster:

```text
126 px x 128: avg_total=307.210 us/block, avg_ppa=304.761 us/block
252 px x 64:  avg_total=305.289 us/block, avg_ppa=302.832 us/block
1008 px x16:  avg_total=296.837 us/block, avg_ppa=294.399 us/block
```

The folded route was then changed to `fold=252`, which gives:

```text
segment_groups=16
gray8_in_bytes=2016x16
rgb565_in=1008x16
rgb565_out=16x1008
assumed_gray8_out=16x2016
u64_words_per_segment=2
u64_words_per_stream=504
```

Verification:

```text
folded_input_probe verify=ok
assumed_gray8_probe verify=ok
ppa_rgb565_folded_selected ret=0x0 valid=1 rotation=270ccw mirror_x=1 mirror_y=0
complete=ok u64_verify=0 u32_verify=0
```

Per-block timing after changing to `fold=252`:

| Path | reshape us/block | PPA RGB565 us/block | PPA Gray8 x2 estimate us/block | encoder us/block | total RGB565 us/block | total Gray8 x2 estimate us/block |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| u64 token mix | 186.414 | 302.173 | 604.346 | 612.137 | 1105.313 | 1407.486 |
| u32 token mix | 185.841 | 301.713 | 603.426 | 1013.306 | 1505.324 | 1807.037 |

Compared with the earlier `fold=63` run, PPA improved only modestly:

```text
fold63  PPA RGB565 u64 path: 310.644 us/block
fold252 PPA RGB565 u64 path: 302.173 us/block
delta: about 8.471 us/block
```

The encoder got slower on u64 because the stream now has many more short
segments: `252` segments of `16 bytes` instead of `63` segments of `64 bytes`.
So the PPA low point is not automatically the full-pipeline low point unless
the encoder loop is optimized to avoid per-word segment address overhead.

## 2026-06-24 Gray8 compute-scale PPA simulation

To avoid relying only on the simple `RGB565 time * 2` estimate, the PPA width
sweep was rerun with the input/output buffers doubled:

```text
RGB565 bytes processed = 64512
RGB565 pixels processed = 32256
```

That matches the future Gray8 pixel count for one 32256-byte logical LA block,
but moves twice as many bytes as a real Gray8 path. Therefore this is a
conservative compute-scale simulation if memory traffic matters.

Best 2x-block PPA result:

```text
2016 x 16 RGB565 pixels
avg_total = 523.808 us
avg_ppa   = 521.440 us
```

Current fold252-shaped 2x result:

```text
1008 x 32 RGB565 pixels
avg_total = 526.565 us
avg_ppa   = 524.143 us
```

Implication:

```text
403.2 us/block target
~524 us simulated Gray8 compute scale
```

The measured compute-scale simulation is better than the naive
`302 us * 2 = 604 us` estimate, but still above the 40 MHz block period on the
current PPA path.
