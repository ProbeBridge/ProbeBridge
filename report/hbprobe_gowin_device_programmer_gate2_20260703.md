# HBProbe Gowin Device Programmer Gate 2 Report

Date: 2026-07-03

## Scope

Gate 2 adds the product USB image-transfer path for Gowin `.fs/.bin` files.
It only validates transport, device-side buffering, byte count, and CRC32. It
does not parse the Gowin bitstream, does not generate JTAG clocks, and does not
perform SRAM or embedded-flash programming.

## Product USB Protocol

The new DAP bulk product command prefix is `0x90`.

Existing debug/bench command `0x8F` remains reserved for SWD raw memory block
access and was not reused.

Commands:

- `BEGIN`: allocate PSRAM buffer and set expected size/CRC.
- `DATA`: append one ordered chunk at the exact expected offset.
- `END`: verify received byte count and CRC32.
- `STATUS`: read current state.
- `CLEAR`: release current image buffer and return to idle.

Response:

- Every command returns `[0x90, op] + hbprobe_gowin_prog_status_t`.
- Status includes state, status bits, target, expected/received size,
  expected/running CRC32, sequence number, elapsed time, buffer capacity, and
  current PSRAM/internal heap free/largest-block counters.

## Device Code

Added:

- `code/hbprobe/main/hbprobe_gowin_prog.h`
- `code/hbprobe/main/hbprobe_gowin_prog.c`

Integrated:

- `code/hbprobe/main/main.c` dispatches DAP bulk packets whose first byte is
  `0x90` into `hbprobe_gowin_prog_bulk_execute()`.
- `code/hbprobe/main/CMakeLists.txt` builds the new module.

Storage and validation:

- Images are stored in PSRAM using `heap_caps_malloc(..., MALLOC_CAP_SPIRAM |
  MALLOC_CAP_8BIT)`.
- Maximum accepted image size is 4 MiB.
- Device CRC uses `esp_rom_crc32_le()` incrementally from zero, matching Python
  `binascii.crc32()`.
- The module exposes `hbprobe_gowin_prog_image_data()` for later SRAM/flash
  programming gates, but Gate 2 does not consume it.

## PC Product CLI

Added:

- `code/hbprobe/tools/hb_gowin_program.py`

This is a separate product CLI. It does not add commands to
`hbprobe_bulk.py`, and does not mix with debug or benchmark tools.

Supported commands:

```powershell
python code/hbprobe/tools/hb_gowin_program.py status
python code/hbprobe/tools/hb_gowin_program.py clear
python code/hbprobe/tools/hb_gowin_program.py upload --target sram path\to\image.fs
python code/hbprobe/tools/hb_gowin_program.py upload --target flash path\to\image.fs
```

The CLI sends `BEGIN`, ordered `DATA` packets, then `END`, and checks that the
device reports `ready`, the full byte count, and matching CRC32.

## Verification

- Python syntax check passed:

```powershell
python -m py_compile code\hbprobe\tools\hb_gowin_program.py
```

- Whitespace check passed for touched files:

```powershell
git diff --check -- code\hbprobe\main\hbprobe_gowin_prog.c code\hbprobe\main\hbprobe_gowin_prog.h code\hbprobe\main\main.c code\hbprobe\main\CMakeLists.txt code\hbprobe\tools\hb_gowin_program.py
```

- Firmware build passed:

```powershell
& G:\esp32-s3\esp-idf\export.ps1 > $null; idf.py build
```

- Build target: ESP32-P4, ESP-IDF 6.0.1.
- Generated image: `code/hbprobe/build/hbprobe.bin`.

Existing unrelated `main.c` unused bench-symbol warnings remain. No new build
warning came from `hbprobe_gowin_prog.c`.

## Not Done

- No firmware flashing in this gate.
- No on-board USB upload test yet.
- No JTAG command sequence.
- No SRAM configuration.
- No embedded flash erase/program/verify.
- No Gowin `.fs` parser changes.

## Next Gate Proposal

Gate 2.5 should flash this firmware and run `hb_gowin_program.py upload` with
the current GW1N-LV4 `.fs` file, then confirm:

- device status reaches `ready`;
- received size matches the file size;
- device CRC32 matches host CRC32;
- clear/status work after upload.

Only after that should Gate 3 add SRAM programming from the already received
buffer.
