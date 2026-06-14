# PSRAM DMA Burst Sweep - 2026-06-14

## Context

Base commit: `932206a bench: use 32 byte dma burst for psram benchmark`

Question: 80MB/s-level PSRAM write bandwidth is not enough margin if high-speed LA, high-speed SWD, and USB-to-SPI/I2C/I3C bridge features run concurrently. This patch makes the PSRAM benchmark capable of sweeping GDMA burst size and verifying copied data.

## Files Changed

- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/psram_dma_burst_sweep_20260614.md`

## Implementation

`psram-bench` now supports:

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-bench \
  --buffer-bytes 8388608 \
  --iterations 5 \
  --dma-burst 16|32|64 \
  --verify
```

Firmware changes:

- Adds `dma_burst_size` to the benchmark request path.
- Keeps default burst size at 32.
- Adds post-timing verification for DMA copies.
- Reports:
  - `dma_burst_size`
  - `verify_error`
  - `verify_checks`

The verification pass is intentionally outside the timed copy loop so it does not pollute the bandwidth result.

## Build / Flash

- `idf.py build`: pass
- `idf.py -p /dev/cu.usbmodem11301 flash`: pass

## 8MiB x5 Verified Sweep

Total bytes per measured test: 41,943,040 bytes.

All three runs completed with:

- `dma_error=0`
- `verify_error=0`
- `verify_checks=4`

| DMA burst | DMA PSRAM -> internal | DMA internal -> PSRAM | DMA PSRAM -> PSRAM | DMA internal -> internal |
|---:|---:|---:|---:|---:|
| 16 | 83.686 MB/s | 116.507 MB/s | 69.873 MB/s | 117.470 MB/s |
| 32 | 95.205 MB/s | 116.438 MB/s | 99.948 MB/s | 117.491 MB/s |
| 64 | 115.841 MB/s | 116.486 MB/s | 131.489 MB/s | 117.541 MB/s |

CPU reference from the same burst-64 run:

| Test | Rate |
|---|---:|
| CPU write32 PSRAM | 80.735 MB/s |
| CPU read32 PSRAM checksum | 81.175 MB/s |
| CPU memset PSRAM | 86.275 MB/s |
| CPU memcpy PSRAM -> internal | 114.364 MB/s |
| CPU memcpy internal -> PSRAM | 87.976 MB/s |
| CPU memcpy PSRAM -> PSRAM | 54.567 MB/s |
| CPU memcpy internal -> internal | 536.116 MB/s |

## 16MiB x3 Burst-64 Verification

Total bytes per one-way test: 50,331,648 bytes.

Result:

- `dma_burst_size=64`
- `dma_error=0`
- `verify_error=0`
- `verify_checks=3`
- `alloc_error=2`

`alloc_error=2` means the second 16MiB PSRAM buffer could not be allocated, so PSRAM-to-PSRAM tests were unavailable for this run. One-way tests still ran:

| Test | Rate |
|---|---:|
| DMA PSRAM -> internal | 115.746 MB/s |
| DMA internal -> PSRAM | 116.577 MB/s |
| DMA internal -> internal | 117.481 MB/s |

## Regression

Normal 5MHz LA streaming was run twice:

- First run showed intermittent `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`.
- Clean retry passed:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=5`
  - `comp_ring_high_watermark=9`

This patch only changes the PSRAM benchmark control path and does not change LA capture code.

## Findings

Increasing GDMA burst size matters:

- PSRAM -> internal improves from about 83.7MB/s to 115.8MB/s from burst 16 to 64.
- PSRAM -> PSRAM improves from about 69.9MB/s to 131.5MB/s from burst 16 to 64.
- Internal -> PSRAM stays around 116.5MB/s for all tested burst sizes.
- Internal -> internal also stays around 117.5MB/s in this blocking GDMA benchmark, showing the benchmark is limited by the blocking async memcpy path and not only PSRAM.

This still does not approach the 800MB/s PSRAM data-pin line rate. The practical software/DMA copy path is bounded by AXI/MSPI bridge behavior, FIFO granularity, cache sync, descriptor setup, and blocking async memcpy overhead.

## Product Implication

The previous assumption that 80MB/s raw capture is "enough" is too weak if other high-bandwidth functions run concurrently. We should treat 80MB/s as a large consumer of the available PSRAM/AXI/MSPI budget, not as a small load.

For product scheduling:

- High-rate LA raw capture should reserve the direct PSRAM DMA path.
- Concurrent SWD/SWO/bridge traffic must be budgeted explicitly.
- CPU copies involving PSRAM should be avoided during high-rate capture.
- DMA burst 64 appears valid on this board for this benchmark, but should remain a measured/tunable setting until stressed together with active LA, USB, and bridge workloads.

## Next Recommendation

Add a concurrent bandwidth stress mode:

- Run direct PARLIO -> PSRAM at 40MHz x16ch.
- Simultaneously run USB IN/OUT traffic or bridge-like DMA/CPU memory pressure.
- Optionally run SWD/SWO traffic on the other core.
- Record PSRAM callback-window rate, rx_overflow, USB throughput, and bridge latency.

This is the benchmark that will answer whether the product can sustain high-rate LA while SWD and bridge features are active.
