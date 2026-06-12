# SWD SPI RX32 Host Clock Sync Report - 2026-06-12

## Goal

Fix the case where Keil/OpenOCD sets SWD clock to 10 MHz but an IDCODE/DPIDR read still shows about 1.2 MHz on the logic analyzer.

## Root Cause

The previous default SPI mode was `spi-req`, so only the 8-bit SWD request used GP-SPI. ACK, 32-bit read data, read parity, turnaround, and idle cycles still used GPIO bitbang. Therefore an IDCODE/DPIDR read was dominated by the GPIO read path and could measure around 1.2 MHz even after the host requested 10 MHz.

`spi-split` was tested and can connect at 10 MHz, but it attempts to receive the 33-bit read-data-plus-parity phase through SPI. Per the current design constraint, read acceleration must only use SPI for the 32-bit RDATA field; ACK and read parity stay on GPIO bitbang.

## Changes

- Changed default CMSIS-DAP SWJ clock from 1 MHz to 10 MHz.
- Changed default SWD I/O mode to `HBPROBE_SWD_IO_SPI_RX32`.
  - SWD request: SPI TX.
  - SWD ACK: GPIO bitbang.
  - SWD 32-bit read data: SPI RX.
  - SWD read parity: GPIO bitbang.
  - SWD turnaround/idle: GPIO bitbang.
- Added `hbprobe_swd_io_clock_update(clock_hz)` and call it from `DAP_SWJ_Clock()`, so Keil/OpenOCD host clock changes reconfigure the active SPI clock.
- Removed the previous 8 MHz cap on the SPI RX device clock; read SPI now follows the host-requested clock subject to the existing 100 kHz to 80 MHz clamp.
- When switching back to GPIO-only mode, SPI status clocks are cleared to avoid stale status output.

## Verification

Build:

- Command: `ninja -C build`
- Result: success.

Flash:

- Command: `idf.py -p COM23 flash`
- Result: success; ESP32-P4 flashed and hard-reset.

Default firmware status after boot:

- `enabled=1`
- `io_mode=3` (`HBPROBE_SWD_IO_SPI_RX32`)
- `requested_hz=10000000`
- `actual_khz=10000`
- `read_actual_khz=10000`
- `init_err=0`
- `last_err=0`

OpenOCD 10 MHz smoke test:

- Command: `openocd ... -c "adapter speed 10000" -c "init; dap info; shutdown"`
- Result: success.
- OpenOCD read `SWD DPIDR 0x6ba02477` and detected the STM32H750 Cortex-M7 target.

Firmware status after the OpenOCD 10 MHz transaction:

- `enabled=1`
- `io_mode=3`
- `requested_hz=10000000`
- `actual_khz=10000`
- `read_actual_khz=10000`
- `request_calls=666`
- `read_32_calls=326`
- `read_bits_ok=326`
- `read_bits_fail=0`
- `last_read_count=32`

This confirms the 32-bit read-data phase is using SPI RX at 10 MHz and not falling back to GPIO.

## Waveform Status

Automated Kingst/sigrok capture was attempted, but `sigrok-cli --scan` returned `LIBUSB_ERROR_ACCESS` for the Kingst device. No new automated `.sr` waveform was captured in this pass.

Manual LA validation should isolate the 32-bit RDATA burst in an IDCODE/DPIDR read. ACK, read parity, turnaround, and idle cycles are intentionally still GPIO bitbang and can remain slower; the 32-bit data burst should show the 10 MHz SPI clock.

