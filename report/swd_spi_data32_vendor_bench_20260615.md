# SWD SPI-data32 Vendor Benchmark Report 2026-06-15

## Scope

This report covers the experimental SWD SPI-assist work done after the request to keep native DAPLink behavior clean.

Native CMSIS-DAP/DAPLink traffic is not switched to the experimental path by default. The new path is reachable through an additional vendor command only:

- Firmware mode: `HBPROBE_SWD_IO_SPI_DATA32` (`mode=6`)
- Vendor command: `ID_DAP_Vendor12` / `swd-bench-transfer-generic`
- Default probe mode remains `HBPROBE_SWD_IO_DEDICATED`

## Code Changes

- Added experimental `HBPROBE_SWD_IO_SPI_DATA32` mode.
- Added `ID_DAP_Vendor12` to benchmark the normal `SWD_Transfer()` implementation in any selected I/O mode.
- Added host tool command:
  - `python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic ...`
- Fixed host USB control packing for SWD mode/SPI clock values above 65535 kHz.
- Fixed generic benchmark initialization order:
  - set experimental mode first
  - then issue SWJ/SWD init
  - then run the benchmark
- The host generic benchmark now restores `HBPROBE_SWD_IO_DEDICATED` after the run by default. Use `--keep-mode` only when an experiment explicitly needs the selected mode to remain active.
- Added SWJ switch-to-SWD sequence in the host helper used by these tests.

## Build And Flash

- Build: passed
  - `idf.py -C code\hbprobe build`
- Flash: passed on `COM23`
  - `idf.py -C code\hbprobe -p COM23 flash`

## Native Path Verification

Default OpenOCD CMSIS-DAP path still connects after the experimental tests:

- Command:
  - `python skill\swd_openocd_stimulus.py --adapter-khz 10000 --log skill\captures\openocd_default_after_spi_data32_tests_10m_20260615.log`
- Result:
  - `SWD DPIDR 0x6ba02477`
  - STM32H750 target examination passed

This confirms the experimental path did not replace the normal DAPLink/OpenOCD path.

The final `swd-status` check after a `spi-data32` benchmark showed `io_mode=5` and `dedicated_enabled=1`, confirming the host tool restored the default dedicated mode.

## Vendor12 Benchmark Results

Request used for all rows: DP IDCODE read, `swd_request=0x02`.

| Mode | Clock | ACK OK | Last data | Avg cycles | Avg time |
|---|---:|---:|---:|---:|---:|
| GPIO | 10 MHz | 1000/1000 | `0x6ba02477` | 20666 | 57.4 us |
| SPI-data32 | 10 MHz | 1000/1000 | `0x6ba02477` | 12327 | 34.2 us |
| Dedicated | 10 MHz request | 1000/1000 | `0x6ba02477` | 1744 | 4.85 us |

The experimental SPI-data32 path reduces the single read-transfer time by about 40% versus pure GPIO in this vendor benchmark. It is still slower than the current dedicated GPIO path and is not ready to replace it.

Frequency sweep for SPI-data32:

| Clock | Result | Last data | Note |
|---:|---|---:|---|
| 10 MHz | PASS | `0x6ba02477` | stable |
| 12 MHz | PASS | `0x6ba02477` | stable |
| 16 MHz | PASS | `0x6ba02477` | stable |
| 20 MHz | PASS | `0x6ba02477` | stable |
| 24 MHz | PASS | `0x6ba02477` | stable |
| 30 MHz | FAIL | `0x6b800077` | ACK OK, data/parity error |
| 40 MHz | FAIL | `0xd74048ef` | ACK OK, data/parity error |
| 80 MHz | FAIL | `0x00000000` | mostly protocol ACK `0x07` |

## Waveform Evidence

Valid captures:

- 10 MHz SPI-data32 success:
  - `skill\captures\swd_spi_data32_vendor12_10m_success_20260615_163250.sr`
  - `skill\captures\swd_spi_data32_vendor12_10m_success_20260615_163250.dsl`
  - CH9 burst frequency: about 10 MHz
  - Vendor12 result: 1000/1000 ACK OK, DPIDR `0x6ba02477`

- 40 MHz SPI-data32 failure:
  - `skill\captures\swd_spi_data32_vendor12_40m_fail_20260615_163437.sr`
  - `skill\captures\swd_spi_data32_vendor12_40m_fail_20260615_163437.dsl`
  - CH9 burst frequency: about 40 MHz
  - Analyzer sees request/ACK activity, but firmware reports data/parity error

The existing SWD timing analyzer reports poor duty when it includes inter-burst idle-high gaps. Burst-internal clock rate is the useful metric for this SPI-data32 experiment.

## Current Root Cause Assessment

The earlier assumption that 40 MHz failed during connection is not precise for this vendor-mode test. At 30/40 MHz, ACK can still be OK, but the 32-bit data read/parity is wrong. At 80 MHz, the failure moves earlier and frequently corrupts the ACK/protocol phase.

Likely causes, ordered by evidence:

1. The current experiment uses one clock setting for every phase. Request, turnaround, ACK, and parity are not all suitable for 40/80 MHz.
2. The GP-SPI RX sample point/bit unpack path is only proven stable through 24 MHz on this board and wiring.
3. OpenOCD and CMSIS-DAP `DAP_SWJ_Clock` update the current SWD I/O clock, so tests that set SPI to 80 MHz and then let OpenOCD connect can silently overwrite the SPI clock back to adapter speed.
4. The GPIO/SPI routing switch still has avoidable overhead and should stay isolated until the data phase is independently stable.

## Next Steps

1. Keep `spi-data32` behind Vendor12 until it passes waveform and data checks at the intended rate.
2. Split the experiment into two clocks:
   - conservative request/turnaround/ACK/parity clock
   - high-speed 32-bit data SPI clock
3. Add phase markers around:
   - GPIO request end
   - SPI RX route enable
   - SPI RX start
   - SPI RX done
   - parity GPIO sample
4. Tune SPI RX mode/sample edge with waveform confirmation at 30/40 MHz before trying 80 MHz again.
5. Only after Vendor12 passes read/write data at high speed should the logic be considered for integration into the normal DAPLink SWD transfer path.
