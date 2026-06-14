# PSRAM Bandwidth Gap Investigation - 2026-06-14

## Context

Base commit: `0630c69 bench: increase psram dma chunk benchmark`

Question: the board is configured for 200MHz 16-bit DDR PSRAM, whose data-phase line rate is often described as about 800MB/s. The measured CPU/GDMA memory-copy rates are only about 50-120MB/s. This report investigates why the usable software bandwidth is far below the line-rate number.

## Files Changed

- `code/hbprobe/main/main.c`

The benchmark now sets:

```c
dma_config.dma_burst_size = 32;
```

This only affects the `psram-bench` DMA benchmark path. It does not change LA capture, USB, PARLIO, RLE, RAW pack, or product data paths.

## Configuration Confirmed

Current firmware configuration:

- CPU default frequency: `360MHz`
- PSRAM mode: `CONFIG_SPIRAM_MODE_HEX=y`
- PSRAM speed: `CONFIG_SPIRAM_SPEED_200M=y`
- PSRAM data mode: 16-line HEX mode, DDR/DTR
- L2 cache: `128KiB`
- Cache line size: `64B`
- Flash mode in this build: DIO 40MHz

ESP-IDF source confirms that ESP32-P4 HEX PSRAM is 16-line PSRAM mode. At 200MHz, the timing code uses a 400MHz MSPI MPLL source divided down to 200MHz PSRAM clock.

## Driver / Hardware Path Findings

The 800MB/s figure is the data-phase theoretical line rate:

```text
200MHz * 16 bits * DDR / 8 = 800MB/s
```

The application does not normally get this as sustained `memcpy` bandwidth. CPU and GDMA traffic reaches PSRAM through cache/MMU, AXI, MSPI bridge, FIFO, command/address/dummy cycles, and driver/cache synchronization.

Relevant ESP-IDF details:

- AP HEX PSRAM cache access uses `SYNC_READ` / `SYNC_WRITE` command configuration.
- Read transaction has command/address/dummy overhead:
  - command: 16 bits
  - address: 32 bits
  - read dummy at 200MHz: 26 bits
- Write transaction has command/address/dummy overhead:
  - command: 16 bits
  - address: 32 bits
  - write dummy at 200MHz: 12 bits
- PSRAM controller enables split transactions and sets page size to 2048 bytes.
- PSRAM controller FIFO max is 64 bytes.
- ESP-IDF async memcpy default DMA burst size is 16.
- ESP-IDF's own async memcpy tests use burst size 32 for PSRAM arbitration, with a comment that PSRAM bandwidth may be insufficient if burst size is 64.
- The GDMA async memcpy implementation allocates descriptors per transaction and performs cache sync / EOF semaphore synchronization in the blocking wrapper.

These are all signs that the measured benchmark path is not a single long, perfect 800MB/s burst. It is a cache and DMA transaction path with many fixed and per-block costs.

## Burst Size Experiment

Benchmark command:

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-bench --buffer-bytes 8388608 --iterations 5
```

Total bytes per test: 41,943,040 bytes.

### DMA Burst 16

This is the result from the previous chunk-size report, after the PSRAM DMA chunk was increased to 1MiB.

| Test | MB/s | MiB/s |
|---|---:|---:|
| DMA PSRAM -> internal | 83.878 | 79.992 |
| DMA internal -> PSRAM | 116.664 | 111.259 |
| DMA PSRAM -> PSRAM | 69.880 | 66.643 |
| DMA internal -> internal | 117.673 | 112.222 |

### DMA Burst 32

After setting `dma_config.dma_burst_size = 32`:

| Test | MB/s | MiB/s |
|---|---:|---:|
| DMA PSRAM -> internal | 95.173 | 90.764 |
| DMA internal -> PSRAM | 116.601 | 111.161 |
| DMA PSRAM -> PSRAM | 99.948 | 95.318 |
| DMA internal -> internal | 117.617 | 112.168 |

Status:

- `internal_chunk_bytes=32768`
- `dma_chunk_bytes=32768`
- `dma_psram_chunk_bytes=1048576`
- `alloc_error=0`
- `dma_error=0`

Burst 32 materially improves reads from PSRAM and PSRAM-to-PSRAM DMA:

- PSRAM -> internal: about 83.9MB/s to 95.2MB/s
- PSRAM -> PSRAM: about 69.9MB/s to 99.9MB/s

It does not improve internal -> PSRAM much, suggesting that path is limited elsewhere.

## CPU Benchmark Reference

With burst 32 firmware, the CPU results for the same 8MiB x5 run were:

| Test | MB/s | MiB/s |
|---|---:|---:|
| CPU write32 PSRAM | 78.697 | 75.051 |
| CPU read32 PSRAM checksum | 81.081 | 77.324 |
| CPU memset PSRAM | 82.857 | 79.017 |
| CPU memcpy PSRAM -> internal | 114.313 | 109.015 |
| CPU memcpy internal -> PSRAM | 87.538 | 83.482 |
| CPU memcpy PSRAM -> PSRAM | 52.969 | 50.514 |
| CPU memcpy internal -> internal | 536.068 | 511.234 |

The internal-to-internal CPU number is a small internal buffer measurement and remains cache/hot-buffer dominated. The benchmark cannot currently allocate two large contiguous internal DMA buffers beyond the 128KiB L2 cache in the full firmware runtime.

## Why This Can Be 8x Below Line Rate

The gap is not explained by one issue. It is the combination of:

1. `800MB/s` is a data-pin line-rate upper bound, not a software copy guarantee.
2. CPU PSRAM access is cache/MMU mediated; cache refill/writeback granularity and miss handling dominate random or streaming CPU loops.
3. MSPI transactions have command, address, dummy, and latency overhead.
4. The PSRAM controller FIFO is only 64 bytes, so sustained traffic is sensitive to burst length and arbitration.
5. The controller uses split/page transactions; the configured page size is 2048 bytes.
6. AXI/MSPI bridge and FIFO timing impose constraints beyond the PSRAM pin rate.
7. The blocking async memcpy benchmark includes descriptor setup, cache sync, GDMA start, interrupt completion, and semaphore wakeup.
8. DMA burst size matters. Default 16-byte burst left performance on the table; 32-byte burst improved PSRAM read and PSRAM-to-PSRAM results.
9. 64-byte bursts should not be assumed safe; ESP-IDF tests explicitly warn that PSRAM bandwidth may be insufficient at burst size 64.

## Product Implication

For hbprobe, the relevant high-rate LA path is direct PARLIO/GDMA write into PSRAM, not CPU `memcpy` or blocking async memcpy. That direct path has already observed roughly the expected 40MHz x 16ch input rate, near 80,000,000 B/s, because it avoids CPU copying and normal streaming encode.

The benchmark results mean:

- CPU PSRAM loops are realistically around 80-115MB/s in this firmware.
- Blocking async DMA one-way copies are around 95-117MB/s with burst 32.
- Blocking async DMA PSRAM-to-PSRAM is around 100MB/s with burst 32.
- Do not claim 800MB/s application-level PSRAM copy bandwidth.
- It is still reasonable to support 40MHz x 16ch bounded raw capture into PSRAM, because that requires about 80MB/s write bandwidth on a direct peripheral DMA path, not 800MB/s.

## Recommended Next Checks

- Add a runtime register/status dump to confirm PSRAM bit mode, clock divider, dummy cycles, and DTR mode from hardware registers.
- Add a benchmark option for DMA burst 16/32/64, but keep 64 as experimental and validate data integrity.
- On ESP32-P4 revisions that support it, test `CONFIG_SPIRAM_SPEED_250M` only after checking board signal integrity.
- Benchmark direct peripheral-to-PSRAM DMA separately from async memcpy to keep product claims tied to the real LA capture path.
