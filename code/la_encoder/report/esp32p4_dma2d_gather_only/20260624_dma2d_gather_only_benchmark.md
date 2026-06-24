# ESP32-P4 DMA2D-only gather benchmark

Date: 2026-06-24

## Code route

- Code: `code/la_encoder/esp32p4_pair_word_bench/main/dma2d_gather_only/dma2d_gather_benchmark.c`
- Build selector: `code/la_encoder/esp32p4_pair_word_bench/main/CMakeLists.txt`
- Route: `dma2d_gather_only`
- Input layout: native bitscrambler output, `8 x 4032` bytes per DMA block.
- Output layout: pair-major, `8 x 4032` bytes per DMA block.
- Method: one DMA2D M2M 2D column copy per pair, 8 transactions per block.
- Important fix: M2M TX/RX must request `DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING`; without this, the first column transaction timed out.
- Task WDT is stopped only during the measured loop, then restarted, to avoid idle WDT serial logging contaminating the timing.

## Board test

- Board: ESP32-P4 on COM23
- Build command: `python .\flash_pair_word_bench.py -p COM23`
- Compiler optimization: `-O3`
- Input: `random16`, seed `0x12345678`
- DMA block bytes: `32256`
- Groups per block: `4032`
- Frames: `2481`
- Total bytes processed: `80027136`

Serial result:

```text
result name=dma2d_gather_only duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=80027136 loads=0 total_us=10092565 ppa_us=0 encode_us=0 dma_us=10092565 total_mib_s=7.562 last_rle_mask=0x00 last_raw_mask=0x00 entropy_raw_mask=0x00 checksum=0xe740ac2f verify=ok
complete=ok verify=0 done_count=19848
```

## Conclusion

DMA2D-only column gather is functionally correct, but too slow for this pipeline.

- Average per block: about `4068 us/block`.
- Throughput: about `7.56 MiB/s`.
- Transaction count: `2481 frames * 8 pairs = 19848`, matching `done_count`.

The bottleneck is transaction granularity and strided column access. This route is much slower than the PPA transpose routes measured earlier, so it is not a useful replacement for PPA-based reorder.
