# LA Single EP IN Benchmark - 2026-06-15

Base commit: `c893c36 la: benchmark pair word rle paths`

## Goal

Add a dedicated LA EP85 IN benchmark for measuring whether one USB HS bulk IN
endpoint can approach the practical high-speed limit, and whether already
cache-synced PSRAM sample blocks can be sent directly.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

New CMSIS-DAP vendor requests:

- `HBPROBE_REQ_LA_EP_IN_BENCH_CONFIG`
- `HBPROBE_REQ_LA_EP_IN_BENCH_START`
- `HBPROBE_REQ_LA_EP_IN_BENCH_STOP`
- `HBPROBE_REQ_LA_EP_IN_BENCH_STATUS`

Host command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-ep-in-bench \
  --source psram|internal \
  --seconds 1.5 \
  --chunk-size 262144 \
  --async-depth 8 \
  --buffer-bytes 4194304 \
  --block-bytes 65024
```

Two benchmark source modes were added:

- `psram`: allocate PSRAM DMA sample blocks, fill them, asynchronously run
  `esp_cache_msync()` per block, then submit only synced blocks to LA EP85.
- `internal`: submit a single internal DMA block through the same LA EP85 path,
  as the single-endpoint ceiling reference.

The USB path is benchmark-only. Normal LA streaming, compression policy,
BitScrambler, RAW/RLE encoders, and host LA frame protocol were not changed.

The block size is capped at `65024` bytes. Testing showed larger endpoint
transfer lengths can produce invalid zero-length completion behavior, matching
the existing source benchmark's 65024-byte transfer size.

Benchmark buffers are released after STOP once both cache sync and endpoint
in-flight transfer are complete, so normal LA capture is not starved of
internal DMA memory.

## Results

All runs used LA EP85 only, `chunk_size=262144`, and no USB errors.

| Mode | Async depth | Host rate | Host MiB/s | Device fail counters |
| --- | ---: | ---: | ---: | --- |
| internal DMA | 4 | 36.45 MB/s | 34.76 MiB/s | claim=0 xfer=0 stale=0 |
| internal DMA | 8 | 36.43 MB/s | 34.74 MiB/s | claim=0 xfer=0 stale=0 |
| internal DMA | 16 | 36.47 MB/s | 34.78 MiB/s | claim=0 xfer=0 stale=0 |
| PSRAM direct, synced | 4 | 20.45 MB/s | 19.51 MiB/s | claim=0 xfer=0 stale=0 |
| PSRAM direct, synced | 8 | 20.46 MB/s | 19.51 MiB/s | claim=0 xfer=0 stale=0 |
| PSRAM direct, synced | 16 | 20.46 MB/s | 19.52 MiB/s | claim=0 xfer=0 stale=0 |

Representative 1.5s runs:

- internal DMA source: `52.25 MiB in 1.505s`, `36.40 MB/s`
- PSRAM direct source: `29.25 MiB in 1.503s`, `20.40 MB/s`

PSRAM cache sync cost was not the bottleneck:

- 4MB PSRAM buffer split into 64 synced blocks.
- Typical sync average: 15-16 us per 65024-byte block.
- Worst observed sync: about 280-289 us.
- USB transfers only used already-synced blocks.

## Regression

Build passed:

```bash
idf.py build
```

Flashed successfully on `/dev/cu.usbmodem11101`.

Normal 5MHz LA streaming warm retry passed:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- host throughput: `3.19 MiB in 0.300s`, `11.17 MB/s`

One cold run immediately after benchmark showed a small startup-only
`rx_overflow=6`; a warm retry was clean. Benchmark buffers were confirmed
released afterward: LA status returned to about 143KB internal free and 77KB
largest internal block before normal capture.

## Conclusion

Single EP85 can reach about `36.4 MB/s` with an internal DMA source. This is
close to the practical USB HS bulk payload limit observed on this firmware and
host stack.

Direct DWC2/TinyUSB transfer from cache-synced PSRAM blocks is much slower,
about `20.4 MB/s`, and is insensitive to host async depth. The likely bottleneck
is the USB DMA path reading external PSRAM, not cache sync or host read queue
depth.

Product implication: for high-rate streaming near USB HS limits, the final USB
visible buffer should remain internal DMA memory. PSRAM sample blocks can still
be asynchronously cache-synced and staged, but a PSRAM-direct EP transfer path
should not be assumed to deliver full HS throughput.

## Recommended Next Patch

Add a benchmark mode with a small internal DMA bounce buffer fed from already
synced PSRAM blocks. That will measure the real cost of:

1. PSRAM synced block read,
2. memcpy into internal USB DMA buffer,
3. single EP85 transfer.

If the bounce path remains near 30-36 MB/s, it is the safer architecture for
continuous LA streaming. If it falls below the target, the next work should
focus on PSRAM read/copy scheduling and double-buffered USB submission cadence.
