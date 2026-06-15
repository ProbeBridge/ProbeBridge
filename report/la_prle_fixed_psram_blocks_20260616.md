# LA PRLE fixed PSRAM blocks

Date: 2026-06-16
Base commit: bce8e03 (`la: add hardware pattern sigrok capture helpers`)

## Goal

Move the PARLIO RLE-to-PSRAM path toward the product data path:

- producer writes compressed frames into fixed-size PSRAM blocks
- each block starts with a producer-owned sequence/header
- block state is tracked as FREE/FILLING/READY
- stop preserves the captured PSRAM blocks for host readback
- normal LA streaming, USB aggregation, RAW/RLE/AUTO policy, and BitScrambler code are unchanged

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Block format

Each PRLE PSRAM block is currently 65024 bytes:

- 64 byte header
- 64960 byte payload area

Header fields:

- magic `0x424c5250` (`PRLB`)
- version
- header size
- flags: FINAL / STOP / WRAP
- PRLE mode
- sequence
- block index
- block bytes
- payload bytes
- frame count
- sample rate
- channel mask
- bytes observed
- raw bytes encoded

The host now reads back block 0 via `HBPROBE_REQ_LA_PRLE_BENCH_READ` and verifies the header magic.

## Implementation notes

- Removed the previous synthetic LA EP benchmark in-band header experiment from the hot path.
- Added fixed PRLE PSRAM block state and counters.
- PRLE encode task appends complete compressed frames to the current block and finalizes the block when full or on stop.
- Header write is producer-owned and happens after payload bytes are committed.
- `la-reset` releases preserved PRLE PSRAM storage.
- Stop keeps PRLE PSRAM storage alive so the PC can read block headers/payload later.

## Test results

Build:

- `idf.py build`: pass
- flashed through `/dev/cu.usbmodem11101`: pass

20MHz PRLE product-path smoke test:

Command:

```text
hbprobe_bulk.py la-parlio-rle-psram-bench --mode direct-internal-pair --sample-rate-hz 20000000 --active-channels 16 --seconds 0.02 --payload-bytes 196608 --psram-buffer-bytes 1048576 --quiet
```

Result:

- raw_overflow: 0
- encode_overflow: 0
- psram_overflow: 0
- direct overwrite risk: 0
- finalized blocks: 1
- header writes/errors: 1/0
- block header readback: pass
- header sequence: 0
- header payload bytes: 5376
- header frame count: 24

40MHz exploratory result:

- Fixed block/header path still works and header readback is valid.
- Current direct-internal-pair encoder path still overflows at 40MHz:
  - 1MB target: raw_overflow 121, overwrite_risk 121
  - 4MB target: raw_overflow 969, overwrite_risk 969
- The limiting path is still encoder + PSRAM copy/write cadence, not the fixed block/header format.

Normal 5MHz LA streaming regression:

- First retry after PRLE test showed the known intermittent small overflow (`rx_overflow=3`).
- Clean retry passed:
  - rx_overflow: 0
  - comp_overflow: 0
  - usb_overflow: 0
  - raw ring high watermark: 3/8
  - comp ring high watermark: 6/32
  - observed USB throughput: about 11.17 MB/s

## Product implication

The PSRAM storage format is now closer to the product pipeline: fixed blocks, explicit sequence/header, and READY accounting. This is the correct foundation for adding the USB consumer that sends READY blocks through one or two LA IN endpoints.

40MHz x 16ch realtime PRLE is not solved by this patch. The next performance work should compare:

- two-channel pair u64 RLE path
- direct 16ch/4s per-channel u64 RLE path
- DMA2D vs CPU PSRAM write for small compressed frames
- larger internal direct payload / lower stop-task latency
- eventual USB consumer using READY fixed blocks, without changing producer ownership
