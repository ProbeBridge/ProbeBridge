# HBProbe Gowin Device Programmer Gate 3 - SRAM Configuration

Date: 2026-07-03 11:22 +08:00

## Scope

Gate 3 implements SRAM configuration from the image already staged in P4 PSRAM.
The PC still uses the product USB bulk protocol. The device now starts a
separate FreeRTOS task to drive DAPLink-compatible JTAG primitives, so long JTAG
transfers do not run inside the USB endpoint callback.

Embedded Gowin configuration flash erase/program/verify is not included in this
gate.

## Implementation

- Device protocol adds `PROGRAM_SRAM` op `0x06`.
- Device states now include `programming` and `programmed`.
- Status response now reports JTAG/programming diagnostics:
  - JTAG clock
  - parsed bitstream byte/bit count
  - parsed `.fs` IDCODE
  - JTAG IDCODE
  - initial, post-preamble, post-erase, and final Gowin status registers
  - expected/read usercode
  - parse/JTAG/program elapsed time
- `.fs` parsing mirrors OpenOCD's Gowin driver behavior:
  - skip comment header lines
  - parse header bit lines into bytes until `0x3B WRITE_DATA`
  - continue byte-by-byte over the remaining ASCII bit stream
  - locate usercode in the trailer when possible
- `.bin` input is accepted as raw bytes.
- Before `TRANSFER_CONFIGURATION_DATA`, each parsed byte is bit-reversed to
  match OpenOCD's `flip_u32(byte, 8)` behavior.
- JTAG sequence follows the OpenOCD SRAM/JTAG1149 path verified earlier:
  - `CONFIG_DISABLE`
  - `JTAG1149_PREAMBLE`
  - read IDCODE/status through 56-bit DR
  - two SRAM erase passes
  - `CONFIG_ENABLE`
  - `ADDRESS_INITIALIZATION`
  - `TRANSFER_CONFIGURATION_DATA`
  - long DR shift of the bitstream
  - `CONFIG_DISABLE`
  - `NO_OP`
  - read usercode and final status
- Product programmer uses 2 MHz TCK for this gate.
- Long DR shifting releases the local critical section every 1024 bits while
  remaining in Shift-DR, avoiding a long interrupt-off window on the JTAG task
  core.

## PC Tool

`code/hbprobe/tools/hb_gowin_program.py` now supports:

- `status`
- `clear`
- `upload <image> --target sram|flash`
- `program-sram`

This remains the product tool. Debug/bench flows are not mixed into this CLI.

## Build And Flash

Command:

```powershell
. G:\esp32-s3\esp-idf\export.ps1
idf.py build
idf.py -p COM27 flash
```

Result:

- Build passed.
- Flash passed through ESP32-P4 ROM loader on `COM27`.
- New firmware enumerated as `VID_0D28 PID_0205`, CDC `COM26`.

Build still reports existing unused PSRAM bench variables in `main.c`. They were
not removed in this gate; removal needs separate confirmation.

## SRAM Test: .fs Input

Image:

`G:\agent_test_project\gw1nlv4qn88_frontend\impl\pnr\fpga_la_capture_1g4b_parlio_fifo_lq144.fs`

Upload:

- File size: 1,773,030 bytes
- CRC32: `0x2a6f4a0d`
- Device received size: 1,773,030 bytes
- Device running CRC32: `0x2a6f4a0d`
- Host upload rate: 8,745,343 B/s

Program result:

- Parsed bitstream: 221,368 bytes / 1,770,944 bits
- `.fs` IDCODE: `0x1100381b`
- JTAG IDCODE: `0x1100381b`
- Initial status: `0x0001f020`
- After preamble status: `0x0001f020`
- After erase status: `0x00019020`
- Final status: `0x0001f020`
- Expected usercode: `0x0000980e`
- Read usercode: `0x0000980e`
- Parse time: 129,418 us
- JTAG time: 1,468,048 us
- Total program time: 1,597,567 us
- Final state: `programmed`

## SRAM Test: .bin Input

Image:

`G:\agent_test_project\gw1nlv4qn88_frontend\impl\pnr\fpga_la_capture_1g4b_parlio_fifo_lq144.bin`

Upload:

- File size: 221,368 bytes
- CRC32: `0xd7240bcd`
- Device received size: 221,368 bytes
- Device running CRC32: `0xd7240bcd`
- Host upload rate: 8,709,686 B/s

Program result:

- Parsed bitstream: 221,368 bytes / 1,770,944 bits
- JTAG IDCODE: `0x1100381b`
- Initial status: `0x0001f020`
- After preamble status: `0x0001f020`
- After erase status: `0x00019020`
- Final status: `0x0001f020`
- Read usercode: `0x0000980e`
- Parse/copy+reverse time: 17,584 us
- JTAG time: 1,467,452 us
- Final state: `programmed`

`.bin` does not carry the parsed `.fs` header/trailer checks in this gate, so it
does not validate expected IDCODE/usercode from file metadata. It still verifies
JTAG IDCODE readability, final Gowin status, and readback usercode.

## Gate 3 Result

Gate 3 passed on hardware for both `.fs` and `.bin` SRAM configuration through
the P4 product USB path.

## Next Gate Candidate

Gate 4 should implement embedded Gowin configuration flash support:

1. Align the flash command sequence with the official captures and OpenOCD
   behavior.
2. Add product command(s) for flash erase/program/verify/configure.
3. Keep flash implementation in the same product programmer module, not in a
   debug bench script.
4. Validate with `.fs` and `.bin` inputs, then compare final status/usercode and
   persistence after FPGA power cycle.

Enter Gate 4 only after human confirmation.
