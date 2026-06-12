# SWD fast GPIO ACK/turnaround experiment - 2026-06-12

## User Measurement

On commit `2d9c23a`, user measured:

- request 8 clocks end to GPIO32 rising edge: `2.3 us`
- ACK OK to RDATA marker width: `1.25 us`
- RX32 complete and `data_buf` read to GPIO32 high: `2.24 us`
- GPIO32 high to low before parity: `1.27 us`
- turnaround + ACK and 1-bit/parity GPIO portions run at about `1 MHz`

The first two software gaps are now much smaller than before, but the remaining non-SPI SWD bits still look slow on the LA.

## Change

For SPI-accelerated SWD transfers with `DAP_Data.nominal_clock >= 5 MHz`, the following GPIO-only SWD phases now use the explicit fast GPIO macros instead of the generic delayed macros:

- request-to-ACK turnaround clocks
- 3-bit ACK read
- read-data-to-host turnaround clocks
- host-to-write-data turnaround clocks
- SPI-byte write parity fallback
- idle cycles

This keeps GPIO-only mode and low-speed SPI mode on the existing delayed path, while forcing 10 MHz SPI mode onto the direct `SW_CLOCK_CYCLE_FAST()` / `SW_READ_BIT_FAST()` style GPIO path.

## Verification

Build:

- command: `idf.py build`
- result: passed

Flash:

- command: `idf.py -p COM23 flash`
- result: passed

OpenOCD IDCODE smoke:

- command: `python skill\swd_openocd_stimulus.py --io-mode spi-rx32 --spi-khz 10000 --adapter-khz 10000 --log skill\captures\swd_fast_gpio_ack_turnaround_10m_20260612.openocd_smoke.log`
- result: passed
- DPIDR: `0x6ba02477`

SRAM benchmark:

- command: `python skill\benchmark_h750_ram_openocd.py 10000 --timeout 180`
- address: `0x24000000`
- length: `0x80000`
- write: `2.605986 s`, `0.201 MB/s`
- read: `3.083703 s`, `0.170 MB/s`
- verify: passed
- result: `skill/h750_ram_rw_10000k_20260612_164641/result.json`

Compared with the previous build (`0.201/0.171 MB/s`), the bulk SRAM benchmark is essentially unchanged.

## Interpretation

This change is mainly a waveform experiment. If LA now shows faster turnaround/ACK/parity clocks, then the earlier 1 MHz observation was caused by the delayed macro path. If LA still shows about 1 MHz, then the bottleneck is likely the raw GPIO register write/read latency or the surrounding phase scheduling, not the delay macro.

The next likely optimization is not another GPIO macro change. It should either:

- reduce the number of GPIO/SPI phase switches per SWD transfer, or
- move ACK sampling to a peripheral-backed path that preserves SWD turnaround timing.
