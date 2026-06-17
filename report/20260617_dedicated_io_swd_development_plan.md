# Dedicated IO SWD Development Plan - 2026-06-17

## Objective

Continue development from current `main` after archiving the full-SPI SWD work on branch `full-spi-swd-20260617`.

The active direction is dedicated IO SWD. Full-SPI SWD is not the default path because high-frequency full-SPI SWD reduces setup/hold margin and previous captures showed decode failures even when some transactions appeared to pass.

## Evidence Baseline

- Raw dedicated GPIO benchmark: `report/dedic_gpio_throughput_verification_20260615.md`
  - Fastest GPIO side-effect output paths measured about `10.125 cycles/period`, or about `35.5 MHz` square wave at 360 MHz CPU.
  - One-bit paths are layout-sensitive and often around `12.1 cycles/period`, or about `29.6 MHz`.
  - This proves the dedicated GPIO output path is not limited to 10 MHz, but it does not prove complete SWD transfers can run at 30 MHz.
- Complete SWD timing report: `report/swd_timing_optimization_20260615.md`
  - Stable verified baseline is adapter speed `10000 kHz`.
  - LA burst median was about `9.26 MHz`.
  - SWD decoder reported OK packets, including DPIDR `0x6ba02477`.
  - RAM benchmark at `0x24000000`, length `0x80000`, passed but throughput was only about `0.69 MB/s`.

## Gated Task Plan

Each task must produce a report and a local git commit. Do not continue to the next task until the user confirms.

### Task 1 - Reconfirm Current Main Dedicated SWD 10 MHz Baseline

Actions:
- Build and flash current `main` to ESP32-P4 on `COM23`.
- Run a short OpenOCD H750 RAM read/write benchmark at `10000 kHz`.
- Capture SWD waveforms with Kingst LA:
  - CH8 = SWDIO
  - CH9 = SWCLK
  - CH11 = NRST
  - Sample rate around 8x SWCLK, starting with `80 MHz`.
  - Threshold `1.4-1.4`, because prior 3.3 V SWCLK edges did not always cross higher thresholds reliably.
- Decode SWD and run edge/timing analysis.

Acceptance:
- OpenOCD reads DPIDR `0x6ba02477`.
- RAM write/read/verify passes for the short test.
- SWD decoder sees valid OK transfers and no systematic ACK/parity failures.
- Edge analysis shows actual SWCLK burst frequency close to the requested 10 MHz setting.

Stop condition:
- Write `report/20260617_dedicated_io_swd_task1_baseline.md`.
- Commit the report and selected evidence files.
- Wait for user confirmation before Task 2.

### Task 2 - Add/Verify Per-Transfer Dedicated SWD Benchmark Access

Actions:
- Use the existing vendor command path if sufficient; otherwise add the smallest missing host script/API glue.
- Measure per-transfer cycle buckets:
  - request
  - turnaround
  - ACK read/decode
  - read data
  - read parity
  - write data
  - write parity
  - idle
- Confirm the benchmark path uses dedicated IO mode and does not silently fall back to normal GPIO.

Acceptance:
- Host script can trigger repeatable DP IDCODE read and ABORT write benchmark runs.
- Results include min/median/max cycles per phase and ACK counts.
- LA capture agrees with the firmware cycle buckets at phase boundaries.

Stop condition:
- Write report, commit, wait for confirmation.

### Task 3 - Dedicated SWD Frequency Sweep

Actions:
- Sweep dedicated IO SWD settings: `10, 12, 15, 18, 20, 24 MHz`.
- At each point run OpenOCD DPIDR plus short RAM benchmark.
- Capture representative waveforms and decode.

Acceptance:
- A frequency is considered valid only if OpenOCD passes, decoder passes, and measured SWCLK burst frequency is close to requested.
- Do not count captures with SWD decode errors as pass.

Stop condition:
- Write report, commit, wait for confirmation.

### Task 4 - Per-Phase Duty And Delay Calibration

Actions:
- Tune request/write/read/clock-cycle paths separately.
- Do not infer all phase timing from line reset.
- Prioritize SWD transfer ACK/data phases over SWJ line reset.

Acceptance:
- 50% duty is approached where compatible with SWD timing.
- Setup/hold margin is validated by decode plus edge timing, not only by OpenOCD success.

Stop condition:
- Write report, commit, wait for confirmation.

### Task 5 - Throughput And Queueing

Actions:
- Profile RAM read/write throughput after line timing is stable.
- Compare OpenOCD transfer granularity, DAP packet size, and DAPLink multi-queue behavior against `G:\daplink_hs\daplink`.
- Only then change queueing/USB paths.

Acceptance:
- Throughput changes are linked to measured SWD line timing, DAP command counts, and USB packet behavior.
- No regression to standard CMSIS-DAP compatibility.

Stop condition:
- Write report, commit, wait for confirmation.

## Notes

- H750 target clock must be initialized to 480 MHz before high-speed SWD throughput conclusions.
- P4 CPU is expected to run at 360 MHz.
- Full-SPI SWD artifacts remain on the archive branch and should not be mixed into the default DAPLink-compatible path without a fresh decode-proven reason.
