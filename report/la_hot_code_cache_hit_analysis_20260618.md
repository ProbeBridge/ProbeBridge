# LA Hot Code Cache Placement Analysis - 2026-06-18

## Base

- Base commit: `9718fdf report: compare pair byte and u64 rle`
- Goal: judge whether LA/PRLE hot code cache hit rate is high enough, using the current ELF placement and benchmark timing evidence.
- Firmware change: none.

## Method

ESP-IDF's packaged `perfmon` component is Xtensa-only in this tree, so there is no ready ESP32-P4 RISC-V API that directly reports instruction cache hit/miss counters.

This analysis therefore uses:

- source placement attributes in `code/hbprobe/main/hbprobe_la.c`
- final ELF section and symbol addresses from `code/hbprobe/build/hbprobe.elf`
- existing PRLE/RLE benchmark jitter and stage timing
- ESP-IDF cache capability headers for ESP32-P4

Relevant source attributes:

```c
#define HBPROBE_LA_HOT_ATTR IRAM_ATTR __attribute__((optimize("O3")))
#define HBPROBE_LA_PRLE_HOT_ATTR HBPROBE_LA_HOT_ATTR
```

Current ELF section sizes:

| Section | Size |
| --- | ---: |
| `.iram0.text` | 116666 B |
| `.flash.text` | 348992 B |
| `.dram0.data` | 18494 B |
| `.dram0.bss` | 38400 B |

## Symbol Placement

The critical compare/emit helpers and PRLE pair encoder are in `.iram0.text`:

| Symbol | Address | Size | Placement |
| --- | ---: | ---: | --- |
| `hbprobe_la_put_u32` | `0x4ff03b6a` | 4 B | IRAM |
| `hbprobe_la_put_u64` | `0x4ff03b6e` | 6 B | IRAM |
| `hbprobe_la_varint_put` | `0x4ff03b74` | 44 B | IRAM |
| `hbprobe_la_word_rle_put_u64_run` | `0x4ff03f18` | 76 B | IRAM |
| `hbprobe_la_prle_emit_16x4_pair_raw` | `0x4ff04de4` | 50 B | IRAM |
| `hbprobe_la_word_rle_scan_16x4_pair_u64_fast_range` | `0x4ff05c18` | 346 B | IRAM |
| `hbprobe_la_word_rle_scan_16x4_pair_words` | `0x4ff05254` | 442 B | IRAM |
| `hbprobe_la_word_rle_emit_16x4_pair_u64` | `0x4ff0686a` | 530 B | IRAM |
| `hbprobe_la_prle_pair_encode_range` | `0x4ff06a7c` | 924 B | IRAM |
| `hbprobe_la_parlio_partial_cb` | `0x4ff0433c` | 2326 B | IRAM |

Some frame/task-level code remains in `.flash.text`:

| Symbol | Address | Size | Placement |
| --- | ---: | ---: | --- |
| `hbprobe_la_prle_psram_writer_task` | `0x40014c7a` | 758 B | Flash/cache |
| `hbprobe_la_prle_encode_pair_word_rle_frame` | `0x4001505e` | 990 B | Flash/cache |
| `hbprobe_la_prle_block_encode_task` | `0x40017e0a` | 1822 B | Flash/cache |

## Timing Evidence

Recent internal-RAM RLE benchmarks show low max/avg jitter in the actual inner-loop kernels:

| Scenario | Kernel | Avg / Max | Max/Avg |
| --- | --- | ---: | ---: |
| 10MHz SPI dense, 40MHz sample | pair-u64 single | 320 / 368 us | 1.15x |
| 10MHz SPI dense, 40MHz sample | pair-u64 dual/entropy | 201 / 219 us | 1.09x |
| 1MHz SPI sparse, 40MHz sample | pair-u64 single | 174 / 178 us | 1.02x |
| 1MHz SPI sparse, 40MHz sample | pair-u64 dual/entropy | 156 / 161 us | 1.03x |

This is consistent with the inner-loop code running from IRAM rather than suffering frequent instruction-cache misses.

The larger spikes seen in full pipeline tests are not shaped like inner-loop I-cache misses:

- 10MHz direct-internal-pair regression had pair-local timing around `404/451 us`, but wait/append/writer stages had larger spikes.
- 5MHz normal streaming can still hit high queue watermark under memory pressure even when RAW pack itself is stable.
- block-level PRLE showed worker participation/scheduling imbalance and raw queue overflow at 40MHz.

These point more strongly to scheduling, queue ownership, PSRAM/cache-sync/writeback, block assembly, and writer cadence than to instruction-cache hit rate in the RLE compare loop.

## ESP32-P4 Cache Notes

ESP-IDF headers confirm ESP32-P4 has shared instruction/data cache and writeback support:

```c
SOC_SHARED_IDCACHE_SUPPORTED = 1
SOC_CACHE_WRITEBACK_SUPPORTED = 1
SOC_CACHE_FREEZE_SUPPORTED = 1
SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE = 1
CACHE_LL_EXT_MEM_VIA_L2CACHE = 1
```

The tree also exposes an `ETS_AXI_PERF_MON_INTR_SOURCE` name for ESP32-P4 chip version >= 3.0, but there is no already-integrated public helper in this project for cache-hit accounting.

## Conclusion

For the current LA/PRLE realtime inner loops, instruction-cache hit rate is effectively high enough:

- the critical ISR and RLE/PRLE compare/emit functions are placed in IRAM
- the benchmark max/avg jitter is low in isolated hot-loop tests
- observed full-pipeline failures correlate with queue pressure, scheduling, PSRAM/cache-sync, and writer cadence

For the whole pipeline, this is not yet a measured numeric cache-hit-rate claim. Some frame/task-level code remains in flash and can still pay cache-miss cost, but the current evidence says it is not the first bottleneck.

## Recommendation

Do not spend the next optimization cycle on generic instruction-cache tuning.

Next steps with better payoff:

1. Keep `2ch-pair u64 RLE` inner loop in IRAM as the product realtime kernel.
2. Move only narrowly proven frame-level wrappers to IRAM if timing shows they are hot:
   - first candidate: `hbprobe_la_prle_encode_pair_word_rle_frame`
   - avoid moving large benchmark-only block task code unless that path becomes product code
3. Add a small diagnostic later to compare frame wrapper in flash vs IRAM under the same input block.
4. If exact cache-hit rate becomes necessary, investigate ESP32-P4 AXI/cache perf-monitor registers from TRM and add a benchmark-only counter dump.
5. Prioritize data path optimization now: dual-core worker scheduling, PSRAM append/writeback cadence, cache-sync batching, and bounded raw fallback behavior.

