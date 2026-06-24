# ESP32-P4 PPA fast SRM DMA2D enqueue benchmark

Date: 2026-06-24

Route:
- Code: `code/la_encoder/esp32p4_pair_word_bench/main/ppa_fast_srm/ppa_fast_srm_benchmark.c`
- Build active route: `ppa_fast_srm/ppa_fast_srm_benchmark.c`
- PPA mode: RGB565, native bitscrambler layout to pair2-major layout.
- Variant selected by probe: rotation `270ccw`, `mirror_x=1`, `mirror_y=0`.
- Input: `random16`, seed `0x12345678`.
- Frame count: 2481 blocks, block size 32256 bytes.

Implementation tested:
- Bypassed `ppa_do_scale_rotate_mirror()` PPA transaction queue.
- Per block still uses DMA2D `dma2d_enqueue()` so the IDF DMA2D driver performs normal channel pick, connect, start, ISR, and channel release.
- `on_job_picked` fills fixed PPA SRM/DMA2D settings and starts SRM directly.

Result:
- `run_done name=ppa_rgb565_fast_srm err=0x0`
- `frames=2481`
- `total_us=1229986`
- Average: about `495.76 us/block`
- Throughput: `62.049 MiB/s`
- `verify=ok`
- `checksum=0xf3d7e841`

Comparison:
- Previous PPA-only semaphore route: about `494.29 us/block`.
- Previous PPA poll-wait route: about `493.85 us/block`.
- This route is slightly slower, so bypassing the PPA driver transaction queue does not improve throughput in this test.

Notes:
- A lower-level direct DMA2D LL start attempt did not produce a valid transfer: RX/TX stayed idle with no EOF interrupt. That path was not kept as a valid benchmark result.
- Current evidence still points to the PPA/DMA2D reorder operation itself, not OS wait or PPA queue overhead, as the main bottleneck.
