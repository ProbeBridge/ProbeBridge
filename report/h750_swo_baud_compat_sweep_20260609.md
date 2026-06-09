# H750 SWO Baud Compatibility Sweep - 2026-06-09

## Scope

- Target: STM32H750 SWO on PB3, connected to ESP32-P4 GPIO53 / LA CH10.
- Probe firmware: HB Probe Basic CMSIS-DAP v2 SWO UART path.
- Test method: P4 SWO capture is armed first, H750 is configured through SWD, LA is armed, then SWD writes a RAM flag to start/stop the H750 SWO stream.
- LA channels saved for manual review: CH8 SWDIO, CH9 SWCLK, CH10 SWO, CH11 NRST.
- Logic threshold: 0.9 V, samplerate: 100 MHz.

## Firmware Changes

- H750 test firmware now exposes SWD-writable RAM controls:
  - `hbtest_swo_stream_enable`
  - `hbtest_swo_stream_bytes_per_service`
  - `hbtest_uart_stream_enable`
- H750 SWO test output is disabled by default and enabled only during the measured window.
- H750 ITM stimulus writes use 8-bit writes and check stimulus-port ready before writing.
- P4 RMT is currently diagnostic only; SWO payload still uses the P4 UART driver receive path.

## Baud Compatibility Rule

- H750 actual baud is calculated from `480 MHz / (SWO_CODR + 1)`.
- P4 actual baud is read back from `uart_get_baudrate()` through the SWO extended debug status.
- Pass criteria:
  - H750 actual-vs-request error <= 3%.
  - P4 actual-vs-H750 actual error <= 2%.
  - P4 UART overflow/frame/parity errors are zero.
  - LA waveform exists and CH10 median bit width matches the configured line rate.

## Results

| Requested baud | H750 actual | P4 actual | H750 req err % | P4 match err % | Raw MB/s | P4 overflow | LA median baud | Result |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 115200 | 115218.435 | 115221 | 0.0160 | 0.0022 | 0.0116 | 0 | 115074.799 | PASS |
| 230400 | 230436.870 | 230464 | 0.0160 | 0.0118 | 0.0231 | 0 | 230414.747 | PASS |
| 460800 | 461095.101 | 461095 | 0.0640 | 0.0000 | 0.0468 | 0 | 460829.493 | PASS |
| 921600 | 923076.923 | 923520 | 0.1603 | 0.0480 | 0.0967 | 0 | 917431.193 | PASS |
| 1000000 | 1000000.000 | 1000000 | 0.0000 | 0.0000 | 0.1052 | 0 | 1000000.000 | PASS |
| 1500000 | 1500000.000 | 1500586 | 0.0000 | 0.0391 | 0.1631 | 0 | 1492537.313 | PASS |
| 2000000 | 2000000.000 | 2000000 | 0.0000 | 0.0000 | 0.2125 | 0 | 2000000.000 | PASS |
| 2500000 | 2500000.000 | 2500000 | 0.0000 | 0.0000 | 0.2562 | 0 | 2500000.000 | PASS |
| 3000000 | 3000000.000 | 3004694 | 0.0000 | 0.1565 | 0.3081 | 0 | 2941176.471 | PASS |
| 3500000 | 3503649.635 | 3506849 | 0.1043 | 0.0913 | 0.3626 | 0 | 3448275.862 | PASS |
| 4000000 | 4000000.000 | 4000000 | 0.0000 | 0.0000 | 0.0467 | 7 | 4000000.000 | FAIL |
| 4500000 | 4528301.887 | 4539007 | 0.6289 | 0.2364 | 0.4657 | 0 | 4545454.545 | PASS |
| 5000000 | 5000000.000 | 5000000 | 0.0000 | 0.0000 | 0.5088 | 0 | 5000000.000 | PASS |

## Waveform Files

- Final combined result JSON: `skill/swo_baud_compat_sweep_combined_results.json`
- Final summary JSON: `skill/swo_baud_compat_combined_wave_summary.json`
- Waveform directory: `capture/h750_swo/`
- Final waveform set:
  - `swo_rate_115200_20260609_133421.sr` / `.dsl`
  - `swo_rate_230400_20260609_133425.sr` / `.dsl`
  - `swo_rate_460800_20260609_133429.sr` / `.dsl`
  - `swo_rate_921600_20260609_133433.sr` / `.dsl`
  - `swo_rate_1000000_20260609_133436.sr` / `.dsl`
  - `swo_rate_1500000_20260609_133439.sr` / `.dsl`
  - `swo_rate_2000000_20260609_133616.sr` / `.dsl`
  - `swo_rate_2500000_20260609_133458.sr` / `.dsl`
  - `swo_rate_3000000_20260609_133501.sr` / `.dsl`
  - `swo_rate_3500000_20260609_133504.sr` / `.dsl`
  - `swo_rate_4000000_20260609_133507.sr` / `.dsl`
  - `swo_rate_4500000_20260609_133510.sr` / `.dsl`
  - `swo_rate_5000000_20260609_133513.sr` / `.dsl`

## Conclusion

- Supported SWO rates in this run: 115200, 230400, 460800, 921600, 1M, 1.5M, 2M, 2.5M, 3M, 3.5M, 4.528M actual from 4.5M request, and 5M.
- Maximum passing SWO line rate: 5 Mbps.
- Maximum observed raw SWO_Data throughput: about 0.51 MB/s at 5 Mbps. This is near the 8N1 UART raw byte ceiling and includes OpenOCD sleep-window timing error.
- 4 Mbps is not accepted despite exact baud match: LA confirms the line rate is correct, but P4 UART reports FIFO overflow and the captured byte count collapses.
