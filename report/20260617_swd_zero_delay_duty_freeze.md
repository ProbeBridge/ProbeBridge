# SWD zero-delay duty freeze - 2026-06-17

## Context

The goal of this subtask was to make the dedicated-IO SWD zero-delay waveform usable and reasonably symmetric. The larger goal remains H750 SWD throughput: CMSIS-DAP v2 multi-queue / batched transfers, the approximately 100 us gap between individual SWD transfers, and RAM/Flash programming benchmarks are higher priority than fine tuning SWCLK duty.

## Firmware changes

- `code/hbprobe/main/cmsis_dap/SW_DP.c`
  - Added a fixed 5-NOP low-half padding in zero-delay dedicated-IO SWD primitives.
  - Applied the same padding to write, clock-only, ACK/read-bit, and RX32 loops.
  - Reworked the 32-bit write-data hot loop so the next bit/next low state is prepared before raising SWCLK, reducing high-half work.
- `skill/analyze_swd_phase_timing.py`
  - Added phase-aware SWD timing analysis from `.sr` plus sigrok `.swd.txt`.
  - Reports request, ACK, read-data, write-data, reset, and enable timing separately.

## Evidence

Build and flash:

- `idf.py -C code\hbprobe build`: PASS
- `idf.py -C code\hbprobe -p COM23 flash`: PASS
- Final flashed binary size: `0x95ac0`, app partition free: `0x6a540`

Primary validation run:

- Command source: `skill\capture_h750_swd.py`
- Requested SWD clock: `10000 kHz`
- OpenOCD actual clock: `10000 kHz`
- DPIDR: `0x6ba02477`
- RAM test: `0x24000000`, length `0x1000`
- Verify: PASS
- Write: `0.609 MB/s`
- Read: `0.686 MB/s`

Artifacts:

- Capture: `skill\captures\swd_writeprecalc2_10m_500m_20260617_20260617_103822.sr`
- DSView file with SWD decoder: `skill\captures\swd_writeprecalc2_10m_500m_20260617_20260617_103822.dsl`
- Sigrok decode: `skill\captures\swd_writeprecalc2_10m_500m_20260617_20260617_103822.swd.txt`
- Phase CSV: `skill\captures\swd_writeprecalc2_10m_500m_20260617_20260617_103822.phase.csv`
- OpenOCD result: `skill\h750_ram_rw_10000k_writeprecalc2_20260617\result.json`

## Phase timing at 500 MHz LA sample rate

| Phase | Median period | Median freq | Median high | Median low | Median duty |
|---|---:|---:|---:|---:|---:|
| ACK OK | 80 ns | 12.500 MHz | 42 ns | 41 ns | 50.6% |
| ACK WAIT | 80 ns | 12.500 MHz | 42 ns | 40 ns | 51.2% |
| Read data | 120 ns | 8.333 MHz | 56 ns | 48 ns | 52.2% |
| Write data | 128 ns | 7.812 MHz | 82 ns | 42 ns | 62.9% |
| Read request | 94 ns | 10.638 MHz | 56 ns | 36 ns | 60.0% |
| RDBUFF request | 102 ns | 9.804 MHz | 60 ns | 36 ns | 57.9% |
| Write request | 152 ns | 6.579 MHz | 80 ns | 70 ns | 59.6% |

## Decision

Stop tuning SWCLK duty here. The currently flashed version is stable, decodes correctly, and passes a real OpenOCD RAM write/read/verify run at requested 10 MHz. Further waveform polishing is lower value because:

- Around 40% to 65% duty is acceptable for now if SWD decode and RAM verify stay stable.
- ESP32-P4 v3.2 and 400 MHz CPU will require retuning anyway.
- CMSIS-DAP v2 multi-queue / batched SWD transfer behavior will dominate final throughput.

## High-priority next steps

1. Compare current CMSIS-DAP command handling against official DAPLink v2 multi-queue behavior.
2. Measure the approximately 100 us gap between SWD transfers with LA markers and firmware timestamps.
3. Attribute that gap to one of: host/OpenOCD single command behavior, USB bulk packet cadence, CMSIS-DAP command queue handling, FreeRTOS/task dispatch, or firmware response packing.
4. Add instrumentation for queued transfer depth, USB bulk packet occupancy, and SWD transfer batching.
5. Benchmark single-transfer vs multi-queue RAM read/write on H750 at 10 MHz dedicated-IO SWD.
6. Then extend the same benchmark to internal flash and external QSPI flash programming/verify.
