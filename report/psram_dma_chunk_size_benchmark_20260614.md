# PSRAM DMA Chunk Size Follow-up - 2026-06-14

## Context

Base commit: `6e5b111 bench: add dma psram memory benchmark`

Question: the previous DMA internal-to-internal benchmark used a 32KiB chunk, which is small and may stay hot in cache. This follow-up attempts to increase benchmark chunk size and records the actual memory limit.

## Changes

- Increased PSRAM-to-PSRAM DMA benchmark chunk from 256KiB to 1MiB.
- Changed internal benchmark allocation strategy:
  - First try one larger combined internal DMA allocation and split it into two buffers.
  - If that gives less than 32KiB per side, fall back to the previous two independent internal DMA buffers.
- Kept the benchmark result fields and host protocol unchanged.

## Cache / Internal SRAM Constraint

Current cache config:

- `CONFIG_CACHE_L2_CACHE_SIZE=0x20000`
- L2 cache size: 128KiB
- Cache line size: 64B

At runtime before the benchmark:

- Internal free: 160,856 bytes
- Internal largest free block: 90,112 bytes

The combined DMA-capable internal allocation could not provide two buffers large enough to exceed the 128KiB L2 cache. The best stable internal benchmark chunk remains 32KiB per buffer using two independent allocations.

This means the internal SRAM-to-SRAM benchmark is still a hot-cache / small-buffer measurement. It should not be interpreted as full-SRAM streaming bandwidth beyond cache capacity.

## 8MiB x5 Result After Chunk Change

Total bytes per test: 41,943,040 bytes

| Test | Rate B/s | MB/s | MiB/s |
|---|---:|---:|---:|
| CPU write32 PSRAM | 79,948,610 | 79.949 | 76.245 |
| CPU read32 PSRAM checksum | 81,136,839 | 81.137 | 77.378 |
| CPU memset PSRAM | 83,668,207 | 83.668 | 79.792 |
| CPU memcpy PSRAM -> internal | 114,352,892 | 114.353 | 109.055 |
| CPU memcpy internal -> PSRAM | 87,390,254 | 87.390 | 83.342 |
| CPU memcpy PSRAM -> PSRAM | 53,728,974 | 53.729 | 51.240 |
| CPU memcpy internal -> internal | 536,417,746 | 536.418 | 511.568 |
| DMA PSRAM -> internal | 83,877,859 | 83.878 | 79.992 |
| DMA internal -> PSRAM | 116,663,671 | 116.664 | 111.259 |
| DMA PSRAM -> PSRAM | 69,879,909 | 69.880 | 66.643 |
| DMA internal -> internal | 117,673,411 | 117.673 | 112.222 |

Status:

- `internal_chunk_bytes=32768`
- `dma_chunk_bytes=32768`
- `dma_psram_chunk_bytes=1048576`
- `alloc_error=0`
- `dma_error=0`

## Interpretation

- Increasing PSRAM DMA chunk to 1MiB slightly improves PSRAM -> PSRAM DMA compared with the earlier 256KiB chunk run:
  - Previous: about 68.56 MB/s
  - Current: about 69.88 MB/s
- Internal SRAM -> SRAM still uses 32KiB chunks because larger DMA-capable internal buffers are not available in the running firmware.
- CPU internal -> internal remains much faster than DMA because it is measuring a small hot-buffer loop, not a cache-cold full SRAM stream.
- DMA internal -> internal remains dominated by the ESP-IDF blocking async memcpy transaction path: descriptor setup, queue/lock operations, GDMA start, ISR EOF, semaphore wakeup, and cache maintenance path.

## Recommendation

To measure cache-cold internal SRAM-to-SRAM bandwidth, use a dedicated benchmark firmware or early-boot benchmark that reserves two large internal DMA buffers before USB/TinyUSB/LA tasks allocate memory. The normal hbprobe runtime does not currently have enough contiguous internal DMA SRAM to allocate two buffers larger than the 128KiB cache.
