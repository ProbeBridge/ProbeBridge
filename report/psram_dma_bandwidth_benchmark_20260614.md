# PSRAM DMA Bandwidth Benchmark - 2026-06-14

## Context

Base commit: `4623a3d bench: add psram bandwidth benchmark`

The earlier `psram-bench` measured CPU load/store, `memset`, and CPU `memcpy` only. This patch adds ESP-IDF async memcpy / AXI-GDMA blocking copy tests and an internal SRAM-to-SRAM comparison.

## Files Changed

- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/CMakeLists.txt`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

- Added `esp_driver_dma` dependency and used `esp_async_memcpy`.
- PSRAM benchmark buffers are now allocated with:
  - `MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`
- Internal benchmark buffers are now allocated with:
  - `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`
- DMA copies are chunked:
  - PSRAM <-> internal SRAM: `dma_chunk_bytes`, observed 32768 bytes
  - PSRAM -> PSRAM: `dma_psram_chunk_bytes`, 262144 bytes
- Added benchmark result fields:
  - `dma_error`
  - `dma_chunk_bytes`
  - `dma_psram_chunk_bytes`
  - `dma_psram_to_internal_*`
  - `dma_internal_to_psram_*`
  - `dma_psram_to_psram_*`
  - `memcpy_internal_to_internal_*`
  - `dma_internal_to_internal_*`

## Build

`idf.py build`: pass

## 8MiB x5 Result

Total bytes per test: 41,943,040 bytes

| Test | Rate B/s | MB/s | MiB/s |
|---|---:|---:|---:|
| CPU write32 PSRAM | 77,414,534 | 77.415 | 73.828 |
| CPU read32 PSRAM checksum | 80,961,429 | 80.961 | 77.211 |
| CPU memset PSRAM | 81,498,499 | 81.498 | 77.723 |
| CPU memcpy PSRAM -> internal | 114,127,926 | 114.128 | 108.841 |
| CPU memcpy internal -> PSRAM | 84,963,932 | 84.964 | 81.028 |
| CPU memcpy PSRAM -> PSRAM | 52,275,306 | 52.275 | 49.854 |
| CPU memcpy internal -> internal | 533,904,963 | 533.905 | 509.171 |
| DMA PSRAM -> internal | 83,886,247 | 83.886 | 80.000 |
| DMA internal -> PSRAM | 116,632,528 | 116.633 | 111.229 |
| DMA PSRAM -> PSRAM | 68,561,714 | 68.562 | 65.386 |
| DMA internal -> internal | 117,645,356 | 117.645 | 112.195 |

Status:

- `alloc_error=0`
- `dma_error=0`
- PSRAM free/largest before and after: `33462664 / 33030144`
- Internal free/largest before: `160856 / 90112`
- Internal DMA chunk: 32768 bytes

## 16MiB x3 Result

Total bytes per single-buffer test: 50,331,648 bytes

| Test | Rate B/s | MB/s | MiB/s |
|---|---:|---:|---:|
| CPU write32 PSRAM | 77,288,121 | 77.288 | 73.708 |
| CPU read32 PSRAM checksum | 80,943,903 | 80.944 | 77.194 |
| CPU memset PSRAM | 81,217,804 | 81.218 | 77.455 |
| CPU memcpy PSRAM -> internal | 114,225,779 | 114.226 | 108.934 |
| CPU memcpy internal -> PSRAM | 84,979,052 | 84.979 | 81.042 |
| CPU memcpy internal -> internal | 536,458,911 | 536.459 | 511.607 |
| DMA PSRAM -> internal | 83,759,463 | 83.759 | 79.879 |
| DMA internal -> PSRAM | 116,664,537 | 116.665 | 111.260 |
| DMA internal -> internal | 117,750,549 | 117.751 | 112.296 |

Status:

- `alloc_error=0x2`: second 16MiB PSRAM buffer could not be allocated.
- This disables PSRAM -> PSRAM tests for the 16MiB run.
- Largest free PSRAM block before the test was 33,030,144 bytes, so two 16MiB DMA-capable buffers plus allocator overhead do not fit reliably.
- `dma_error=0`

## Interpretation

- The previous benchmark did not measure DMA. This patch now measures AXI-GDMA memory copy paths.
- Direct CPU load/store and `memset` to PSRAM are about 77-81 MB/s.
- CPU `memcpy` PSRAM -> internal is faster than DMA in this blocking/chunked benchmark, likely because DMA setup/completion overhead is included per 32KiB chunk.
- DMA internal -> PSRAM is faster than CPU `memcpy` internal -> PSRAM in this run.
- DMA PSRAM -> PSRAM improves over CPU PSRAM -> PSRAM, but remains well below theoretical PSRAM bus bandwidth.
- Internal SRAM -> SRAM CPU `memcpy` is much faster than DMA for this benchmark: about 534-536 MB/s vs about 118 MB/s. For small/chunked memory copies, CPU copy is clearly better.

## Product Implication

For the LA direct raw-memory path, the validated high-rate result is still the PARLIO/GDMA direct write into PSRAM payload, not CPU or async-memcpy copying. Async memcpy is useful for explicit post-processing or transfer experiments, but it should not be assumed to beat CPU copy unless the chunk size, pipeline depth, and cache synchronization model are tuned for that specific path.
