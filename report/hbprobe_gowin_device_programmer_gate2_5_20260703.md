# HBProbe Gowin Device Programmer Gate 2.5 Report

Date: 2026-07-03

## Scope

Gate 2.5 validates the product USB image-transfer path added in Gate 2 on the
actual ESP32-P4 board. This gate still does not start JTAG programming and does
not configure SRAM or embedded flash.

## Flash

Initial `idf.py -p COM23 flash` failed before any flash write because the P4
was not in ROM download mode and no application USB interface was visible at
that time.

After P4 power-on, the existing HBProbe application enumerated as `0d28:0205`.
The board was moved into ROM download mode through:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py boot-rom
```

The ROM enumerated as `VID_303A:PID_0012`, serial port `COM27`.

Firmware flash then succeeded with:

```powershell
& G:\esp32-s3\esp-idf\export.ps1 > $null; idf.py -p COM27 flash
```

Flash details:

- Chip: ESP32-P4 revision v1.0.
- MAC: `60:55:f9:fb:02:65`.
- App image: `code/hbprobe/build/hbprobe.bin`.
- App size: `0x728e0` bytes.
- Bootloader, partition table, and app all verified by esptool hash check.

After reset, HBProbe re-enumerated as `0d28:0205`; the CDC interface appeared
as `COM26`.

## Product USB Upload Test

Uploaded file:

```text
G:\agent_test_project\gw1nlv4qn88_frontend\impl\pnr\fpga_la_capture_1g4b_parlio_fifo_lq144.fs
```

Command:

```powershell
python code\hbprobe\tools\hb_gowin_program.py upload --target sram --no-progress G:\agent_test_project\gw1nlv4qn88_frontend\impl\pnr\fpga_la_capture_1g4b_parlio_fifo_lq144.fs
```

Result:

- Device state: `ready`.
- Status: `0`.
- Errors: none.
- Target: `sram`.
- Expected size: `1,773,030` bytes.
- Received size: `1,773,030` bytes.
- Host CRC32: `711936525` (`0x2a6e5d0d`).
- Device running CRC32: `711936525` (`0x2a6e5d0d`).
- DATA sequence count: `435`.
- Device elapsed time: `191,378 us`.
- Host-measured throughput: `9,269,048 B/s`.
- PSRAM free after upload: `31,660,484` bytes.
- PSRAM largest block after upload: `31,457,280` bytes.

## Status And Clear

`status` immediately after upload reported:

- State: `ready`.
- Received size: `1,773,030`.
- Running CRC32: `711936525`.
- Errors: none.

`clear` then released the buffer and returned:

- State: `idle`.
- Received size: `0`.
- Running CRC32: `0`.
- Buffer capacity: `0`.
- PSRAM free: `33,462,728` bytes.
- PSRAM largest block: `33,030,144` bytes.

A second `status` after `clear` confirmed the same idle state.

## Conclusion

Gate 2.5 passed. The product USB `.fs` transfer path can receive the selected
GW1N-LV4 `.fs` file into PSRAM and validate exact byte count plus CRC32 on the
device.

## Next Gate Proposal

Gate 3 should implement SRAM configuration from the already received PSRAM
buffer. It should reuse the Gate 1 JTAG primitives and keep embedded flash
programming out of scope until SRAM programming passes on board.
