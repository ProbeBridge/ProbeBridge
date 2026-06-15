# SWD Timing Optimization Report - 2026-06-15

## Goal

Optimize the current ESP32-P4 dedicated-GPIO SWD timing path using the dedicated GPIO throughput benchmark data and verify with OpenOCD plus LA captures.

## Changes

- Added ordered dedicated GPIO raw helpers:
  - `hbprobe_dedicated_read_in()` uses `csrr 0x804` with memory clobber.
  - `hbprobe_dedicated_read_out()` uses `csrr 0x805` with memory clobber.
  - `hbprobe_dedicated_write_all()` uses `csrw 0x805` with memory clobber.
- Kept dedicated output enable/disable and simple set/clear on the original IDF/CSR helper path. A direct `csrrs/csrrc x0` experiment caused early boot instability and was reverted.
- Fixed SWD read sampling order in the dedicated delay path: sample SWDIO after SWCLK is driven low and before the next rising edge, matching the existing bitbang timing model.
- Added a dedicated no-delay experimental fast path for `SWD_TransferFast()`.
  - No-delay request/ACK uses ordered `csrw/csrr` operations.
  - OK read-data and write-data use inline CSR loops to avoid the previous ACK-to-RDATA callee-save register spill.
  - Parity is computed with an inline XOR/table expression instead of `__paritysi2`.
- Updated the calibrated 10 MHz delay point from `{0,0,0,0}` to `{1,0,0,1}` for `{line,write,read,cycle}`.

## Root Cause

The dedicated GPIO benchmark showed the raw `csrw 0x805` output path can toggle at about `10.125 CPU cycles/period`, so the pad path itself was not the main blocker.

The actual SWD issue was the 10 MHz delay table. At 8 MHz the auto table generated:

`line=1, write=0, read=0, cycle=1, fast_clock=0`

At 8.5 MHz and above, interpolation reached:

`line=0, write=0, read=0, cycle=0, fast_clock=1`

That forced the experimental no-delay path, which was too aggressive for the H750 DP IDR read. OpenOCD failed at 8.5/9/9.5/10 MHz with `cannot read IDR`.

Adding only `line=1` and `cycle=1` at 10 MHz restored stable DP access while keeping write/read delays at zero.

## Verification

Build and flash:

- `idf.py build flash -p COM23`
- Result: success
- `hbprobe.bin`: `0xbfde0` bytes, `0x40220` bytes free in app partition

Delay status after flash:

```text
requested_hz=10000000
auto_line_delay=1
auto_write_delay=0
auto_read_delay=0
auto_cycle_delay=1
fast_clock=0
```

OpenOCD speed sweep:

| Adapter speed | Result |
| --- | --- |
| 1 MHz | PASS, DPIDR `0x6ba02477` |
| 2 MHz | PASS, DPIDR `0x6ba02477` |
| 4 MHz | PASS, DPIDR `0x6ba02477` |
| 6 MHz | PASS, DPIDR `0x6ba02477` |
| 8 MHz | PASS, DPIDR `0x6ba02477` |
| 8.5 MHz before delay-table fix | FAIL, cannot read IDR |
| 10 MHz before delay-table fix | FAIL, cannot read IDR |
| 10 MHz after delay-table fix | PASS, DPIDR `0x6ba02477` |

Final 10 MHz OpenOCD log:

- `skill/captures/openocd_swd_10000k_default_delay_table.log`
- `clock speed 10000 kHz`
- `SWD DPIDR 0x6ba02477`

LA capture:

- SR: `skill/captures/swd_dedic_openocd_10m_default_delay_table_20260615_151429.sr`
- DSView: `skill/captures/swd_dedic_openocd_10m_default_delay_table_20260615_151429.dsl`
- Channels: CH8 SWDIO, CH9 SWCLK, CH11 NRST
- Samplerate: 500 MHz
- Decoder summary:
  - SWCLK burst median: about `9.26 MHz`
  - SWDIO stable around SWCLK rising: `10177/10197`, `99.8%`
  - SWD packets decoded include `OK=172`
  - Example decoded packet: `DP R A=0x0 ACK=OK`

RAM benchmark:

- Command: `python skill/benchmark_h750_ram_openocd.py 10000 --scripts G:\daplink_hs\openocd-hb\tcl --length 0x80000 --work-dir skill\h750_ram_rw_10000k_swd_timing_opt_20260615`
- Actual OpenOCD clock: `10000 kHz`
- DPIDR: `0x6ba02477`
- Test region: `0x24000000`, length `0x80000`
- Write: `0.693 MB/s`
- Read: `0.705 MB/s`
- Verify: PASS
- Result: `skill/h750_ram_rw_10000k_swd_timing_opt_20260615/result.json`

## Remaining Bottlenecks

- Default 10 MHz is now stable, but phase timing is slower because it intentionally avoids the unstable all-zero-delay path.
- RAM throughput is still far below SWD line-rate. The remaining limit is likely CMSIS-DAP/OpenOCD transfer granularity, per-transfer command overhead, and lack of full DAP multi-queue batching in the current P4 implementation.
- The no-delay fast path remains useful as an experimental path, but it should not be the default for H750 at 10 MHz until ACK/RDATA timing is reworked and validated with real OK transfers.

## Next Steps

- Port the official DAPLink multi-transfer queue behavior more completely instead of only optimizing single `SWD_Transfer`.
- Add an OpenOCD benchmark mode that emits a long AP memory read/write burst and records transfer counts, packet sizes, and USB/DAP queue depth.
- Use LA marker GPIO around DAP request dispatch, SWD transfer entry, USB callback, and OpenOCD burst boundaries to separate USB/host overhead from SWCLK waveform limits.
