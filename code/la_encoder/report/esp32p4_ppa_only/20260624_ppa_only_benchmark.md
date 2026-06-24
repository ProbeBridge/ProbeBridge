# ESP32-P4 PPA-only benchmark

Scope:

```text
Technique route: PPA-only RGB565 reorder benchmark
Code directory: code/la_encoder/esp32p4_pair_word_bench/main/ppa_only
Entry file: ppa_only/ppa_only_benchmark.c
Shared helpers: main/esp32p4_pair_word_bench.c, main/bench_common.h
```

Code split:

```text
- PPA-only benchmark app_main() and run loop moved to:
  code/la_encoder/esp32p4_pair_word_bench/main/ppa_only/ppa_only_benchmark.c
- Shared declarations/constants added to:
  code/la_encoder/esp32p4_pair_word_bench/main/bench_common.h
- CMake now builds ppa_only/ppa_only_benchmark.c as the active benchmark entry.
```

Marker changes:

```text
GPIO4: wait marker, high while waiting for a PPA completion
GPIO5: submit marker, high while submitting a PPA transaction
GPIO2: reserved encode marker
GPIO3: reserved DMA marker

Selftest: GPIO4, GPIO5, GPIO2, GPIO3 each drive high for 5 ms before the run.
```

The old pipeline marker assumed the dedicated GPIO out mask always used
contiguous low bits. The marker init now maps the actual bits returned by
`dedic_gpio_get_out_mask()` by bit position, so it does not depend on a fixed
absolute mask value.

Build and flash:

```text
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

Result after split and marker update:

```text
la_encoder_p4_rgb565_ppa_only duration_us=1000000 frame_count=2481 block_bytes=32256 raw_blocks=5 input_blocks=3 output_blocks=3/4 groups=4032 words_per_pair=504 rgb565_groups_per_row=2 ppa_out=2016x8 row_lanes=16 row_words=252 ppa_queue_depth=2 speed_opt=1 phase_timing=1 input=random16 seed=0x12345678 token_mixed=1 route=ppa_only
ppa_rgb565 variant=cw_horizontal_mirror rotation=270ccw mirror_x=1 mirror_y=0 ret=0x0 us=1482 verify=ok
ppa_rgb565_selected ret=0x0 valid=1 rotation=270ccw mirror_x=1 mirror_y=0 ppa_us=1482
ppa_only_markers wait_gpio=4 wait_mask=0x00000001 submit_gpio=5 submit_mask=0x00000002 encode_gpio=2 encode_mask=0x00000004 dma_gpio=3 dma_mask=0x00000008
ppa_only_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5
result name=ppa_rgb565_only frames=2481 bytes=80027136 total_us=1226335 ppa_us=1226335 encode_us=0 dma_us=0 total_mib_s=62.234 verify=ok
complete=ok verify=0
```

Notes:

```text
- Timing remains effectively equal to the queued PPA-only baseline:
  previous total_us=1226106, current total_us=1226335.
- GPIO4 is no longer one long queue-active level. It marks each wait phase.
- GPIO5 marks submit/config overhead separately.
```
