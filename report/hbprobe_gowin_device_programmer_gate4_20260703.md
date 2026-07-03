# HBProbe Gowin Device Programmer Gate 4

Date: 2026-07-03

## Scope

Implement and verify the standalone ESP32-P4 Gowin GW1N-LV4 JTAG programmer path:

- PC sends `.fs` over USB.
- ESP32-P4 parses the FS bitstream and drives JTAG through the DAPLink GPIO/JTAG path.
- Flash path performs erase, program, readback verify, autoboot patch, reload/configure.

Target bitstream:

`G:/agent_test_project/gw1nlv4qn88_frontend/impl/pnr/fpga_la_capture_1g4b_parlio_fifo_lq144.fs`

Parsed values:

- FS size: 1,773,030 bytes
- CRC32: `0x2a6f4a0d`
- Bitstream bytes: 221,368
- Flash payload bytes after 256-byte padding: 221,440
- Flash pages: 865
- Verify words: 55,360
- IDCODE: `0x1100381b`
- USERCODE: `0x980e`

## Result

Gate 4 flash program/readback/configure is passing on the board.

Final product CLI run:

```text
python code\hbprobe\tools\hb_gowin_program.py --timeout-ms 10000 upload G:\agent_test_project\gw1nlv4qn88_frontend\impl\pnr\fpga_la_capture_1g4b_parlio_fifo_lq144.fs --target flash --no-progress
python code\hbprobe\tools\hb_gowin_program.py --timeout-ms 10000 program-flash --poll-ms 2000 --program-timeout-ms 180000
```

Final status:

- `state_name`: `programmed`
- `errors`: `[]`
- `status_final`: `127008` (`0x1f020`)
- `usercode_expected`: `38926` (`0x980e`)
- `usercode_read`: `38926` (`0x980e`)
- `verify_current_word`: `55359`
- `verify_mismatch_index`: `0xffffffff`
- `program_elapsed_us`: about 59.5 s

## Root Cause Found

The earlier `verify_actual=0xffffffff` at word 0 was not a PC/USB/readback parser problem. LA decode showed hardware TDO returning all ones during `READ_FLASH`.

The main missing device-side flow was SRAM erase before embedded flash erase. Official Gowin capture and UG290 both show the flash erase flow must first clear SRAM/config state when the FPGA is configured. The fixed device waveform now contains:

```text
0x15 -> 0x05 -> 0x02 -> wait -> 0x09 -> 0x02 -> 0x3a -> 0x02
0x15 -> 0x05 -> 0x02 -> wait -> 0x09 -> 0x02 -> 0x3a -> 0x02
read status/id
0x15 -> 0x75 -> DR32(0)
```

After adding that sequence, full flash readback passed.

A second issue then appeared: final FPGA status lacked `DONE` because the flash had been programmed with the Readable-pattern (`0xf7f73f4f`) in the first Y-page, which intentionally enables readback rather than autoboot. The final fix is a two-phase flash flow:

1. Program full image with Readable-pattern in the first Y-page.
2. Read back and verify the full flash payload.
3. Reprogram only the first Y-page to Autoboot-pattern (`0x4757314e`).
4. Reload and validate `DONE` plus USERCODE.

## Other Fixes

`hbprobe_gowin_jtag_run_idle_us()` now over-generates Run-Test/Idle clocks. The idle-only TCK loop is faster than Shift-DR at the same nominal JTAG clock, so using nominal frequency directly could produce less wall time than the Gowin Y-page timing requirement.

This is a timing conversion correction, not a protocol workaround.

## Evidence

Current fixed waveform:

- `capture/hbprobe_gowin_flash_start_fixed_20260703.sr`
- `capture/hbprobe_gowin_flash_start_fixed_20260703.jtag.txt`

The decode confirms the two SRAM erase passes and EFlash erase entry. The final product CLI was run twice after the fix; both ended in `state_name=programmed`.

## Remaining Work

- Reduce the conservative 12 s program-settle wait after comparing the current final sequence against Gowin Programmer captures. Official `program` capture suggests about 0.6 s before reload, but this should be changed in a separate confirmed step.
- Add a stable CLI regression script for this final product path only, separate from debug benches.
- Keep `.fs` upload/program-flash as the product validation path; do not mix fake streams or debug-only parameters into the product verifier.
