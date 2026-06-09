# H750 Flash Loader Benchmark

Date: 2026-06-09

## Scope

Benchmark OpenOCD built-in flash-loader paths through HBProbe CMSIS-DAP v2:

- internal flash via `stm32h7x` driver
- external QSPI flash via `stmqspi` driver

All measurements were run through the HBProbe `VID:PID 0D28:0205` bulk CMSIS-DAP path.

## Tooling

- Benchmark script: `skill/benchmark_h750_flash_openocd.py`
- OpenOCD target config:
  - internal flash: `interface/cmsis-dap.cfg` + `target/stm32h7x.cfg`
  - external flash: `skill/h750_qspi_openocd.cfg`

The script does:

1. backup
2. erase + write
3. verify
4. readback
5. restore

It retries transient `cannot read IDR` connection failures up to 3 times.

## Internal Flash Result

Successful full-bank benchmark using a `128 KB` test image at `0x08000000`.

- backup: pass, `3.204 s`
- erase + write: pass, `4.110 s`
- verify: pass, `0.388 s`
- readback: pass, `3.192 s`
- restore original contents: pass, `4.009 s`

Effective throughput:

- program path: `0.0319 MB/s`
- readback path: `0.0411 MB/s`

Notes:

- OpenOCD detected the device correctly as `STM32H74x/75x`.
- OpenOCD reported `flash size probed value 128k` and `single bank`.
- The target contents were restored after the benchmark from the captured backup.

## External QSPI Result

External QSPI benchmark did not start successfully.

- backup from `0x90000000`: fail
- erase + write via `flash write_image erase`: fail
- verify: fail
- readback: fail

Blocking error from OpenOCD:

- `Error: No QSPI, no OCTOSPI at 0x52005000`

Observed behavior:

- SWD attach to H750 succeeds.
- Internal flash driver works in the same session.
- Access to `0x90000000` memory-mapped region fails.
- `stmqspi` initialization aborts before any external flash transaction is executed.
- Confirmed QSPI wiring for the attached board is:
  - `CLK = PB2`
  - `NCS = PB6`
  - `IO0 = PD11`
  - `IO1 = PD12`
  - `IO2 = PE2`
  - `IO3 = PD13`
- Re-tested after forcing the confirmed `PD12` IO1 pin assignment in `skill/h750_qspi_openocd.cfg`; the same OpenOCD error remained unchanged.

## Interpretation

The internal flash benchmark is valid and confirms that OpenOCD's built-in H750 flash-loader path can be measured through HBProbe.

The external QSPI benchmark is currently blocked before flash I/O. The failure is not a data mismatch or flash-chip timeout; it is an OpenOCD-side controller bring-up problem.

Likely next checks:

- confirm whether the OpenOCD `stmqspi` driver in this build fully supports STM32H750 QUADSPI
- compare the driver's expected controller-detection sequence against the H750 QUADSPI register state after reset
- if needed, use target firmware to initialize QUADSPI first and then benchmark memory-mapped readback separately from `stmqspi`

## Files

- Results JSON: `skill/h750_flash_benchmark_results_retry.json`
- Benchmark script: `skill/benchmark_h750_flash_openocd.py`
- QSPI OpenOCD config: `skill/h750_qspi_openocd.cfg`
