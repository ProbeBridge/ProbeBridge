# SWD DAP Marker Gap Capture - 2026-06-17

## Goal

Confirm with logic-analyzer evidence whether the observed 100-145 us idle gaps are:

- between adjacent low-level `SWD_Transfer()` calls, or
- between higher-level `DAP_SWD_Transfer()` / `DAP_SWD_TransferBlock()` command windows.

## Firmware Instrumentation

Pins:

- CH3 / GPIO32: high during one low-level `SWD_Transfer()` call.
- CH4 / GPIO33: high during one `DAP_SWD_Transfer()` or `DAP_SWD_TransferBlock()` command.
- CH8 / GPIO8: SWDIO.
- CH9 / GPIO7: SWCLK.

Implementation:

- `PIN_SWD_STAGE_GPIO` moved from GPIO48 to GPIO33 for this capture.
- `HBPROBE_DAP_LA_MARKERS=1` enables DAP-layer markers.
- Marker output is gated by `hbprobe_profile_current_sampled()`, so the benchmark must enable `--profile-div 1` for continuous marker coverage.

## Capture

Command:

```powershell
python skill\capture_h750_swd.py --name swd_dap_marker_gap_10m_4k --output-dir skill\captures --samplerate 100MHz --samples 10000000 --threshold 1.4-1.4 --channels CH3,CH4,CH8,CH9 --trigger CH9=f --arm-delay 1.0 --capture-timeout 60 --stimulus "python skill\benchmark_swd_spi_openocd.py --io-mode dedicated --adapter-khz 10000 --size 4096 --profile-div 1 --timeout 30 --out skill\swd_spi_rw_benchmark\marker_gap_4k_capture4.json --work-dir skill\swd_spi_rw_benchmark\marker_gap_4k_capture4"
```

Outputs:

- `skill/captures/swd_dap_marker_gap_10m_4k_20260617_111333.sr`
- `skill/captures/swd_dap_marker_gap_10m_4k_20260617_111333.dsl`
- `skill/captures/swd_dap_marker_gap_10m_4k_20260617_111333.swd.txt`
- `skill/captures/swd_dap_marker_gap_10m_4k_20260617_111333.marker.txt`
- `skill/captures/swd_dap_marker_gap_10m_4k_20260617_111333.marker.csv`

The `.dsl` file was generated with the SWD decoder preset embedded.

## LA Marker Results

Analyzer command:

```powershell
python skill\analyze_swd_stages.py skill\captures\swd_dap_marker_gap_10m_4k_20260617_111333.sr --transfer CH4 --stage CH3 --swclk CH9 --limit 64 --txt skill\captures\swd_dap_marker_gap_10m_4k_20260617_111333.marker.txt --csv skill\captures\swd_dap_marker_gap_10m_4k_20260617_111333.marker.csv
```

Summary:

| Measurement | n | min | median | max |
| --- | ---: | ---: | ---: | ---: |
| CH4 high, DAP SWD command width | 115 | 7.95 us | 24.03 us | 1.287 ms |
| CH4 low, gap between DAP SWD commands | 114 | 78.42 us | 129.88 us | 77.706 ms |
| CH3 high, low-level SWD_Transfer width | 726 | 1.77 us | 5.05 us | 16.43 us |
| CH3 low, gap between low-level SWD_Transfer calls | 725 | 0.65 us | 0.80 us | 77.707 ms |

Within the first 64 DAP SWD command windows:

| Measurement | n | min | median | max |
| --- | ---: | ---: | ---: | ---: |
| command width | 64 | 8.17 us | 24.13 us | 78.86 us |
| command-to-command gap | 64 | 78.42 us | 128.91 us | 1.338 ms |
| low-level transfer count per command | 64 | 1 | 4 | 14 |

Examples:

- `transfer[2]`: CH4 width 33.71 us, 5 low-level SWD transfers, CH3 internal next gaps around 1.05-1.17 us.
- `transfer[7]`: CH4 width 42.39 us, 7 low-level SWD transfers, CH3 internal next gaps around 0.99-1.13 us.
- `transfer[11]`: CH4 width 78.86 us, 14 low-level SWD transfers, CH3 internal next gaps around 0.95-1.10 us.

## EP0 Profile Cross-Check

Benchmark:

- `skill/swd_spi_rw_benchmark/marker_gap_4k_capture4.json`
- RAM verify: pass
- Write: 0.3376 MB/s
- Read: 0.5738 MB/s
- Queue execute count: 155
- Queue max used: 2

Profile summary:

| Field | Cycles | Time at 360 MHz |
| --- | ---: | ---: |
| packet_inter avg | 237410 | 659.5 us |
| packet_exec avg | 46420 | 128.9 us |
| dap_cmd avg | 46514 | 129.2 us |
| swd_xfer avg | 1967 | 5.46 us |
| swd_gap avg | 168 | 0.47 us |

Note: `packet_inter_max_cycles` in this run wrapped the 32-bit cycle counter and is not used for conclusions.

## Conclusion

The 100-145 us idle gap is the gap between `DAP_SWD_Transfer()` / `DAP_SWD_TransferBlock()` command windows, not the normal gap between adjacent low-level `SWD_Transfer()` calls.

Evidence:

- LA CH4 command gap median is 128.91 us.
- LA CH3 low-level transfer gap median is 0.80 us.
- EP0 cycle profile independently reports low-level `swd_gap_avg` about 0.47 us.
- SWD decode succeeded in DSView/sigrok for the captured stream, so the marker interpretation is aligned with real SWD traffic.

## Next Step

Investigate why OpenOCD/DAP command windows are separated by about 100-145 us:

1. Add/derive a CMSIS-DAP command histogram:
   - `DAP_Transfer`
   - `DAP_TransferBlock`
   - `DAP_ExecuteCommands`
   - transfer count per command
2. Check whether OpenOCD is already using `DAP_TransferBlock` for RAM read/write, and whether command sizes are limited by packet size, OpenOCD adapter code, or firmware response handling.
3. Optimize batching/multi-queue before more SWCLK waveform tuning, because the external bottleneck is command granularity, not the low-level dedicated IO gap.
