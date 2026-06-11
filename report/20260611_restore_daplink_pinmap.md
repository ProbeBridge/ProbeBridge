# Restore DAPLink Firmware Pinmap

Date: 2026-06-11

## Change

Restored the ESP32-P4 firmware from the temporary QSPI/PARLIO test app back to the HB Probe Basic DAPLink/CDC/SWO firmware path.

Pin map now used by firmware:

- CDC target UART RX: GPIO3
- CDC target UART TX: GPIO4
- SWO RX: GPIO5
- Target nRESET: GPIO6
- SWCLK: GPIO7
- SWDIO: GPIO8

The user message listed `CDC_RX IO3` and `CDC_RX IO4`; this implementation treats IO4 as CDC target UART TX.

## Implementation Notes

- Restored `code/hbprobe/main/main.c` to the DAPLink firmware structure from the pre-test implementation.
- Restored `code/hbprobe/main/CMakeLists.txt` so the USB, DAP, SWO, and CMSIS-DAP sources are compiled again.
- Disabled the old USB throughput trace GPIO pulses so GPIO5/6/7 are not touched by debug tracing.
- Moved runtime console logs back to USB Serial/JTAG in `sdkconfig.defaults`, keeping the target CDC UART pins free.
- Kept `board_power_init()` configuring ESP_LDO_VO4 to 3.3 V.

## Verification

Build:

- Command: `idf.py build`
- Result: passed
- Warning: existing `DAP_SWJ_Clock` unused variable `delay`

Flash:

- Command: `idf.py -p COM23 flash`
- Result: passed, hash verified, hard reset completed

Windows enumeration after flash:

- CDC ACM: `USB 串行设备 (COM26)`, `USB\VID_0D28&PID_0205&MI_00`
- CMSIS-DAP v2: `USBDevice CMSIS-DAP v2`, `USB\VID_0D28&PID_0205&MI_02`

No SWD target transaction test was run in this step.
