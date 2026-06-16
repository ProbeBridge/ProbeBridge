# LA PRLE PSRAM to USB Stream

Date: 2026-06-16
Base commit: 05f8575 `swd: keep dedicated transfer hot path in iram`

## Scope

Implemented the first product-path step for PRLE LA output:

- PRLE encoder writes fixed 65024-byte blocks into PSRAM.
- Each block contains a 64-byte PRLE block header with sequence, block size, payload size, frame count, sample rate, channel mask, and raw/observed byte counters.
- Finalized PSRAM blocks are cache-synced, marked READY, submitted directly to LA EP IN, then returned to FREE on USB completion.
- Host tool can drain finalized PRLE blocks from EP85/EP86 and validate block header magic and sequence order.

Normal LA streaming, RAW/RLE/AUTO policy, RAW pack kernels, BitScrambler, and host LA frame protocol were not changed.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Firmware Changes

Added vendor commands:

- `HBPROBE_REQ_LA_PRLE_STREAM_START` `0x66`
- `HBPROBE_REQ_LA_PRLE_STREAM_STOP` `0x67`

Added PRLE USB stream ownership state:

- `READY -> IN_FLIGHT -> FREE`
- per-EP inflight block tracking for EP85/EP86
- submit/complete/claim/xfer/stale counters
- bytes submitted/completed counters
- cache sync counters

PRLE PSRAM stage pool was increased from 2 to 4 x 32KB internal DMA stages. Two stages were only enough to flush one 65024-byte block; dual-EP streaming exposed a transient `ESP_ERR_NO_MEM`/`psram_overflow` when the next block needed staging before the writer had returned both stages.

## Host Changes

`hbprobe_bulk.py la-parlio-rle-psram-bench` now supports:

- `--stream-usb`
- `--stream-ep-count 1|2`
- `--stream-chunk-size`
- `--stream-timeout-ms`
- `--stream-drain-seconds`

On macOS the LA interface must be claimed before direct bulk reads. The tool now claims LA interface for PRLE stream mode and reopens/reclaims it before the final drain phase.

## Test Results

Build:

- `idf.py build`: pass
- `idf.py flash`: pass

PRLE single-EP smoke test:

- command: `la-parlio-rle-psram-bench --mode direct-internal-pair --sample-rate-hz 5000000 --target-bytes 1048576 --psram-buffer-bytes 2097152 --payload-bytes 196608 --stream-usb --stream-ep-count 1`
- PRLE overflow: raw=0, encode=0, psram=0
- USB stream: submit/complete=1/1, claim/xfer/stale=0/0/0
- Host: 1 block, 65024 bytes, bad_headers=0, sequence_errors=0

PRLE dual-EP multi-block test:

- command: `la-parlio-rle-psram-bench --mode direct-internal-pair --sample-rate-hz 5000000 --target-bytes 12582912 --psram-buffer-bytes 2097152 --payload-bytes 196608 --stream-usb --stream-ep-count 2`
- PRLE overflow: raw=0, encode=0, psram=0
- PSRAM blocks: finalized=2, block_overflow=0
- USB stream: submit/complete=2/2, claim/xfer/stale=0/0/0
- Host: 2 blocks, 130048 bytes, by_ep=`0x85:65024,0x86:65024`
- Header validation: bad_headers=0, sequence_errors=0, last_sequence=1

Normal 5MHz LA streaming regression:

- first run: intermittent `rx_overflow=3`, `comp_overflow=0`, `usb_overflow=0`
- clean retry: `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`
- clean retry raw ring high watermark: 3/8
- clean retry comp ring high watermark: 15/32

## Notes

TinyUSB in this tree does not expose a public `usbd_edpt_abort()` for device IN endpoints. If a host process exits while an IN transfer is pending, the transfer may remain active until the host reads it or the device is reset. The host tool now claims/reopens the interface before drain, which fixed the observed macOS `ENOENT` read issue.

## Next Step

Implement the PC-side PRLE receive/decode path with block sequence reordering checks and conversion toward sigrok/DSView-friendly output.
