# LA Direct-PSRAM Marker Waveform Profile, 2026-06-18

## Scope

This step added and verified an external trigger marker for the LA direct-PSRAM backend.

Markers:

| LA channel | GPIO | Meaning |
| --- | ---: | --- |
| CH0 | 26 | PARLIO partial callback active |
| CH1 | 27 | direct-PSRAM segment bookkeeping/counter update |
| CH2 | 32 | ISR auto-stop request latched |
| CH3 | 33 | direct-PSRAM stop body active |
| CH4 | 48 | debug-only LA start trigger/window |

GPIO48 is a debug-only trigger because it overlaps the default LA input table. Keeping this trigger enabled would corrupt LA9 in a real 16-channel capture.

## Fixes

- Added GPIO48 normal-GPIO trigger high before `parlio_rx_unit_receive()`.
- Cleared GPIO48 after the direct-PSRAM stop path completes.
- Fixed CH3 stop-body marker by writing it on the dedicated GPIO owner core with `esp_ipc_call_blocking()`.

Reason for the CH3 issue:

- `dedic_gpio_cpu_ll_write_mask()` writes through a CPU-local dedicated GPIO path.
- The direct-PSRAM marker bundle may be created on one CPU core, while the raw stop task can run on another.
- A stop-body marker write from the wrong core can be invisible externally.

## Build And Flash

```text
idf.py -C code\hbprobe build
result: OK
hbprobe.bin size: 0x9aeb0
app partition free: 0x65150 bytes, 39%

idf.py -C code\hbprobe -p COM23 flash
result: OK
```

## Capture

Used the already validated capture script:

```text
python skill\capture_h750_swd.py --name la_direct_marker_ch4_200m_1s --output-dir G:\tmp\la_direct_marker_20260618 --samplerate 200MHz --duration-sec 1 --threshold 1.4-1.4 --capture-ratio 1 --channels CH0,CH1,CH2,CH3,CH4 --trigger CH4=r --stimulus "python code\hbprobe\tools\hbprobe_bulk.py la-bench-raw-mem --mode direct-psram-dma --sample-rate-hz 40000000 --buffer-bytes 1048576 --target-bytes 1048576 --rx-bytes 32768 --auto-stop --seconds 1 --quiet" --capture-timeout 150 --no-dsl-decoder
```

Saved copies:

- `capture/la_direct_marker_20260618/la_direct_marker_ch4_200m_1s_20260618_102855.sr`
- `capture/la_direct_marker_20260618/la_direct_marker_ch4_200m_1s_20260618_102855.dsl`
- `capture/la_direct_marker_20260618/la_direct_marker_ch4_200m_1s_20260618_102855.marker_stats.txt`

## Firmware Counters

```text
mode=direct-psram-dma
sample_rate=40000000
target=1048576
observed=1052601
rx_overflow=0
callbacks=294
callback_avg/max_us=1/6
late_callbacks_after_full=4
callback_window=75.005 MB/s
effective=61.940 MB/s
stop_isr/task=1/1
gpio_trigger_error=0
```

## Edge Statistics

Capture rate: 200 MHz, 5 ns/sample.

| Channel | Pulses | Median high | Avg high | P95 high | Max high |
| --- | ---: | ---: | ---: | ---: | ---: |
| CH0 callback | 294 | 560 ns | 595.2 ns | 700 ns | 6.155 us |
| CH1 segment | 290 | 320 ns | 331.6 ns | 415 ns | 3.870 us |
| CH2 stop latency | 1 | 37.109 ms | 37.109 ms | 37.109 ms | 37.109 ms |
| CH3 stop body | 1 | 36.893 ms | 36.893 ms | 36.893 ms | 36.893 ms |
| CH4 trigger window | 1 | 51.958 ms | 51.958 ms | 51.958 ms | 51.958 ms |

Relative timing from CH4 rising edge:

| Event | Time |
| --- | ---: |
| First CH0 callback rise | 515.040 us |
| First CH1 segment rise | 515.285 us |
| CH2 stop request rise | 14.495 ms |
| CH3 stop body rise | 14.712 ms |
| CH2 -> CH3 delay | 216.395 us |
| CH2/CH3 clear | 51.605 ms |
| CH4 falling edge | 51.958 ms |

## Interpretation

- CH0 pulse count matches callback count after accounting for run-to-run variation.
- CH1 has fewer pulses than CH0 because late callbacks after auto-stop do not enter the segment bookkeeping path.
- Segment bookkeeping itself is short: median 320 ns.
- Callback wrapper plus bookkeeping is short in steady state: median 560 ns.
- The large cost is stop/drain/release, not callback hot-path marker work.
- CH3 now appears externally, confirming the previous all-low CH3 symptom was caused by cross-core dedicated GPIO ownership.

## Next Steps

- Use the same CH4-triggered 200 MHz capture flow when testing different input patterns and buffer sizes.
- Move the same marker scheme into the real bitscrambler-to-PSRAM backend once the direct-PSRAM baseline is stable.
- Remove or gate GPIO48 trigger before real 16-channel LA validation because GPIO48 is part of the LA input pin map.
