# PSRAM Bandwidth Benchmark - 2026-06-14

## Base

- Base commit: `38f88cd la: add explicit raw buffer capture mode`
- Goal: add and run a direct PSRAM bandwidth benchmark on ESP32-P4.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added a narrow USB vendor request:

```text
HBPROBE_REQ_PSRAM_BENCH = 0x13
```

Host command:

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-bench --buffer-bytes N --iterations M
```

The firmware allocates a cache-line-aligned PSRAM buffer and measures:

- CPU 32-bit sequential stores into PSRAM
- CPU 32-bit sequential reads/checksum from PSRAM
- `memset()` to PSRAM
- `memcpy()` PSRAM -> internal 64KiB bounce buffer
- `memcpy()` internal 64KiB bounce buffer -> PSRAM
- `memcpy()` PSRAM -> PSRAM, only if a second PSRAM buffer can be allocated

The benchmark uses large buffers to reduce L2 cache-only effects. It does not use GDMA and does not modify the LA streaming path.

## Build And Flash

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: PASS
- `idf.py build`: PASS
- Initial flash attempt on `/dev/cu.usbmodem0001A00000001`: failed, not a ROM loader at that moment.
- Entered ROM using existing `boot-rom` vendor command.
- `idf.py -p /dev/cu.usbmodem11301 flash`: PASS

Flash log identified the chip as:

```text
ESP32-P4 revision v1.3
Features: Dual Core + LP Core, 400MHz
```

Note: the current project config still builds with the conservative rev0-compatible settings:

```text
CONFIG_ESP32P4_REV_MIN_0=y
CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=360
CONFIG_SPIRAM_SPEED=200
CONFIG_SPIRAM_MODE_HEX=y
```

## Results

### 8MiB Buffer, 5 Iterations

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-bench --buffer-bytes 8388608 --iterations 5
```

Heap:

```text
psram_free_before: 33462664
psram_largest_before: 33030144
internal_free_before: 160952
internal_largest_before: 90112
internal_chunk_bytes: 65536
alloc_error: 0
```

| Test | Bytes | Time us | B/s | MB/s | MiB/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| write32 CPU store | 41,943,040 | 525,187 | 79,863,058 | 79.863 | 76.163 |
| read32 CPU checksum | 41,943,040 | 519,478 | 80,740,743 | 80.741 | 77.000 |
| memset PSRAM | 41,943,040 | 504,456 | 83,145,090 | 83.145 | 79.293 |
| memcpy PSRAM -> internal | 41,943,040 | 401,382 | 104,496,564 | 104.497 | 99.656 |
| memcpy internal -> PSRAM | 41,943,040 | 489,995 | 85,598,914 | 85.599 | 81.633 |
| memcpy PSRAM -> PSRAM | 41,943,040 | 776,645 | 54,005,420 | 54.005 | 51.504 |

### 16MiB Buffer, 3 Iterations

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-bench --buffer-bytes 16777216 --iterations 3
```

Heap:

```text
psram_free_before: 33462664
psram_largest_before: 33030144
internal_free_before: 160952
internal_largest_before: 90112
internal_chunk_bytes: 65536
alloc_error: 2
```

`alloc_error=2` means the first 16MiB PSRAM buffer allocated, but the second 16MiB PSRAM buffer for PSRAM-to-PSRAM copy did not fit. Other tests are valid.

| Test | Bytes | Time us | B/s | MB/s | MiB/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| write32 CPU store | 50,331,648 | 630,386 | 79,842,585 | 79.843 | 76.144 |
| read32 CPU checksum | 50,331,648 | 623,336 | 80,745,613 | 80.746 | 77.005 |
| memset PSRAM | 50,331,648 | 604,706 | 83,233,253 | 83.233 | 79.377 |
| memcpy PSRAM -> internal | 50,331,648 | 481,541 | 104,522,040 | 104.522 | 99.680 |
| memcpy internal -> PSRAM | 50,331,648 | 583,241 | 86,296,484 | 86.296 | 82.299 |
| memcpy PSRAM -> PSRAM | unavailable | unavailable | unavailable | unavailable | unavailable |

## Interpretation

Measured CPU/cache path bandwidth is much lower than the physical AP HEX PSRAM data-port peak:

```text
200MHz * DDR * 16bit / 8 = 800 MB/s theoretical data-port peak
```

The measured values are still consistent with the LA direct raw-buffer results:

- 40MHz x 16ch raw input requires about `80,000,000 B/s`.
- CPU sequential write/read loops land around `80 MB/s`.
- libc `memset` / chunked internal-to-PSRAM copy are around `83-86 MB/s`.
- PSRAM-to-internal memcpy reads are faster, around `104 MB/s`.
- PSRAM-to-PSRAM memcpy is much slower, around `54 MB/s`, because it consumes both read and write paths plus cache traffic.

This supports the current architecture conclusion:

- Direct PARLIO/GDMA-to-PSRAM bounded capture at 40MHz x 16ch is plausible and already measured near the required 80MB/s active window.
- CPU ISR copy or CPU-side repacking into PSRAM is too close to the limit for robust 40MHz continuous work.
- PSRAM physical bus is not the only bottleneck; CPU/cache/AXI/memcpy path behavior dominates these software benchmarks.

## Next Recommendations

1. Add a GDMA memory-to-memory PSRAM benchmark if ESP-IDF exposes a clean M2M DMA path on P4.
2. Add CPU frequency comparison after updating project rev config for the actual v1.3 chip, especially 360MHz vs 400MHz.
3. Keep high-rate LA capture on direct DMA paths; avoid ISR memcpy into PSRAM for 40MHz x 16ch.
