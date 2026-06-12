# SWD RX32 GPIO parity gap note - 2026-06-12

## User Measurement

After the previous direct-SPI register hot-path fix, user-measured IDCODE read timing:

- request frame to turnaround: about `6 us`
- ACK to RDATA: about `5 us`
- RDATA32 to parity: about `7.6 us`

This confirms the `ACK -> RDATA` path improved from about `10 us` to about `5 us`, but the parity gap did not improve.

## 33-bit RX Decision

Do not use 33-bit GP-SPI RX for `RDATA[31:0] + parity`.

Reason: ESP32-P4 GP-SPI can emit extra clocks for non-supported bit lengths in this mode. Extra SWCLK after parity would corrupt the following SWD turnaround/idle timing, so the stable path must keep the data phase as `32-bit SPI RX` plus a separate GPIO parity clock.

## Minimal Fix Applied

`hbprobe_swd_spi_direct_rx()` previously restored both SWCLK and SWDIO to GPIO after the 32-bit SPI RX completed:

- restore SWCLK matrix output
- restore SWDIO matrix output
- drive SWCLK and SWDIO high
- enable SWCLK output
- keep SWDIO input

For the next operation, parity read, SWDIO is input-only. SWDIO was already restored to GPIO by the request phase before RX, so touching SWDIO again in this exact hot point only increases the `RDATA32 -> parity` gap.

Change:

- only restore SWCLK to GPIO after RX32
- only drive SWCLK high
- keep SWDIO input
- do not touch SWDIO matrix/output level in this gap

This avoids the unsupported 33-bit RX path and removes two unnecessary GPIO/matrix operations from the measured parity gap.

## Verification

Build:

- command: `idf.py build`
- result: passed

Flash:

- command: `idf.py -p COM23 flash`
- result: passed

OpenOCD smoke:

- command: `python skill\swd_openocd_stimulus.py --io-mode spi-rx32 --spi-khz 10000 --adapter-khz 10000 --log skill\captures\swd_rx32_gpio_parity_minrestore_10m_20260612.openocd_smoke.log`
- result: passed
- DPIDR: `0x6ba02477`

LA:

- requested capture: CH9/SWCLK falling edge
- automated capture not completed because `sigrok-cli --scan` still reports Kingst `LIBUSB_ERROR_ACCESS`, consistent with KingstVIS holding the analyzer.

## Remaining Optimization Space

With 33-bit RX excluded, remaining realistic targets are:

- `RDATA32 -> parity`: should still drop from `7.6 us` because the redundant SWDIO restore has been removed. Final value needs CH9-triggered waveform measurement.
- `ACK -> RDATA`: current `5 us` is mostly GPIO ACK to GP-SPI RX start overhead. Further improvement requires pre-arming the RX config before ACK or using separate preconfigured SPI peripherals for TX and RX so the hot path only switches GPIO matrix and asserts `SPI_USR`.
- `request -> turnaround`: current `6 us` is mostly GP-SPI TX completion and GPIO restore before turnaround. A request-specific TX path can leave SWDIO disabled for turnaround instead of restoring it as an output first.

The safe next target is a request-specific TX completion path plus explicit SWDIO restore only immediately before host output phases.
