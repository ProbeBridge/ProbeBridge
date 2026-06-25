# LA BitScrambler Static16 Direct Read - 2026-06-25

## Goal

Verify the PARLIO RX -> BitScrambler output directly, without involving the LA
encoder, DMA2D, or PSRAM writer. The test uses the external TX board to output
multiple fixed 16-bit patterns and reads the RX raw BitScrambler DMA buffer over
USB control transfers.

## Firmware/Tool Changes

- Added an input-only debug capture path in `hb_la_input.c`:
  - starts the same product PARLIO RX + runtime BitScrambler path;
  - uses the 5 x 32256-byte internal raw sample block buffer;
  - does not submit raw blocks to the encoder workers.
- `HBPROBE_REQ_LA_DEBUG_CAPTURE_START` now starts this input-only capture from
  the new `hbprobe_la.c`.
- `hbprobe_bulk.py la-debug-reorder` now applies the requested RX clock config
  before starting debug capture, and can decode with a raw byte offset or
  automatically find the best static-pattern byte offset.

## Test Setup

- RX firmware flashed on `/dev/cu.usbmodem11301`.
- TX testbench on `/dev/cu.usbmodem11401`.
- TX command pattern:
  - `static16 <value> 1000000 1 1`
- RX sampling:
  - external RX clock on GPIO16;
  - falling edge (`--rx-sample-edge neg`);
  - 1 MHz sample rate.

## Fixed Pattern Sweep

Patterns tested:

- `0x0000`, `0xffff`, `0xa55a`, `0x5aa5`
- one-hot: `1 << 0` through `1 << 15`

Result:

- Decoding from raw byte offset 0 appears as a one-pair/channel-2 rotation.
  Example: TX `0x0001` decodes as `0x0004`, and TX `0x4000` decodes as
  `0x0001`.
- Scanning offsets 0..7 shows raw byte offset 1 is the unique correct alignment:
  all 20/20 static patterns decode exactly to the TX value.
- Spot checks with the updated CLI:
  - TX `0x8000`: `raw byte offset: 1`, decoded samples all `0x8000`.
  - TX `0xa55a`: `raw byte offset: 1`, decoded samples all `0xa55a`.

## Conclusion

The direct BitScrambler output content is correct when decoded from byte phase
offset 1. The apparent channel-map failure at offset 0 is a raw buffer byte-phase
alignment issue, not a physical/logical channel mapping error.

Next work should focus on making the product direct-block origin handed to the
encoder use the same byte phase. Channel mapping should remain isolated to
runtime BitScrambler program generation and status reporting; the encoder should
only process already-enabled logical pairs.

## Pitfalls

- Static fixed patterns are a better first diagnostic than counter16 because
  they separate channel mapping from sample-time continuity.
- Reading `s_payload` from byte 0 is not necessarily a valid group boundary.
  A byte-phase scan is required before interpreting channel order.
- The TX helper may print boot logs when the serial port opens, but the final
  `ok started pattern=static16 ...` line confirms the active TX pattern.
