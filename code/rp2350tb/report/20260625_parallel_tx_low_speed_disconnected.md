# Parallel TX Low-Speed Retest With External Wiring Disconnected

Date: 2026-06-25

## Setup

- External wiring was disconnected before this retest.
- Logic analyzer wiring remained:
  - `CH0..CH13`: `txd[0..13]`
  - `CH14`: `GP28` marker trigger
  - `CH15`: `tx_clk`
- Capture sample rate: 500 MHz.
- Capture trigger: `CH14` rising edge.
- Capture arm delay before `start`: 1 s.
- Data mode: `counter16`, `counter_start=0`.
- Burst length: 65536 words.

## Command

```powershell
python tools\parallel_tx_sweep_capture.py --port COM29 --start-mhz 1 --stop-mhz 10 --step-mhz 1 --edges rising,falling --samplerate 500MHz --samples 300000 --burst-words 65536 --output-dir .\capture\parallel_tx_low_speed_disconnected_20260625
```

## Evidence

Evidence directory:

```text
capture/parallel_tx_low_speed_disconnected_20260625
```

Generated artifacts:

- 20 `.sr` files
- 20 `.dsl` files
- 20 `.verify.json` files
- `summary.json`, `summary.csv`, `summary.md`

## Result

- Cases: 20
- Passed: 20
- Failed: 0
- Increment errors: 0 for every case

| Edge | MHz range | Result |
| --- | ---: | --- |
| rising | 1..10 | all pass |
| falling | 1..10 | all pass |

Representative measured results:

| Edge | MHz | Checked words | Errors | Measured Hz |
| --- | ---: | ---: | ---: | ---: |
| rising | 1 | 544 | 0 | 999875.0 |
| rising | 10 | 5431 | 0 | 9998747.9 |
| falling | 1 | 544 | 0 | 999874.8 |
| falling | 10 | 5431 | 0 | 9998747.9 |

## Conclusion

With the external wiring disconnected, low-speed validation of D0..D13 passes
on both configured data-change edges. This points away from a PIO/DMA low-speed
firmware issue. The previous low-speed D2/CH2 failures were most likely caused
by the external wiring, external load, or a coupled path introduced by that
connection.
