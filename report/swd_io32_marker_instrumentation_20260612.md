# SWD IO32 marker instrumentation - 2026-06-12

## Purpose

User measured current IDCODE read timing:

- request frame to turnaround: `6.1 us`
- ACK to RDATA: `4.8 us`
- RDATA32 to parity: `5.0 us`

This build adds GPIO32 marker transitions on the ESP32-P4 SWD hot path so the next LA capture can attribute these gaps to exact firmware regions.

## Marker Pin

- marker: `GPIO32`
- initialized as push-pull output
- idle level: low

## Marker Semantics

For a normal `spi-rx32` SWD read transfer:

1. `request -> turnaround`
   - GPIO32 is set high after `hbprobe_swd_spi_request_out()` completes.
   - GPIO32 is cleared at the beginning of the turnaround block in `SWD_Transfer`.
   - This high window approximates request-path exit to turnaround-entry software overhead.

2. `ACK -> RDATA`
   - GPIO32 is set high after ACK bits have been read and the ACK is `DAP_TRANSFER_OK`.
   - GPIO32 is cleared immediately before `GPSPI3.cmd.usr = 1` starts the 32-bit RX transaction.
   - This high window approximates ACK-complete to SPI-RX-trigger overhead.

3. `RDATA32 -> parity`
   - GPIO32 is set high after GP-SPI RX32 completes and `GPSPI3.data_buf[0]` is read.
   - GPIO32 is cleared immediately before the GPIO parity clock falling edge.
   - This high window approximates RX-complete to GPIO-parity-clock overhead.

The marker adds a small number of register writes, so this build is for attribution/debug, not final speed benchmarking.

## Verification

Build:

- command: `idf.py build`
- result: passed

Flash:

- command: `idf.py -p COM23 flash`
- result: passed

OpenOCD IDCODE smoke:

- command: `python skill\swd_openocd_stimulus.py --io-mode spi-rx32 --spi-khz 10000 --adapter-khz 10000 --log skill\captures\swd_io32_marker_10m_20260612.openocd_smoke.log`
- result: passed
- DPIDR: `0x6ba02477`

## Suggested Capture

- SWDIO: `CH8`
- SWCLK: `CH9`
- SWO: `CH10`
- NRST: `CH11`
- marker GPIO32: connect to an available LA channel
- trigger: `CH9` falling edge for IDCODE read, or GPIO32 rising edge if isolating software windows
- sample rate: `500 MHz`
- threshold: use the same threshold that reliably captures SWCLK on this board

## Next Step

Use the GPIO32 windows to decide the next optimization:

- wide request marker window: request TX completion/restore path should be specialized for immediate turnaround.
- wide ACK marker window: pre-arm RX32 SPI config before ACK so ACK OK only asserts `SPI_USR`.
- wide RDATA marker window: reduce RX completion processing and SWCLK GPIO restore before parity.
