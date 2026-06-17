# SWD Transfer Gap Profile - 2026-06-17

## Goal

Answer whether the roughly 100 us gap seen on SWCLK is the interval between `DAP_SWD_Transfer()` calling `SWD_Transfer()` repeatedly, or a higher-level USB/DAP/OpenOCD packet gap.

## Implementation

- Added lightweight DAP profile summary storage in RAM.
- Added EP0 vendor read request `HBPROBE_REQ_GET_DAP_PROFILE_STATUS` (`0x1A`) so timing summary can be read without opening COM23.
- Kept UART text profile disabled by default for summary measurements. `text_enabled=0` in the result means no UART text formatting/logging overhead was active.
- Wrapped CMSIS-DAP `SWD_Transfer()` calls only when the current DAP packet is sampled.
- Added `dedicated` mode to `skill/benchmark_swd_spi_openocd.py` so benchmark runs do not accidentally switch to SPI-assisted mode.

Timing source: ESP32-P4 CPU cycle counter, `CPU_CLOCK=360000000`.

## Verification Commands

Build:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py -C code\hbprobe build
```

Flash:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py -C code\hbprobe -p COM23 flash
```

4KB profile:

```powershell
python skill\benchmark_swd_spi_openocd.py --io-mode dedicated --adapter-khz 10000 --size 4096 --profile-div 1 --timeout 30 --out skill\swd_spi_rw_benchmark\dedicated_gap_profile_4k_summary_only.json --work-dir skill\swd_spi_rw_benchmark\dedicated_gap_profile_4k_summary_only
```

64KB profile:

```powershell
python skill\benchmark_swd_spi_openocd.py --io-mode dedicated --adapter-khz 10000 --size 65536 --profile-div 16 --timeout 60 --out skill\swd_spi_rw_benchmark\dedicated_gap_profile_64k_div16.json --work-dir skill\swd_spi_rw_benchmark\dedicated_gap_profile_64k_div16
```

## Results

### 4KB, sample every packet

- RAM verify: pass
- Write: 0.5185 MB/s
- Read: 0.6346 MB/s
- Queue execute count: 155
- Queue max used: 2
- `text_enabled=0`, `drop_count=0`

| Field | Cycles | Time |
| --- | ---: | ---: |
| packet_inter min/avg/max | 710 / 227313 / 27523837 | 1.97 us / 631.43 us / 76.46 ms |
| packet_exec min/avg/max | 4916 / 44866 / 459747 | 13.66 us / 124.63 us / 1.28 ms |
| dap_cmd min/avg/max | 2722 / 42113 / 453275 | 7.56 us / 116.98 us / 1.26 ms |
| swd_xfer min/avg/max | 546 / 1754 / 7056 | 1.52 us / 4.87 us / 19.60 us |
| swd_gap min/avg/max | 135 / 171 / 5492 | 0.38 us / 0.48 us / 15.26 us |

### 64KB, sample every 16 packets

- RAM verify: pass
- Write: 0.6707 MB/s
- Read: 0.7065 MB/s
- Queue execute count: 426
- Queue max used: 3
- `text_enabled=0`, `drop_count=0`

| Field | Cycles | Time |
| --- | ---: | ---: |
| packet_inter min/avg/max | 928 / 92187 / 27141797 | 2.58 us / 256.08 us / 75.39 ms |
| packet_exec min/avg/max | 5026 / 151238 / 423717 | 13.96 us / 420.11 us / 1.18 ms |
| dap_cmd min/avg/max | 2778 / 160042 / 256368 | 7.72 us / 444.56 us / 712.13 us |
| swd_xfer min/avg/max | 593 / 1789 / 7486 | 1.65 us / 4.97 us / 20.79 us |
| swd_gap min/avg/max | 134 / 171 / 3863 | 0.37 us / 0.48 us / 10.73 us |

## Conclusion

The roughly 100 us gap is not the normal interval between adjacent `SWD_Transfer()` calls inside `DAP_SWD_Transfer()`.

Evidence:

- Adjacent sampled `SWD_Transfer()` gaps are about 0.48 us average in both tests.
- `DAP` command execution and USB/DAP packet spacing are in the 100 us to several hundred us range.
- Queue depth stayed shallow (`max_used=2..3`), which means the host/OpenOCD stream is not keeping a deep CMSIS-DAP response queue full.

Current bottleneck is therefore more likely one or more of:

- OpenOCD emits many small CMSIS-DAP commands instead of large `DAP_TransferBlock`/batched transfers.
- USB bulk OUT/IN packet round-trip and host scheduling dominate between short commands.
- Current firmware executes each DAP command synchronously in the TinyUSB OUT callback, matching official DAPLink queue semantics but not hiding host command gaps.

## Next Steps

1. Use LA marker pins to measure external packet/command boundaries:
   - CH8 SWDIO, CH9 SWCLK.
   - Add marker on `DAP_ExecuteCommand` entry/exit.
   - Add marker on `DAP_SWD_Transfer` entry/exit.
   - Add marker on `SWD_Transfer` entry/exit only for sampled IDCODE or RAM read path.
2. Inspect OpenOCD CMSIS-DAP command composition:
   - Count `DAP_Transfer`, `DAP_TransferBlock`, and `DAP_ExecuteCommands` usage.
   - Confirm transfer count per command during RAM write/read.
3. Optimize batching before tuning SWCLK waveform further:
   - Prefer larger DAP transfer blocks from OpenOCD if possible.
   - If OpenOCD cannot batch enough, evaluate firmware-side command coalescing only if it remains CMSIS-DAP compatible.
4. Keep dedicated IO SWD as the baseline path; SPI assist stays lower priority unless it can beat dedicated IO after packet batching is improved.
