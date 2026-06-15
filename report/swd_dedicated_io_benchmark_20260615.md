# SWD Dedicated IO Raw Benchmark - 2026-06-15

## Objective

Measure the raw ESP32-P4 dedicated GPIO read/write ceiling before doing more SWD fast-path tuning. The target model was:

- SWCLK rising: 1 CPU tick
- SWCLK falling: 1 CPU tick
- SWDIO sample: 2 CPU ticks
- Expected read ceiling at 360 MHz CPU: about 90 MHz

## Firmware Changes

- Added EP0 vendor request `HBPROBE_REQ_DEDIC_IO_BENCH` (`0x18`).
- Added packed result struct `hbprobe_dedic_io_bench_info_t`.
- Added IRAM benchmark path `hbprobe_dedic_io_bench_run()`.
- The benchmark forces dedicated IO mode, toggles GPIO48 as a marker around the hot loop, disables global interrupt delivery while measuring, and uses the CPU cycle CSR as the timer.
- The hot loops use direct dedicated GPIO CSRs:
  - output CSR: `0x805`
  - input CSR: `0x804`
  - examples: `csrci 0x805, 1`, `csrsi 0x805, 1`, `csrr 0x804`

## Host Tools

- `skill/dedicated_io_benchmark.py`
  - Sends EP0 request `0x18`.
  - Runs one mode or all benchmark modes.
  - Saves JSON output.
- `skill/capture_dedicated_io_benchmark.py`
  - Arms Kingst/sigrok capture.
  - Runs the benchmark.
  - Converts `.sr` to DSView `.dsl`.

## Build and Flash

- `idf.py build`: passed.
- Flashed to COM23 successfully.
- Existing PSRAM benchmark warning remains because that feature is currently disabled; PSRAM benchmark implementation was not modified.

## Firmware Benchmark Results

Command:

```text
python skill\dedicated_io_benchmark.py --mode all --iterations 4096 --json-out skill\dedicated_io_benchmark_20260615.json
```

CPU clock reported by firmware: 360 MHz.

| Mode | Hot-path operation | Bits | Cycles/bit | Equivalent SWCLK |
| --- | --- | ---: | ---: | ---: |
| `toggle-setclr` | `csrci` low + `csrsi` high | 131072 | 10.246 | 35.132 MHz |
| `toggle-writeall` | `csrwi` low + `csrwi` high | 131072 | 12.224 | 29.448 MHz |
| `read-setclr` | low + read + high | 131072 | 18.422 | 19.541 MHz |
| `read-writeall` | write low + read + write high | 131072 | 18.409 | 19.554 MHz |
| `write-writeall` | arbitrary data write + clock | 131072 | 15.735 | 22.877 MHz |
| `write-setclr-track` | tracked SWDIO set/clear + clock | 131072 | 22.167 | 16.240 MHz |

All modes returned:

- `status = 0`
- `dedicated_init_err = 0`
- `dedicated_out_mask = 7`
- `dedicated_in_mask = 7`

## Disassembly Check

The mode 0 hot loop compiled as the intended direct CSR sequence. The inner body is 32 repeated clock cycles:

```text
csrci 0x805, 1
csrsi 0x805, 1
...
```

After the 32 unrolled clocks there are only loop-control instructions. Therefore the measured 10.246 cycles/bit for the fastest toggle mode is not explained by C loop overhead. The practical limit appears to be serialized dedicated GPIO CSR access latency on this ESP32-P4 path.

This invalidates the 90 MHz assumption for a CPU-driven dedicated GPIO SWD read loop on the current silicon/IDF path. That model assumes effectively single-cycle GPIO CSR operations; the measured raw operation cost is much higher.

## LA Capture

Capture command used the Kingst LA at 500 MS/s, 0.9 V threshold, all 16 channels:

```text
python skill\capture_dedicated_io_benchmark.py --mode toggle-setclr --iterations 4096 --channels CH0,CH1,CH2,CH3,CH4,CH5,CH6,CH7,CH8,CH9,CH10,CH11,CH12,CH13,CH14,CH15 --trigger none --samplerate 500MHz --samples 50000000 --threshold 0.9-0.9 --arm-delay 0.02 --capture-timeout 25 --name dedic_toggle_setclr_allch_4096_500m
```

Saved files:

- `skill/captures/dedic_toggle_setclr_allch_4096_500m_20260615_115029.sr`
- `skill/captures/dedic_toggle_setclr_allch_4096_500m_20260615_115029.dsl`
- `skill/captures/dedic_toggle_setclr_allch_4096_500m_20260615_115029.edges.txt`
- `skill/captures/dedic_toggle_setclr_allch_4096_500m_20260615_115029.bench.json`

Edge count result:

```text
CH0 bit=0 edges=2 rising=1 falling=1
CH1..CH15 edges=0
```

Interpretation:

- GPIO48 marker was captured, so the benchmark window was present in the LA capture.
- SWCLK was not visible on CH0..CH15 in this capture.
- This capture cannot be used as SWCLK timing proof. It indicates a physical LA channel mapping / probe connection / pin routing mismatch to resolve before trusting waveform evidence for this raw benchmark.

## Conclusion

Measured raw dedicated IO ceiling:

- Best clock-only toggle: about 35.1 to 35.4 MHz.
- Best read-style loop: about 19.5 MHz.
- Best arbitrary write-style loop: about 22.9 MHz.

The current observed SWD 32-bit data phase around 7.8 MHz is still slower than the raw dedicated IO read/write loops, so there is still software headroom. The likely realistic CPU-driven dedicated IO target is in the 15 to 20 MHz range for SWD read phases after hand-written fast paths, not 90 MHz.

## Next Steps

1. Fix LA channel mapping for SWCLK/SWDIO and repeat the same raw benchmark capture with visible SWCLK.
2. Move SWD read-data and write-data phases to dedicated zero-delay asm paths matching the raw benchmark style.
3. Compute read parity after the 32-bit read using a CPU parity/popcount operation instead of per-bit parity work in the sampling loop.
4. Keep SPI mode as a separate selectable path; do not replace the dedicated GPIO baseline until both modes have waveform-backed evidence.
