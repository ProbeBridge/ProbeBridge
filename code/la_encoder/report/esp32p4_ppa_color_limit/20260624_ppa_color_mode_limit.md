# ESP32-P4 PPA color-mode pixel-vs-byte limit test

Date: 2026-06-24

## Goal

Distinguish whether the current PPA SRM transpose timing is mainly limited by
pixel processing or internal-memory byte bandwidth.

The active firmware route was changed to:

`code/la_encoder/esp32p4_pair_word_bench/main/ppa_width_sweep/ppa_width_sweep_benchmark.c`

It now runs two orthogonal tests:

1. Same image bytes and same input row bytes, different pixel counts.
2. Same pixel count, different bytes per pixel and therefore different memory
   bytes.

All buffers are allocated from:

`MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`

So this measures internal DMA RAM input to internal DMA RAM output.

## Build / Flash

- `idf.py -C code/la_encoder/esp32p4_pair_word_bench build`: pass
- `idf.py -C code/la_encoder/esp32p4_pair_word_bench -p /dev/cu.usbmodem1301 flash monitor`: pass
- Board: ESP32-P4 rev v1.3 over built-in USB Serial/JTAG
- PPA burst: `PPA_DATA_BURST_LENGTH_128`
- Frames per case: `2481`
- Verify: all cases `ok`

## Test 1: Same Bytes, Different Pixels

All cases use `64512` image bytes and `4032` input row bytes.

| Mode | Geometry | Pixels | Image bytes | Avg PPA |
|---|---:|---:|---:|---:|
| RGB565 | `2016 x 16` | 32256 | 64512 | `520.962 us` |
| RGB888 | `1344 x 16` | 21504 | 64512 | `370.006 us` |
| ARGB8888 | `1008 x 16` | 16128 | 64512 | `294.163 us` |

Result: with the same byte count, the time drops strongly as pixel count drops.
That does not look byte-bandwidth limited.

## Test 2: Same Pixels, Different Bytes

All cases use `32256` pixels and `2016 x 16` geometry.

| Mode | Image bytes | Total input+output bytes | Avg PPA |
|---|---:|---:|---:|
| RGB565 | 64512 | 129024 | `521.062 us` |
| RGB888 | 96768 | 193536 | `521.257 us` |
| ARGB8888 | 129024 | 258048 | `521.224 us` |

Result: with the same pixel count, increasing bytes per pixel by 2x does not
change the timing in a measurable way.

## Interpretation

The current PPA SRM transpose is primarily limited by pixel/macroblock handling,
not by internal-memory byte bandwidth.

This changes the Gray8 estimate:

- A single logical future Gray8 block has `32256` pixels.
- The current `RGB565 block*2` proxy also has `32256` pixels, but twice the
  byte traffic of Gray8.
- Since the same-pixel test shows 2/3/4 bytes per pixel are almost identical,
  the extra RGB565 bytes are not the dominant cost.

Therefore the best current proxy for future Gray8 on this geometry is about
`521 us/block`, not `302 us * 2 = 604 us` and not half of that because Gray8 has
half the bytes.

This is still above the `403.2 us` 40 MHz block period, unless v3.2 silicon's
Gray8 path or SRM implementation is materially faster than the v1.3 RGB path.

## Raw Key Lines

```text
ppa_color_result suite=same_bytes mode=RGB565 width_px=2016 height=16 bpp=2 pixels=32256 image_bytes=64512 avg_ppa_milli=520962 verify=ok
ppa_color_result suite=same_bytes mode=RGB888 width_px=1344 height=16 bpp=3 pixels=21504 image_bytes=64512 avg_ppa_milli=370006 verify=ok
ppa_color_result suite=same_bytes mode=ARGB8888 width_px=1008 height=16 bpp=4 pixels=16128 image_bytes=64512 avg_ppa_milli=294163 verify=ok
ppa_color_result suite=same_pixels mode=RGB565 width_px=2016 height=16 bpp=2 pixels=32256 image_bytes=64512 avg_ppa_milli=521062 verify=ok
ppa_color_result suite=same_pixels mode=RGB888 width_px=2016 height=16 bpp=3 pixels=32256 image_bytes=96768 avg_ppa_milli=521257 verify=ok
ppa_color_result suite=same_pixels mode=ARGB8888 width_px=2016 height=16 bpp=4 pixels=32256 image_bytes=129024 avg_ppa_milli=521224 verify=ok
```
