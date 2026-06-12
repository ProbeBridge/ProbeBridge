# SWD RX32 pre-arm and request-release optimization - 2026-06-12

## Input Measurement

User measurement on the previous IO32-marker build:

- request 8 SWCLK end to GPIO32 rising edge: `5.8 us`
- ACK OK to RDATA start marker width: `4.72 us`
- RX32 complete/data_buf read to GPIO parity marker high: `2.32 us`
- marker high to low before parity clock: about `3.2 us`

Conclusion: the largest cost was not 33-bit capability or SWD target timing. It was short GP-SPI transaction setup/teardown and GPIO matrix/OE switching around each SWD phase.

## Changes

1. Request-specific TX completion path

- `hbprobe_swd_spi_request_out()` now uses `hbprobe_swd_spi_direct_tx_words(..., release_for_turnaround=true)`.
- After the 8-bit request SPI transaction completes, SWDIO is restored to GPIO but left input-disabled/output-disabled for turnaround.
- This avoids restoring SWDIO as output high and then immediately disabling it in `SWD_Transfer`.

2. GPIO matrix whole-register write

- `hbprobe_dap_output_signal()` now writes `GPIO.func_out_sel_cfg[gpio].val` once instead of four volatile bitfield writes.
- This affects SWCLK/SWDIO switching for TX, RX, GPIO restore, and parity paths.

3. RX32 pre-arm

- Added `hbprobe_swd_spi_prepare_data32_in()`.
- For fast SPI_RX32 read transfers, RX32 GP-SPI configuration and `SPI_UPDATE` are performed after turnaround and before ACK sampling.
- After ACK OK, the hot path only connects SWCLK to GP-SPI, clears the marker, and asserts `GPSPI3.cmd.usr`.

Important note: RX32 pre-arm can move some delay from `ACK -> RDATA` into the earlier `turnaround -> ACK` idle region. The benchmark below shows the total transaction cost still improves significantly.

## Verification

Build:

- command: `idf.py build`
- result: passed

Flash:

- command: `idf.py -p COM23 flash`
- result: passed

OpenOCD IDCODE smoke:

- command: `python skill\swd_openocd_stimulus.py --io-mode spi-rx32 --spi-khz 10000 --adapter-khz 10000 --log skill\captures\swd_prearm_rx32_request_release_10m_20260612.openocd_smoke.log`
- result: passed
- DPIDR: `0x6ba02477`

SRAM benchmark:

- command: `python skill\benchmark_h750_ram_openocd.py 10000 --timeout 180`
- address: `0x24000000`
- length: `0x80000`
- write: `2.606086 s`, `0.201 MB/s`
- read: `3.067648 s`, `0.171 MB/s`
- verify: passed
- result: `skill/h750_ram_rw_10000k_20260612_163159/result.json`

Previous comparable marker build result was about:

- write: `0.116 MB/s`
- read: `0.121 MB/s`

So this change improves:

- write throughput by about `73%`
- read throughput by about `41%`

## What To Check On LA

Keep using GPIO32 marker:

- request end to GPIO32 rising should shrink if request-release helped.
- ACK OK marker width should shrink if RX32 pre-arm worked.
- also inspect the gap between turnaround clock and ACK clocks, because RX32 pre-arm intentionally happens before ACK.

If the total SWCLK idle around read transfer is still multi-us, next candidates are:

- use separate preconfigured GP-SPI peripherals for TX and RX and only switch GPIO matrix on the hot path.
- move ACK sampling to SPI or RMT only if it can preserve SWD turnaround semantics.
- reduce marker/debug instrumentation after phase attribution is complete.
