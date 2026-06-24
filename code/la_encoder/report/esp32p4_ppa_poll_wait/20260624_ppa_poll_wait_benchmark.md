# ESP32-P4 PPA poll-wait benchmark

Scope:

```text
Technique route: PPA RGB565 reorder with busy-poll wait
Code directory: code/la_encoder/esp32p4_pair_word_bench/main/ppa_poll_wait
Entry file: ppa_poll_wait/ppa_poll_wait_benchmark.c
Shared helpers: main/esp32p4_pair_word_bench.c, main/bench_common.h
```

Goal:

```text
Measure how much time is saved by replacing the benchmark's
ppa_rgb565_wait_pair2_major()->xSemaphoreTake() wait with a poll loop.
```

Implementation:

```text
- Active CMake route changed from ppa_only/ppa_only_benchmark.c to
  ppa_poll_wait/ppa_poll_wait_benchmark.c.
- PPA submit still uses the IDF PPA API and driver transaction queue.
- The user callback increments an atomic done_count.
- The wait path busy-polls done_count instead of blocking on a FreeRTOS
  semaphore.
- Queue depth remains 2.
```

Important limitation:

```text
This route removes the user-level xSemaphoreTake wait path, but it does not
remove the IDF PPA driver's internal DMA2D EOF ISR, transaction recycle path,
or engine queue management. A no-ISR/no-driver-recycle version requires a
separate fast SRM register/DMA2D path.
```

Markers:

```text
GPIO4: poll wait marker, high while spinning for done_count
GPIO5: submit marker, high while submitting a PPA transaction
GPIO2: reserved encode marker
GPIO3: reserved DMA marker
Selftest: GPIO4, GPIO5, GPIO2, GPIO3 each drive high for 5 ms before the run.
```

Build and flash:

```text
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

Board result:

```text
la_encoder_p4_rgb565_ppa_poll_wait duration_us=1000000 frame_count=2481 block_bytes=32256 raw_blocks=5 input_blocks=3 output_blocks=3/4 groups=4032 words_per_pair=504 rgb565_groups_per_row=2 ppa_out=2016x8 row_lanes=16 row_words=252 ppa_queue_depth=2 speed_opt=1 phase_timing=1 input=random16 seed=0x12345678 token_mixed=1 route=ppa_poll_wait
ppa_rgb565 variant=cw_horizontal_mirror rotation=270ccw mirror_x=1 mirror_y=0 ret=0x0 us=1426 verify=ok
ppa_poll_markers poll_gpio=4 poll_mask=0x00000001 submit_gpio=5 submit_mask=0x00000002 encode_gpio=2 encode_mask=0x00000004 dma_gpio=3 dma_mask=0x00000008
result name=ppa_rgb565_poll_wait frames=2481 bytes=80027136 total_us=1225247 ppa_us=1225247 encode_us=0 dma_us=0 total_mib_s=62.289 verify=ok
complete=ok verify=0 done_count=2481
```

Comparison:

```text
semaphore wait route: total_us=1226335, avg=494.29 us/block
poll wait route:      total_us=1225247, avg=493.85 us/block
improvement:          1088 us over 2481 blocks, about 0.44 us/block
```

Conclusion:

```text
The user-level xSemaphoreTake wait is not a meaningful contributor to the
current roughly 494 us/block PPA-only time. The remaining cost is dominated by
the PPA/DMA2D hardware transaction and IDF driver's submit/recycle/config path,
not the task blocking primitive itself.
```
