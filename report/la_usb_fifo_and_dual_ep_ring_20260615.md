# LA USB FIFO diagnostics and dual-EP synced PSRAM ring benchmark

Date: 2026-06-15
Base commit: `f7f4d91 la: benchmark dual ep in throughput`

## Scope

This patch implements the agreed optimization directions 3-5 as diagnostics and a production-like benchmark only:

- Add DWC2/FIFO register status reporting.
- Add a `psram-ring` LA EP IN benchmark source that models a synced PSRAM sample-block ring.
- Keep normal LA streaming, PARLIO, RLE/RAW/AUTO policy, RAW pack kernels, and host LA frame protocol unchanged.

No TinyUSB/DWC2 queued-transfer patch was made in this round.

## Files changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## DWC2/FIFO diagnostics

New command:

```bash
code/hbprobe/tools/hbprobe_bulk.py usb-dwc2-status
```

Observed on the P4 HS port:

| Field | Value |
|---|---:|
| rhport | 1 |
| speed | 2, high speed |
| base | `0x50000000` |
| gsnpsid | `0x4f54400a` |
| grxfsiz | 304 words |
| EP85 TX FIFO | start 446 words, depth 128 words |
| EP86 TX FIFO | start 318 words, depth 128 words |

Interpretation:

- EP85 and EP86 each have one 512-byte HS bulk packet worth of TX FIFO.
- The DWC2 dynamic FIFO space is already tightly allocated by the composite descriptor.
- Increasing EP85/EP86 FIFO depth would require shrinking other IN endpoints or reducing RX FIFO. I did not make that product default because it can affect DAP/bridge/CDC behavior.

TinyUSB/DWC2 queued-transfer note:

- The local DWC2 DCD keeps one `xfer_status[ep][dir]` per endpoint.
- `dcd_edpt_xfer()` writes one buffer pointer/length into that slot and raises one transfer-complete event for the whole transfer.
- Host-side async queue depth keeps PC reads armed, but device-side per-endpoint submit still happens after completion. True queued transfer needs a DCD-level design change, not only application-level resubmit.

## PSRAM ring benchmark

New `la-ep-in-bench` source:

```bash
--source psram-ring
```

Block states:

- `FREE`
- `SYNCING`
- `READY`
- `IN_FLIGHT`

Behavior:

- A PSRAM buffer is split into fixed-size blocks.
- The sync task asynchronously `esp_cache_msync()`s FREE blocks and marks them READY.
- EP85/EP86 submit only READY blocks.
- USB completion marks the block FREE and notifies the sync task.
- Buffers are not freed while active, syncing, or in flight.

This models the intended production rule: USB sends only sample blocks that have already been cache-synced.

## Test results

Build:

```bash
source /Users/franklong/esp/esp-idf/export.sh
cd code/hbprobe
idf.py build
```

Result: passed.

Flash:

- Initial app-port flash attempt did not enter ROM.
- Sent existing `boot-rom` vendor command.
- Flashed successfully via `/dev/cu.usbmodem11301`.

Throughput tests used 65024-byte blocks, 4 MiB PSRAM buffer where applicable, 2 seconds, async depth 8.

| Test | Host rate | Device rate | Errors |
|---|---:|---:|---|
| `internal`, 2 EP | 41.03 MB/s | 40.93 MB/s | none |
| `psram`, pre-synced, 2 EP | 40.69 MB/s | 40.58 MB/s | none |
| `psram-ring`, 2 EP | 40.51 MB/s | 39.38 MB/s device elapsed, 40.51 MB/s host window | none |
| `psram-ring`, 1 EP | 20.43 MB/s | 20.38 MB/s | none |

`psram-ring` 2 EP details:

- completed: 1246 transfers, balanced 623/623 on EP85/EP86
- `claim_fail=0`
- `xfer_fail=0`
- `stale=0`
- `ring_resync=1308`
- `sync_avg/max=8/300 us`

## LA streaming regression

Normal 5 MHz LA streaming:

- First cold run after benchmarks showed the previously observed startup-only `rx_overflow=6`, with `comp_overflow=0`, `usb_overflow=0`.
- Immediate warm retry was clean:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=5/8`
  - `comp_ring_high_watermark=11/32`
  - PC observed: 11.17 MB/s

## Conclusion

The source path and cache-sync staging are not the current 40 MB/s limit:

- Internal 2 EP and PSRAM ring 2 EP are both about 40.5-41.0 MB/s.
- Async cache sync in the block-ring model does not materially reduce throughput.
- The remaining limit is likely DWC2/TinyUSB per-endpoint transfer cadence plus host scheduling, not PSRAM block readiness.

For a realistic product path, dual LA IN endpoints with a synced PSRAM block ring are viable around 40 MB/s on this macOS host. Reaching 50+ MB/s likely needs a more invasive DWC2/TinyUSB transfer-queue or scatter/gather design, and should be tested on Linux before patching the DCD.

## Next recommendation

1. Test the same `internal` and `psram-ring` 2 EP benchmark on Linux.
2. Add a 3/4 EP benchmark only as a host/controller limit probe.
3. If Linux still caps near 41 MB/s, prototype a DCD-level queued-transfer path or larger multi-buffer handoff for EP85/EP86.
4. Defer FIFO reallocation until a benchmark proves EP85/EP86 TX FIFO depth, not submit cadence, is the limiting factor.
