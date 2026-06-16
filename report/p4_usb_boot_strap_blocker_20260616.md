# ESP32-P4 USB Boot Strap Blocker

Date: 2026-06-16

Base commit: `bada5b3 la: add 12-bit counter pattern source`

## Problem

The board does not enumerate as the HBProbe CMSIS-DAP/LA USB device `0d28:0205`. It enumerates as Espressif USB devices instead.

Observed macOS USB state:

- Espressif USB-JTAG/serial
- Espressif `ESP32_P4`
- no HBProbe `0d28:0205`

Serial ROM log on `/dev/cu.usbmodem11101`:

```text
ESP-ROM:esp32p4-eco2-20240710
Build:Jul 10 2024
rst:0x17 (CHIP_USB_UART_RESET),boot:0x0 (USB_BOOT)
wait usb download
```

## Register / Source Checks

`LP_SYSTEM_REG_SYS_CTRL_REG`:

```text
0x50110008 = 0x1fffc7f8
```

Bit 2 (`LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT`) is clear, so this is not the previous vendor-command software download flag.

ESP-IDF source confirms:

- `GPIO_STRAP_REG = DR_REG_GPIO_BASE + 0x38 = 0x500e0038`
- ESP32-P4 boot mode macros read `GPIO_STRAP_REG`
- normal SPI flash boot requires the strap value to match `IS_1XXX()` or legacy `0100`
- `boot:0x0` is not flash boot

Official Espressif esptool ESP32-P4 boot-mode documentation states:

- GPIO35 low at reset enters the serial bootloader.
- GPIO35 high enters normal execution mode.
- GPIO36 must be high for reliable serial bootloader entry when GPIO35 is low.
- boot log `boot:0xNN` is the GPIO strap register value.
- bit `0x04` is GPIO36, bit `0x08` is GPIO35.

Source: https://docs.espressif.com/projects/esptool/en/latest/esp32p4/advanced-topics/boot-mode-selection.html

## Likely Cause

Current jumper set includes strapping pins:

```text
GPIO26..34 -> GPIO39..47
GPIO36..38 -> GPIO48..50
```

GPIO34, GPIO35, GPIO36, GPIO37, and GPIO38 are ESP32-P4 strapping pins. GPIO34/GPIO36/GPIO37/GPIO38 being connected to LA input pins during reset can pull the strap state away from normal flash boot.

This explains why the board remains in `boot:0x0 (USB_BOOT)` and never reaches the HBProbe TinyUSB firmware.

## Immediate Hardware Action

Disconnect these jumpers before reset:

```text
GPIO34 -> GPIO47
GPIO36 -> GPIO48
GPIO37 -> GPIO49
GPIO38 -> GPIO50
```

Then physically reset or power-cycle the board without opening the USB-Serial/JTAG port.

Expected result:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-status
```

should find `0d28:0205`.

## Firmware/Tooling Adjustment

The `counter12` hardware pattern source was revised to avoid strapping pins:

```text
D0..D7   GPIO26..33 -> LA0..LA7 / GPIO39..46
D8       GPIO20     -> LA8 / GPIO47
D9       GPIO21     -> LA9 / GPIO48
D10      GPIO22     -> LA10 / GPIO49
D11      GPIO6      -> LA11 / GPIO50
```

GPIO23 remains free for RX clock output.

## Flash Note

`idf.py flash` rebuilds successfully, but verify reports an MD5 mismatch when only app descriptor bytes differ in readback. Before the 12-bit firmware change, a readback comparison showed the functional code bytes matched and only app git-version/build-time descriptor fields differed.

This should be rechecked after the board boots normally. The primary blocker observed here is still boot strap, not the LA code path.

## Impact on Current Task List

- Task0 44us gap: blocked until the board boots HBProbe firmware.
- Task3 12-bit counter validation: code support is ready, but test requires rewiring away from strapping pins.
- Task2 entropy auto path: host support is committed; hardware validation also needs HBProbe firmware running.
