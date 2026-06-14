# LA Raw Memory Direct DMA Benchmark - 2026-06-14

Base commit: `1f2c358 la: benchmark larger parlio raw memory nodes`

## Scope

This patch adds benchmark-only PARLIO raw-memory modes using `indirect_mount=false`. It does not change normal LA streaming, RLE/RAW/AUTO policy, RAW pack kernels, USB aggregation, BitScrambler code, or the host LA frame protocol.

Production LA streaming remains:

- `partial_rx_en = true`
- `indirect_mount = true`
- normal receive size = `4096` bytes

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added benchmark modes:

- `direct-internal-dma`
- `direct-psram-dma`

Both modes:

- use `partial_rx_en=true`
- use `indirect_mount=false`
- do not copy in ISR
- do not encode
- do not stream USB LA data
- record callback pointer/range metadata only
- auto-stop by target bytes through the existing raw-memory stop task

Host command:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode direct-internal-dma ...
hbprobe_bulk.py la-bench-raw-mem --mode direct-psram-dma ...
```

Direct mode semantics:

- `--buffer-bytes` controls the app-owned payload/transaction buffer size.
- `--rx-bytes` controls the soft delimiter EOF size. This matters because ESP32-P4 PARLIO soft delimiter `eof_data_len` is limited to `0xFFFF`, while direct PSRAM payloads may be much larger.
- `edata->data` is verified against the app-owned payload address range.

Added status fields:

- `raw_mem_direct_mode`
- `raw_mem_indirect_mount`
- `raw_mem_payload_addr`
- `raw_mem_payload_size`
- `raw_mem_payload_caps`
- `raw_mem_edata_addr_min`
- `raw_mem_edata_addr_max`
- `raw_mem_edata_out_of_range_count`
- `raw_mem_descriptor_wrap_count`
- `raw_mem_bytes_observed`

## Build And Flash

Build:

```bash
source ~/esp/esp-idf/export.sh && idf.py build
```

Result: pass.

Flash:

```bash
source ~/esp/esp-idf/export.sh && idf.py -p /dev/cu.usbmodem11401 flash
```

Result: pass.

## Direct Internal DMA

Payload:

- 64KB
- 64B aligned
- `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`
- `indirect_mount=0`
- `edata_out_of_range=0` in all runs

Initial default `rx-bytes=4096` worked semantically but did not reach the expected 40MHz throughput. Increasing `rx-bytes` to `32768` restored near-expected throughput.

| sample rate | target | rx-bytes | payload | observed | effective B/s | callbacks | block min/avg/max | wraps | rx_overflow |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 10MHz | 1MB | 4096 | 64KB | 1,052,601 | 18.9 MB/s | 513 | 57 / 2051 / 4032 | 30 | 0 |
| 20MHz | 1MB | 4096 | 64KB | 1,052,601 | 38.7 MB/s | 513 | 57 / 2051 / 4032 | 30 | 0 |
| 40MHz | 1MB | 4096 | 64KB | 1,050,105 | 41.8 MB/s | 536 | 57 / 1959 / 4032 | 31 | 0 |
| 40MHz | 1MB | 32768 | 64KB | 1,051,129 | 76.7 MB/s | 289 | 505 / 3637 / 4032 | 16 | 0 |
| 40MHz | 4MB | 32768 | 64KB | 4,198,329 | 79.2 MB/s | 1153 | 505 / 3641 / 4032 | 67 | 0 |

Conclusion: `indirect_mount=false` with internal DMA payload works. `edata->data` lies inside the app-owned payload range. The mode removes the driver internal-buffer copy. It is still a circular overwritten view, not block ownership.

## Direct PSRAM DMA

Allocation:

- requested caps: `MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`
- 64B aligned
- no fallback to internal RAM
- `edata_out_of_range=0` for successful 1MB payload runs

Successful 1MB payload runs:

| sample rate | target | rx-bytes | payload | observed | effective B/s | callbacks | block min/avg/max | wraps | rx_overflow |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 10MHz | 1MB | 32768 | 1MB | 1,052,601 | 19.1 MB/s | 290 | 256 / 3629 / 4032 | 1 | 0 |
| 20MHz | 1MB | 32768 | 1MB | 1,052,601 | 35.9 MB/s | 290 | 256 / 3629 / 4032 | 1 | 0 |
| 40MHz | 1MB | 32768 | 1MB | 1,052,601 | 64.6 MB/s | 290 | 256 / 3629 / 4032 | 1 | 0 |
| 10MHz | 4MB | 32768 | 1MB | 4,198,329 | 19.7 MB/s | 1157 | 256 / 3628 / 4032 | 4 | 0 |
| 20MHz | 4MB | 32768 | 1MB | 4,198,329 | 38.9 MB/s | 1157 | 256 / 3628 / 4032 | 4 | 0 |
| 40MHz | 4MB | 32768 | 1MB | 4,198,329 | 75.6 MB/s | 1157 | 256 / 3628 / 4032 | 4 | 0 |

Large PSRAM payload runs:

| payload | target | result |
|---:|---:|---|
| 4MB | 4MB | start control transfer failed with USB I/O error |
| 8MB | 4MB | start control transfer failed with USB I/O error |
| 8MB | 8MB | start control transfer failed with USB I/O error |

Increasing host control timeout to 10 seconds did not make 4MB/8MB payload start reliable. The device returned to idle after the failure. The most likely cause is the current PARLIO/GDMA link setup path for large app-owned direct payloads, not PSRAM allocation size alone; the board still reports a largest free PSRAM block around 33MB when idle.

## Bounded Burst Validity

Direct modes verify that DMA writes into app-owned payload and callbacks report addresses inside that payload. However:

- if `target_bytes <= payload_size`, the payload can represent a bounded raw burst, subject to callback/stop latency
- if `target_bytes > payload_size`, the payload is a circular overwritten view
- `raw_mem_descriptor_wrap_count` indicates wrap events, but it is not block ownership

Thus the 4MB target over a 1MB PSRAM payload proves sustained direct PSRAM DMA observation, not preservation of a full 4MB raw burst.

## Normal 5MHz Streaming Regression

Representative clean retry:

| sample rate | rx_overflow | comp_overflow | usb_overflow | raw_ring_hw | comp_ring_hw | throughput |
|---:|---:|---:|---:|---:|---:|---:|
| 5MHz | 0 | 0 | 0 | 4/8 | 7/32 | 11.17 MB/s |

As in previous reports, one run showed intermittent `rx_overflow=2`; immediate retries were clean. This patch does not change the normal streaming path.

## Conclusions

- `indirect_mount=false` removes the driver copy and `edata->data` points into the app-owned payload when the payload is aligned.
- Direct internal DMA payload works and can observe about 79MB/s at 40MHz x 16ch with `rx-bytes=32768`.
- Direct PSRAM DMA payload works for 1MB payloads and can observe about 75MB/s at 40MHz x 16ch, but 4MB/8MB direct payload start currently fails.
- Direct PSRAM with a small payload is useful for proving DMA semantics and circular capture, but it is not yet sufficient for large bounded raw burst capture.
- This is still not streaming block ownership: the GDMA descriptor ring reuses the same app payload and may overwrite data before a task can claim it.

## Recommended Next Patch

Investigate the large-payload direct PSRAM failure by separating payload allocation from PARLIO/GDMA descriptor setup and adding setup-time status/error counters. If large descriptor rings are the issue, test a driver-level ring of multiple smaller app-owned payload nodes rather than one monolithic 4MB/8MB transaction.
