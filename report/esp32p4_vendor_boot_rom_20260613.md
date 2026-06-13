# ESP32-P4 Vendor Boot-ROM Command Report

Date: 2026-06-13

## Objective

Add a CMSIS-DAP vendor command so HB Probe Basic can reboot an ESP32-P4 into ROM download mode through the existing high-speed USB connection. This is intended to let the host tool request ROM mode first, then flash firmware without requiring a second USB-UART cable.

## Implementation

- Added real CMSIS-DAP vendor command handling in `code/hbprobe/main/cmsis_dap/DAP_vendor_stub.c`.
- Added `ID_DAP_Vendor5` boot-ROM command:
  - request: `[0x85, 0x42]`
  - response on accepted command: `[0x85, DAP_OK, 1]`
  - schedules a short delayed FreeRTOS task, sets `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT`, then directly triggers HP CPU reset.
- Added `hbprobe_vendor_link_anchor()` and referenced it from `hbprobe_dap_init()` so the final ELF links the strong vendor handler instead of the CMSIS-DAP weak stub.
- Added `boot-rom` support to `code/hbprobe/tools/hbprobe_bulk.py`.

## TRM Evidence

The local TRM is:

```text
/Users/franklong/ProbeBridge/downloads/ESP32-P4/official_materials/reference_manual/esp32-p4_technical_reference_manual_en.pdf
```

Relevant extracted sections:

- TRM page 774-775, Chapter 11 Chip Boot Control:
  - `EFUSE_DIS_FORCE_DOWNLOAD` controls whether software may force the chip from SPI Boot mode to Joint Download Boot mode.
  - If the eFuse is 0, software can force Joint Download Boot by setting `LPSYSREG_FORCE_DOWNLOAD_BOOT` and triggering a CPU reset.
- TRM page 1313, `LP_SYSTEM_SYS_CTRL_REG`:
  - `LP_SYSTEM_SYS_SW_RST` triggers software system reset.
  - `LP_SYSTEM_FORCE_DOWNLOAD_BOOT` forcibly enters Joint Download Boot mode when pad boot mode is SPI Boot mode.
- TRM page 1246, LP System overview:
  - `LP_SYSTEM_FORCE_DOWNLOAD_BOOT` forcibly switches from SPI Boot mode to Joint Download Boot mode.

Conclusion: the correct software path should be `FORCE_DOWNLOAD_BOOT + CPU reset`, not `FORCE_DOWNLOAD_BOOT + SYS_SW_RST`. The current code therefore avoids `esp_restart()` shutdown handlers and the IDF module-reset wrapper, and instead resets the HP CPUs directly after setting the force-download bit.

Host command:

```bash
cd /Users/franklong/ProbeBridge/code/hbprobe
.venv/bin/python tools/hbprobe_bulk.py boot-rom
```

## Verified

- Firmware build passes with ESP-IDF 6.2:

```text
hbprobe.bin binary size 0xb06a0 bytes.
Smallest app partition is 0x100000 bytes.
0x4f960 bytes (31%) free.
```

- Final ELF contains the strong vendor handler:

```text
40011534 T DAP_ProcessVendorCommand
40010c3c W DAP_ProcessVendorCommandEx
40011532 T hbprobe_vendor_link_anchor
```

- Manual ROM mode flashing succeeds on `/dev/cu.usbmodem11301`:
  - esptool connected to ESP32-P4 revision v1.3
  - MAC: `30:ed:a0:e3:49:09`
  - bootloader and partition table verified
  - app image reflashed and hash verified
  - hard reset completed
- After flashing, the app re-enumerates as `HB Probe Basic` at USB high speed and `tools/hbprobe_bulk.py stats` works.
- The `boot-rom` vendor command is accepted by the app and the app drops off USB.
- With the earlier `esp_restart()` implementation, the board did not enumerate as ROM loader after the vendor command.
- A temporary `FORCE_DOWNLOAD_BOOT + LP_SYSTEM_REG_SYS_SW_RST` version was built, but TRM review shows this is not the preferred path because Chapter 11 explicitly says CPU reset.
- The current code has been corrected to set `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT`, disable interrupts, reset/stall the other HP core, and reset the current HP core.
- The corrected direct-CPU-reset implementation has been flashed and verified:
  - app mode stats read succeeds
  - `tools/hbprobe_bulk.py boot-rom` returns accepted
  - ROM CDC re-enumerates as `/dev/cu.usbmodem11301`
  - `esptool --chip esp32p4 --before no-reset chip-id` connects to ESP32-P4 revision v1.3 and reads MAC `30:ed:a0:e3:49:09`
- Manual ROM entry enumerates as Espressif ROM USB CDC:
  - product: `ESP32-P4` / `ESP32_P4`
  - vendor: `Espressif`
  - VID: `0x303a`
  - PID: `0x0012`
  - speed: 12 Mbps full-speed
  - macOS node observed: `/dev/cu.usbmodem11301`

## Current Status

The vendor boot-ROM path is now validated end to end on the tested board.

Known findings:

- `boot-rom` command packet handling is verified.
- `FORCE_DOWNLOAD_BOOT + esp_restart()` was not sufficient on the tested board; it dropped USB without ROM enumeration.
- `FORCE_DOWNLOAD_BOOT + direct HP CPU reset` matches the TRM wording and works.

## Next Steps

1. Wrap `tools/hbprobe_bulk.py boot-rom` plus ROM port wait plus `idf.py flash` into a single helper command.
2. Add a host-side timeout/error message if ROM CDC does not appear after vendor command.
3. Keep the TRM citation in code comments if this path is touched again.
