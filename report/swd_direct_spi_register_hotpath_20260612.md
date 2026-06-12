# SWD GP-SPI3 register hot path and LA capture report - 2026-06-12

## Goal

Optimize each SWD transfer by removing ESP-IDF `spi_device_polling_transmit()` scheduling from the SPI-assisted path, put the hot path in IRAM/inline helpers, and verify GPIO/SPI switching overhead with LA capture.

## Changes

- Reworked `code/hbprobe/main/hbprobe_dap.c` SWD SPI hot path to trigger GP-SPI3 directly through registers:
  - `GPSPI3.clock/user/ms_dlen/data_buf/cmd`
  - GPIO matrix output switch through `GPIO.func_out_sel_cfg`
  - no `spi_device_polling_transmit()`, `spi_device_acquire_bus()`, or `SPI_TRANS_*` in SWD transfer hot path.
- Kept ESP-IDF SPI driver only for one-time bus/device setup and actual-frequency query.
- Cached the calculated GP-SPI clock register in `s_swd_spi_clock_reg`; direct transactions write the cached value before `cmd.update/cmd.usr`.
- Configured P4 GPSPI3 SPLL source and pre-divider directly, matching the IDF `spi_bus_add_device()` clock-prediv logic.
- Marked direct GPIO/SPI helpers and externally-called SWD SPI helpers with `IRAM_ATTR`; inner helpers are `static inline`.
- Extended `skill/analyze_swd_timing.py` to report inter-burst SWCLK gaps.

## Root Cause Found

The first register-only attempt failed before DPIDR read. LA capture:

- `skill/captures/swd_directspi_rx32_1m_regpath_500m_20260612.sr`
- `skill/captures/swd_directspi_rx32_1m_regpath_500m_20260612.dsl`

showed only 2 SWCLK edges. The direct path was setting `cmd.usr`, but did not apply the SPI clock setup that IDF normally performs inside transaction setup (`spi_hal_setup_device()` / clock source pre-divider / `GPSPI3.clock`). After writing the clock source/pre-divider and cached clock register explicitly, DPIDR reads recovered.

## Verification

- Build: `idf.py build` passed.
- Flash: `idf.py -p COM23 flash` passed.
- GPIO-only control check: DPIDR `0x6ba02477` passed.
- `spi-rx32` 1 MHz: DPIDR `0x6ba02477` passed.
- `spi-rx32` 10 MHz: DPIDR `0x6ba02477` passed.
- H750 SRAM benchmark at 10 MHz:
  - address `0x24000000`
  - length `0x80000`
  - write `5.994985 s`, `0.087 MB/s`
  - read `6.135258 s`, `0.085 MB/s`
  - verify passed
  - result: `skill/h750_ram_rw_10000k_20260612_151409/result.json`

## LA Evidence

Final capture:

- SR: `skill/captures/swd_directspi_rx32_10m_clockfix_capratio1_500m_20260612.sr`
- DSView: `skill/captures/swd_directspi_rx32_10m_clockfix_capratio1_500m_20260612.dsl`
- OpenOCD log: `skill/captures/swd_directspi_rx32_10m_clockfix_capratio1_500m_20260612.openocd.log`

Analysis at 500 MHz sample rate:

- SWCLK edges: `54906`
- SWDIO edges: `13662`
- Burst SWCLK average: `9.990980 MHz`
- Burst SWCLK median: `10.000000 MHz`
- Inter-burst gap threshold: `>300 ns`
- Inter-burst gaps:
  - count `5100`
  - min `498.0 ns`
  - median `852.0 ns`
  - p95 `18.902 us`
  - max `1.335 ms`
- Top gaps: `1.335 ms`, `547.844 us`, `524.546 us`, `309.714 us`, `268.192 us`, `217.644 us`, `217.106 us`, `204.116 us`

Conclusion: the SPI burst clock now follows the host-requested 10 MHz. The remaining throughput limit is not the SPI bit clock, but the many inter-burst gaps between short SWD phases/transfers. The minimum sub-microsecond gaps are the current GPIO/SPI direction and `cmd.update/cmd.usr` handoff cost; the longer us/ms gaps come from OpenOCD/CMSIS-DAP transaction granularity, WAIT/retry/control flow, and host-side command pacing.

## Next Steps

- Add P4-side timestamp/GPIO markers around request TX, turnaround, ACK GPIO read, data SPI RX/TX, parity, and idle to split the 498 ns to 852 ns minimum gap into exact code sections.
- Reduce per-phase register writes by precomputing TX-mode and RX-mode register values and only changing `ms_dlen`, `data_buf`, and direction-sensitive fields.
- Revisit keeping SWDIO routed to SPI across adjacent phases, but only after proving WAIT/FAULT/error paths restore GPIO output safely.
- Implement CMSIS-DAP multi-queue/block command behavior from upstream DAPLink to reduce host/OpenOCD command pacing gaps.
