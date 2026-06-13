# HBProbe LA PARLIO RLE Stream Implementation Report - 2026-06-13

## Summary

Implemented the first firmware-side LA stream path for HBProbe on ESP32-P4:

- Restored the full USB descriptor layout: CDC + CMSIS-DAP v2 + bridge + LA.
- Added LA WinUSB MS OS 2.0 function subset alongside DAP and bridge.
- Added a new `hbprobe_la` module for 10 MHz PARLIO RX stream capture.
- Added software sample-major to channel-major bit reordering and per-channel compression.
- Added PSRAM compressed block ring with explicit cache-sync state before USB TX.
- Added LA vendor control commands and PC-side helper commands in `hbprobe_bulk.py`.

The build passes with ESP-IDF 6.2 for `esp32p4`.

## USB Descriptor Layout

The restored descriptor exposes:

| Interface | Function | Endpoints |
|---|---|---|
| 0/1 | CDC ACM | `0x83` interrupt IN, `0x04` OUT, `0x84` IN |
| 2 | CMSIS-DAP v2 | `0x01` OUT, `0x81` IN |
| 3 | bridge | `0x02` OUT, `0x82` IN, `0x07` OUT, `0x87` IN |
| 4 | LA | `0x03` OUT, `0x85` IN, `0x86` IN |

The current LA stream uses `0x85` only. `0x86` remains reserved for later dual-IN scheduling.

## Control Commands

Added CMSIS-style vendor control requests:

| Request | Value | Purpose |
|---|---:|---|
| `HBPROBE_REQ_LA_START` | `0x30` | Start PARLIO LA stream. `wValue:wIndex` carries sample rate Hz. Zero means 10 MHz. |
| `HBPROBE_REQ_LA_STOP` | `0x31` | Stop LA stream and release PARLIO resources. |
| `HBPROBE_REQ_LA_STATUS` | `0x32` | Return `hbprobe_la_status_t`. |
| `HBPROBE_REQ_LA_RESET` | `0x33` | Reset LA counters. |

PC helper commands:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-status
python3 code/hbprobe/tools/hbprobe_bulk.py la-start --sample-rate-hz 10000000
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture -t 5 --sample-rate-hz 10000000
python3 code/hbprobe/tools/hbprobe_bulk.py la-stop
```

## Capture Pipeline

Implemented data path:

```text
PARLIO RX partial callback
  -> internal raw ring buffer
  -> software bit reorder / channel-major view
  -> per-channel RLE with raw fallback
  -> PSRAM compressed block
  -> cache sync task
  -> LA USB IN task
  -> endpoint 0x85
```

Buffer states implemented:

```text
FREE
FILLING
READY_UNSYNCED
SYNCING
READY_SYNCED
USB_IN_FLIGHT
```

Only `READY_SYNCED` compressed blocks are submitted to USB. Cache sync and USB transfer are handled by separate tasks.

## Compression Format

Each frame starts with a fixed 48-byte little-endian header:

```text
magic = 0x314C4248
version
header_len
sequence
sample_rate_hz
channel_mask
sample_count
payload_len
flags
raw_len
rx_overflow
raw_total
```

Each enabled channel then has a 12-byte header:

```text
channel_id
encoding: 0 = RAW, 1 = RLE
initial_level
encoded_len
run_count
```

RLE stores run lengths as unsigned varints. If RLE is larger than bit-packed raw channel data, the channel is emitted as RAW and the frame flag bit 0 is set.

## PARLIO Configuration

First version defaults:

- Sample rate: 10 MHz
- Width: 16 channels
- Data GPIOs: `24..31, 35, 36, 39..44`
- Raw block: 4096 bytes
- Raw ring: 8 blocks in internal RAM
- Compressed block: 65536 bytes
- Compressed ring: 8 blocks in PSRAM

The ISR callback copies the PARLIO partial chunk into the raw ring. This is intentional because ESP-IDF's partial receive callback exposes an internal DMA buffer whose pointer should not be delayed into a worker task.

## Important Limitation

The current "bitscrambler" stage is software reordering. ESP-IDF's public `driver/parlio_bitscrambler.h` API decorates PARLIO TX units only, not RX units. A true RX hardware bitscrambler path would require lower-level HAL/LL work or a future IDF API.

At 10 MHz this software path is a reasonable first integration test. Higher sample rates may require:

- reducing enabled channels,
- using FPGA pre-compression,
- adding lower-level RX-side hardware reordering,
- or using dual LA IN endpoints.

## Verification

Commands run:

```bash
source /Users/franklong/esp/esp-idf/export.sh >/dev/null 2>&1 && idf.py build
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result:

- Firmware build completed successfully.
- `build/hbprobe.bin` generated.
- Python helper script syntax check passed.

Build note: the first sandboxed build failed because ESP-IDF component manager's `psutil` process scan was blocked by the macOS sandbox. Re-running the same build with elevated local permission succeeded.

## Next Test Steps

1. Flash the new firmware.
2. Confirm enumeration exposes interface 4 and endpoint `0x85`.
3. Run:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture -t 5 --sample-rate-hz 10000000
```

4. Check frame sequence continuity and `rx_overflow/comp_overflow/usb_overflow`.
5. Probe `0x85` USB throughput and PARLIO input with DSLogicU2Pro16 if frame loss occurs.
