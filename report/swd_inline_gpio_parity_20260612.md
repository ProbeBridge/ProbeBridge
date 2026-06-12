# SWD inline GPIO parity optimization - 2026-06-12

## User Measurement Before This Change

User-measured IDCODE read timing after commit `a57ec6b`:

- request frame to turnaround: `5.89 us`
- ACK to RDATA: `4.64 us`
- RDATA32 to parity: `5.31 us`

Compared with the previous values (`6 us`, `5 us`, `7.6 us`), the redundant SWDIO restore removal helped, especially on `RDATA32 -> parity`, but the parity bit still had a multi-us gap.

## Constraint

Do not use 33-bit GP-SPI RX for `RDATA[31:0] + parity`.

ESP32-P4 GP-SPI can add extra clocks in this mode, so using 33-bit RX is not safe for SWD. The parity bit must remain a separate GPIO clock.

## Change

Added a dedicated high-speed path:

- `hbprobe_swd_spi_data32_in_parity()`

This function keeps the protocol as:

- `32-bit GP-SPI RX` for RDATA
- one explicit GPIO SWCLK cycle for parity

The difference is that the parity GPIO cycle is now performed immediately inside the same IRAM hot path after the SPI RX finishes. This avoids returning to `SW_DP.c` and then executing the generic `SW_READ_BIT()` macro.

The old `hbprobe_swd_spi_data32_in()` path remains as fallback. The new path is only selected for SPI_RX32/SPI_BYTE read transfers when `DAP_Data.fast_clock != 0`.

## Verification

Build:

- command: `idf.py build`
- result: passed

Flash:

- command: `idf.py -p COM23 flash`
- result: passed

OpenOCD IDCODE smoke:

- command: `python skill\swd_openocd_stimulus.py --io-mode spi-rx32 --spi-khz 10000 --adapter-khz 10000 --log skill\captures\swd_rx32_inline_gpio_parity_10m_20260612.openocd_smoke.log`
- result: passed
- DPIDR: `0x6ba02477`

SRAM benchmark:

- command: `python skill\benchmark_h750_ram_openocd.py 10000 --timeout 180`
- address: `0x24000000`
- length: `0x80000`
- write: `4.528276 s`, `0.116 MB/s`
- read: `4.343604 s`, `0.121 MB/s`
- verify: passed
- result: `skill/h750_ram_rw_10000k_20260612_160731/result.json`

LA status:

- `sigrok-cli --scan` still reports Kingst `LIBUSB_ERROR_ACCESS`, so automated CH9 falling-edge capture was not possible in this run.

## Expected Waveform Effect

The main expected improvement is `RDATA32 -> parity`.

The remaining floor for that gap is:

- GP-SPI RX `cmd.usr` completion visibility
- reading `GPSPI3.data_buf[0]`
- one SWCLK GPIO matrix restore
- one GPIO low/sample/high parity cycle

If this still measures above about `2 us`, the next likely bottleneck is the GP-SPI completion/update synchronization rather than CMSIS-DAP macro overhead.

## Next Optimization Target

If user waveform confirms `RDATA32 -> parity` is lower, the next target should be `ACK -> RDATA`:

- pre-arm the 32-bit RX register configuration before ACK sampling
- after ACK OK, only route SWCLK to SPI and assert `SPI_USR`

That should reduce the current `4.64 us` ACK-to-RDATA gap.
