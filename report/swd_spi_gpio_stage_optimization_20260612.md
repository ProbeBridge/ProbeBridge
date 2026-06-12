# SWD SPI/GPIO stage optimization report - 2026-06-12

## Scope

Target: ESP32-P4 HB Probe CMSIS-DAP v2 SWD fast path for STM32H750 RAM read/write.

Pins captured:
- CH0 / GPIO48: whole `SWD_Transfer()` fast-path envelope
- CH3 / GPIO32: sub-stage marker
- CH8 / GPIO8: SWDIO
- CH9 / GPIO7: SWCLK
- CH10 / GPIO5: SWO
- CH11 / GPIO6: nRESET

## Code changes kept

- Moved `DAP_ProcessCommand()` serialization to a packet-level mutex and removed the per-transfer FreeRTOS critical section from the SWD fast path.
- Added GPIO48/GPIO32 stage markers and `skill/analyze_swd_stages.py` for per-stage and per-phase timing.
- Added a direct GPIO toggle benchmark vendor command and `skill/hbprobe_gpio_toggle.py`.
- Kept the stable SPI3 TX8/TX32 + SPI2 RX32 read-data path.
- Optimized input-phase switching so SWDIO matrix output is not restored until the host actually needs to drive SWDIO.
- Reworked hot GPIO bitbang helpers to direct GPIO register accesses.

## Experiments not kept

- `REQ+turnaround+ACK` in one SPI command/dummy/MISO transaction:
  - Result: failed before DPIDR.
  - Evidence: `skill/captures/swd_stage_reqack12_100m_5ms_20260612_20260612_190433.sr`
  - Cause from LA: request bits on SWDIO did not match a valid SWD packet, so this is a GP-SPI command/SIO phase issue, not only ACK unpacking.

- SPI2 ACK4 (`turnaround+ACK[2:0]`) transaction:
  - Result: functional, but slower.
  - ACK clocks became 10 MHz, but the added SPI2 transaction start/wait gap was about 3.6 us.
  - Throughput regressed to write 0.180 MB/s, read 0.176 MB/s.
  - Evidence: `skill/captures/swd_stage_ack4spi2_100m_5ms_20260612_20260612_191934.sr`

- RX36 ACK+RDATA+parity:
  - Retested as data-phase-conditional; OpenOCD traffic did not benefit in this benchmark.
  - Unconditional RX36 had previously read DPIDR but broke later AP/DP transactions, likely due extra clocks on non-data-phase WAIT/FAULT cases.

## Final measured results

GPIO marker/toggle baseline:
- Direct GPIO32/GPIO48 toggle command measured at 100 MHz LA sampling.
- Median high 250 ns, median low 250 ns, period 500 ns, about 2.0 MHz.
- Evidence:
  - `skill/captures/gpio48_32_toggle_bench_100m_20260612_20260612_184304.sr`
  - `skill/captures/gpio48_32_toggle_bench_100m_20260612_20260612_184304.dsl`

10 MHz adapter clock, 64 KB AXI SRAM at `0x24000000`:
- OpenOCD: PASS, DPIDR `0x6ba02477`
- Write: 0.191 MB/s
- Read: 0.197 MB/s
- Median `SWD_Transfer()` envelope: 18.585 us
- Request/data SPI phases: 10 MHz
- GPIO turnaround/ACK phase: median period about 800 ns
- Evidence:
  - `skill/captures/swd_stage_final10m_100m_5ms_20260612_20260612_192123.sr`
  - `skill/captures/swd_stage_final10m_100m_5ms_20260612_20260612_192123.dsl`

Highest stable adapter clock found in this pass:
- 26 MHz PASS: write 0.223 MB/s, read 0.228 MB/s
- 28 MHz FAIL
- 30 MHz FAIL
- 32 MHz FAIL
- 40 MHz FAIL
- 80 MHz FAIL, DPIDR sampled incorrectly as `0x590123df`

26 MHz LA evidence:
- OpenOCD: PASS, DPIDR `0x6ba02477`
- Median `SWD_Transfer()` envelope in 500 MHz capture: 17.118 us
- SPI request/data phase median period: about 38 ns
- GPIO turnaround/ACK remains the dominant non-SPI phase
- Evidence:
  - `skill/captures/swd_stage_final26m_500m_2ms_20260612_20260612_192221.sr`
  - `skill/captures/swd_stage_final26m_500m_2ms_20260612_20260612_192221.dsl`

## Conclusion

The single-transfer time was not reduced by 50% in this pass. LA evidence shows the remaining bottleneck is no longer the 32-bit data phase, which runs at the requested SPI clock. The dominant costs are:
- independent GP-SPI transaction start/wait and route switching, roughly 1.1-1.9 us per sub-stage;
- GPIO turnaround/ACK/parity phases, about 0.8 us per clock at 10 MHz setting;
- OpenOCD/CMSIS-DAP traffic still contains many short transfers and inter-transfer gaps.

The attempted SPI2 ACK4 path proves the ACK clock can be made fast, but one extra GP-SPI transaction costs more than the GPIO ACK clocks it replaces. A real 2x improvement likely needs a fused request/turnaround/ACK/data transaction that preserves correct SWDIO OE and bit order, or a different low-level peripheral path that can switch output/input without an extra SPI transaction.
