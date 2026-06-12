# SWD direct-SPI gap optimization report - 2026-06-12

## User Measurement

User-measured waveform after commit `e284f8e`:

- line reset expected `10 MHz`, observed about `2 MHz`
- trigger: `CH9` / SWCLK falling edge
- read IDCODE request to turnaround gap: about `6 us`
- ACK to RDATA gap: about `10 us`
- RDATA32 to parity gap: about `7.6 us`

## Root Cause and Fix

The line reset regression was caused by `hbprobe_swd_spi_sequence_out()` accepting only up to 64 bits. CMSIS-DAP `DAP_SWJ_Sequence` can request count `0`, meaning `256` bits. That path returned false and `SWJ_Sequence()` fell back to GPIO bitbang, which explains the observed about `2 MHz` line reset.

Fixes applied:

- `hbprobe_swd_spi_sequence_out()` now supports up to `512` bits, matching the ESP32-P4 GP-SPI CPU buffer size (`16 * 32-bit data_buf`).
- 256-bit line reset can now be sent as one GP-SPI transaction instead of GPIO fallback.
- TX/RX fast-path SPI register values are precomputed:
  - `s_swd_spi_tx_user_reg`
  - `s_swd_spi_rx_user_reg`
  - `s_swd_spi_ctrl_reg`
  - `s_swd_spi_misc_reg`
- Hot path now writes whole `user/ctrl/misc` registers instead of many bitfields.
- Removed per-transaction FIFO reset bitfield writes from the hot path.

## Optimization Space Estimate

Current measured gaps have substantial software overhead:

- request to turnaround `6 us`: should be reducible to around `1 us` or lower with precomputed register writes and fewer GPIO matrix restores.
- ACK to RDATA `10 us`: largest current software gap. Precomputed RX register writes should reduce this significantly; expected target is `1-2 us`.
- RDATA32 to parity `7.6 us`: if parity remains GPIO-read after 32-bit SPI RX, expected target is about `1-2 us`. If we switch data+parity to a single 33-bit SPI RX after ACK, this gap can be almost eliminated, but that needs a dedicated waveform comparison because earlier debug kept parity on GPIO for safety.

The hard floor for a SPI/GPIO phase switch is expected to be sub-us: GPIO matrix/OE writes plus `GPSPI3.cmd.update` synchronization. Anything in the multi-us range is still avoidable software work or host/CMSIS-DAP transaction pacing.

## Verification

Build and flash:

- `idf.py build`: passed
- `idf.py -p COM23 flash`: passed

OpenOCD smoke:

- mode: `spi-rx32`
- adapter speed: `10000 kHz`
- DPIDR: `0x6ba02477`
- result: passed
- log: `skill/captures/swd_directspi_fastregs_10m_20260612.openocd_smoke.log`

SRAM benchmark:

- command: `python skill\benchmark_h750_ram_openocd.py 10000 --timeout 180`
- address: `0x24000000`
- length: `0x80000`
- write: `4.528210 s`, `0.116 MB/s`
- read: `4.691043 s`, `0.112 MB/s`
- verify: passed
- result: `skill/h750_ram_rw_10000k_20260612_153630/result.json`

Compared with previous report result (`0.087/0.085 MB/s`), this is a meaningful improvement, but still far from the SWCLK burst rate. Remaining throughput is dominated by short-transfer granularity and gaps between SWD phases/commands.

## LA Status

Automated LA capture could not be completed in this run because `KingstVIS.exe` is currently holding the Kingst LA device. `sigrok-cli --scan` reports `LIBUSB_ERROR_ACCESS`.

Planned capture once LA is released:

- channels: `CH8,CH9,CH10,CH11`
- trigger: `CH9=f`
- samplerate: `500 MHz`
- threshold: `0.9-0.9`
- output prefix: `skill/captures/swd_directspi_fastregs_10m_ch9fall_500m_20260612`

## Next Steps

- Re-run CH9 falling-edge capture after KingstVIS is closed and confirm line reset is 10 MHz SPI, not 2 MHz GPIO.
- Quantify request->turnaround, ACK->RDATA, and RDATA->parity gaps after this precomputed-register fix.
- If RDATA->parity remains large, test a separate 33-bit data+parity SPI RX path after ACK and compare against the current 32-bit SPI + GPIO parity path.
- Add GPIO marker/timestamp around direct TX done, GPIO turnaround, ACK read, direct RX start/end, and parity read if phase attribution is still ambiguous.
