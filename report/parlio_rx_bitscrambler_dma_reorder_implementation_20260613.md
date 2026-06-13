# PARLIO RX BitScrambler DMA Reorder Implementation

Date: 2026-06-13

## Goal

Implement the LA stream path with ESP32-P4 hardware BitScrambler on the PARLIO RX DMA path, so CPU no longer performs the hot-path sample-major to channel-oriented bit transpose before per-channel RLE compression.

## Source Findings

- ESP32-P4 PARLIO RX transfers parallel input through GDMA into memory.
- ESP32-P4 has a dedicated RX BitScrambler that can be attached to a DMA-capable peripheral stream.
- IDF exposes the generic RX/TX BitScrambler driver through `driver/bitscrambler.h`.
- IDF defines `SOC_BITSCRAMBLER_ATTACH_PARL_IO` for PARLIO attachment.
- IDF PARLIO helper currently decorates TX BitScrambler only, so the LA RX path uses the generic BitScrambler API directly.

## Implemented Data Format

The BitScrambler program converts 16-bit PARLIO sample-major input into 4-sample channel-block-major groups.

Input block:

```text
sample0[15:0], sample1[15:0], sample2[15:0], sample3[15:0]
```

Output block:

```text
byte0: ch0 sample0..3 in bits0..3, ch1 sample0..3 in bits4..7
byte1: ch2 sample0..3 in bits0..3, ch3 sample0..3 in bits4..7
...
byte7: ch14 sample0..3 in bits0..3, ch15 sample0..3 in bits4..7
```

This keeps the byte count unchanged: 4 samples x 16 bits = 64 input bits, and 8 output bytes = 64 output bits.

The implementation intentionally uses a 4-sample block rather than attempting full-frame channel-major output in hardware. The BitScrambler is a streaming transform with a small instruction budget and a narrow current bit window; 4-sample channel-block-major gives deterministic DMA-time reorder and is enough for the current per-channel RLE encoder to consume without CPU sample-word extraction.

## Code Changes

- Added `code/hbprobe/main/la_rx_chmajor_4s_16ch.bsasm`.
- Added `esp_driver_bitscrambler` dependency to `code/hbprobe/main/CMakeLists.txt`.
- Added `target_bitscrambler_add_src("la_rx_chmajor_4s_16ch.bsasm")`.
- Added `BITSCRAMBLER_PROGRAM(...)` reference in `hbprobe_la.c`.
- Added RX BitScrambler lifecycle around LA start/stop:
  - `bitscrambler_new()`
  - `bitscrambler_enable()`
  - `bitscrambler_load_program()`
  - `bitscrambler_reset()`
  - `bitscrambler_start()`
  - stop path resets, disables, and frees the handle.
- Updated RLE and RAW channel encoders to read bits from the hardware-reordered 4-sample channel-block-major format.
- Changed PARLIO partial RX block length alignment from 2 bytes to 8 bytes, matching the new hardware reorder block size.

## LA Pipeline After This Change

```text
PARLIO 16-bit RX
  -> RX BitScrambler attached to PARLIO DMA stream
  -> 4-sample channel-block-major internal raw blocks
  -> per-channel RLE or RAW fallback
  -> PSRAM compressed ring
  -> async cache sync
  -> LA USB IN endpoint
```

## Validation

Commands run:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
source /Users/franklong/esp/esp-idf/export.sh >/dev/null 2>&1 && idf.py build
```

Results:

- `hbprobe_bulk.py` Python syntax check passed.
- `idf.py build` passed.
- CMake generated `la_rx_chmajor_4s_16ch.bsbin`.
- bsasm output: `Written 3 instructions and 0 32-bit words of LUT.`
- Firmware image generated: `code/hbprobe/build/hbprobe.bin`.
- App size: `0xb6940` bytes, smallest app partition `0x100000`, free `0x496c0` bytes.

## Risks And Next Tests

- Hardware validation is still required on ESP32-P4 to confirm that the RX BitScrambler/PARLIO attach order is accepted at runtime.
- Need capture verification with a known 16-channel test pattern to confirm channel and sample bit ordering.
- Need USB LA receiver-side decoder awareness of the new frame semantics if it assumes raw payload is sample-major. The compressed frame output remains per-channel, so normal compressed consumers should not need the pre-compression raw layout.
- Current implementation is still configured for the initial 10 MHz PARLIO test target.

