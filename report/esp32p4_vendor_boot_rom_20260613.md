# ESP32-P4 Vendor Boot-ROM Command Report

Date: 2026-06-13

## Objective

Add a CMSIS-DAP vendor command so HB Probe Basic can reboot an ESP32-P4 into ROM download mode through the existing high-speed USB connection. This is intended to let the host tool request ROM mode first, then flash firmware without requiring a second USB-UART cable.

## Implementation

- Added real CMSIS-DAP vendor command handling in `code/hbprobe/main/cmsis_dap/DAP_vendor_stub.c`.
- Added `ID_DAP_Vendor5` boot-ROM command:
  - request: `[0x85, 0x42]`
  - response on accepted command: `[0x85, DAP_OK, 1]`
  - schedules a short delayed FreeRTOS task, sets `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT`, then triggers `LP_SYSTEM_REG_SYS_SW_RST`.
- Added `hbprobe_vendor_link_anchor()` and referenced it from `hbprobe_dap_init()` so the final ELF links the strong vendor handler instead of the CMSIS-DAP weak stub.
- Added `boot-rom` support to `code/hbprobe/tools/hbprobe_bulk.py`.

Host command:

```bash
cd /Users/franklong/ProbeBridge/code/hbprobe
.venv/bin/python tools/hbprobe_bulk.py boot-rom
```

## Verified

- Firmware build passes with ESP-IDF 6.2:

```text
hbprobe.bin binary size 0xb0670 bytes.
Smallest app partition is 0x100000 bytes.
0x4f990 bytes (31%) free.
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
- With the earlier `esp_restart()` implementation, the board did not enumerate as ROM loader after the vendor command. This suggests `FORCE_DOWNLOAD_BOOT` needs a digital system reset on ESP32-P4, not only the IDF CPU-reset restart path.
- The current code has been changed to set `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT` and then trigger `LP_SYSTEM_REG_SYS_SW_RST`.
- Manual ROM entry enumerates as Espressif ROM USB CDC:
  - product: `ESP32-P4` / `ESP32_P4`
  - vendor: `Espressif`
  - VID: `0x303a`
  - PID: `0x0012`
  - speed: 12 Mbps full-speed
  - macOS node observed: `/dev/cu.usbmodem11301`

## Current Blocker

The original manual-ROM blocker has been resolved by rebooting the board into ROM download mode again; esptool can then open the port and flash normally.

The remaining unverified point is the revised vendor-command reset path:

- `boot-rom` command packet handling is verified.
- `FORCE_DOWNLOAD_BOOT + esp_restart()` is not sufficient on the tested board; it drops USB without ROM enumeration.
- `FORCE_DOWNLOAD_BOOT + LP_SYSTEM_REG_SYS_SW_RST` builds successfully but still needs to be flashed and tested.

## Next Steps

1. Manually put the board into ROM download mode once more.
2. Flash the revised `LP_SYSTEM_REG_SYS_SW_RST` implementation.
3. From app mode, run `.venv/bin/python tools/hbprobe_bulk.py boot-rom`.
4. Confirm ROM CDC appears and `idf.py -p /dev/cu.usbmodem11301 flash` can run without manual intervention.
5. If the digital reset path still does not enumerate ROM USB, add a TinyUSB disconnect/uninstall delay before asserting `SYS_SW_RST`.
