# 2026-06-11 SWD Mixed SPI Timing Report

## Goal

Test a mixed SWD implementation on ESP32-P4 HB probe:

- Use GP-SPI3 for deterministic SWD output phases.
- Keep turnaround, ACK, read-data, and idle cycles on GPIO bitbang.
- Keep GPIO bitbang hot path in internal RAM.
- Verify functionality and compare throughput against the current direct-GPIO path.

## Implementation

Changed files:

- `code/hbprobe/main/cmsis_dap/SW_DP.c`
  - `SWD_TransferFast/Slow` now attempts SPI output for:
    - 8-bit SWD request packet.
    - 33-bit SWD write data plus parity.
  - Turnaround, ACK, read data, WAIT/FAULT recovery, and idle cycles remain GPIO bitbang.
  - If SPI accelerator is disabled or any SPI output call fails, the original GPIO bitbang code path is used.

- `code/hbprobe/main/hbprobe_dap.c`
  - Added packet packers for SWD request and write-data phases.
  - Replaced per-transfer GPIO restore calls with direct GPIO matrix/output-enable register writes.

- `code/hbprobe/main/hbprobe_dap.h`
  - Added prototypes for the SWD request/write-data SPI helpers.

The SPI accelerator remains controlled by the existing vendor path used by the benchmark script. The default non-SPI path remains available and was tested after the change.

## Build And Flash

Command:

```text
cmd /c "G:\esp32-s3\esp-idf\export.bat >nul && idf.py -C code\hbprobe -p COM23 build flash"
```

Result:

- Build passed.
- Flash to ESP32-P4 on COM23 passed.
- Image size: `0x95fe0`, app partition free space: `0x6a020`.

## Benchmark Setup

Target:

- STM32H750 over CMSIS-DAP v2 bulk SWD.
- SRAM benchmark at `0x24000000`.
- Size: 64 KiB.
- OpenOCD: `G:\daplink_hs\openocd-hb\install\bin\openocd.exe`.
- Interface config: `interface/daplink-bulk.cfg`.
- Requested adapter clock: 12 MHz.

## Results

| Firmware mode | Extra detail | Write MB/s | Read MB/s | Verify |
| --- | --- | ---: | ---: | --- |
| GPIO bitbang | SPI accel off, after fast GPIO restore change | 0.0998 | 0.0990 | OK |
| Mixed SPI | SPI accel on, 80 MHz SPI, before direct matrix restore | 0.0605 | 0.0636 | OK |
| Mixed SPI | SPI accel on, 80 MHz SPI, after direct matrix restore | 0.0745 | 0.0708 | OK |

Stored result files:

- `skill/swd_spi_mixed_off_64k.json`
- `skill/swd_spi_mixed_on_64k.json`
- `skill/swd_spi_mixed_fastrestore_off_64k.json`
- `skill/swd_spi_mixed_fastrestore_on_64k.json`

## Conclusion

The mixed SPI path is functional and verifies correctly, but it is slower than the direct-GPIO bitbang path.

The direct GPIO matrix restore reduced part of the fixed overhead, improving mixed SPI write speed from 0.0605 MB/s to 0.0745 MB/s. However, each SWD transfer still performs very short `spi_device_polling_transmit()` calls and switches the GPIO matrix between SPI and GPIO. That fixed driver/matrix overhead is larger than the time saved by clocking the 8-bit request and 33-bit write-data phases at 80 MHz.

Current best path:

- Keep default SWD on direct GPIO bitbang.
- Keep the mixed SPI path as an experimental vendor-enabled mode only.

Recommended next implementation step:

1. Do not call ESP-IDF SPI master driver per SWD phase.
2. Implement a register-level SPI path that keeps GP-SPI configured and minimizes GPIO matrix changes.
3. Prefer batching a whole SWD transfer, including request, turnaround clocks, ACK sample clocks, data clocks, and final turnaround, then only use GPIO direction changes where required by SWDIO ownership.
4. If the SPI register path still cannot reduce fixed overhead enough, continue optimizing the current IRAM GPIO bitbang path because it is currently faster and simpler.

