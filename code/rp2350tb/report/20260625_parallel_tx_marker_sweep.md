# Parallel TX Marker Sweep Report

Date: 2026-06-25

## Scope

- Added finite DMA burst output and a marker signal on `GP28`.
- `GP28` is driven high immediately before starting the PIO/DMA burst and low after the DMA block and PIO FIFO drain.
- Logic analyzer wiring for this run:
  - `CH0..CH13`: `txd[0..13]`
  - `CH14`: `GP28` marker trigger
  - `CH15`: `tx_clk`
- Capture script waits 1 s after arming sigrok before sending `start`.
- Every `.sr` capture in the sweep was converted to `.dsl`.

## Firmware Changes

- PIO sends one data word with each `tx_clk` cycle; there is no free-running clock without matching data.
- PIO loop is two instructions per word:
  - rising mode: data changes on `tx_clk` rising edge
  - falling mode: data changes on `tx_clk` falling edge
- DMA output is finite length. CDC command format is:

```text
cfg <mode> <edge> <clk_hz> <seed_hex> <counter_start_hex> [burst_words]
start
stop
status
```

For this run the script used counter mode, `counter_start=0`, and `burst_words=65536`.

## Capture Evidence

Evidence directory:

```text
capture/parallel_tx_sweep_1_50_marker_20260625
```

Artifacts retained for each frequency/edge case:

- `.sr`: sigrok capture
- `.dsl`: DSView waveform converted from `.sr`
- `.verify.json`: machine-readable verification result
- `.serial.log`: CDC command/status log
- `.sigrok.stdout.txt` and `.sigrok.stderr.txt`

Sweep command:

```powershell
python tools\parallel_tx_sweep_capture.py --port COM29 --start-mhz 1 --stop-mhz 50 --step-mhz 1 --edges rising,falling --samplerate 500MHz --samples 300000 --burst-words 65536 --output-dir .\capture\parallel_tx_sweep_1_50_marker_20260625
```

Reanalysis command after fixing full error counting:

```powershell
python tools\parallel_tx_sweep_capture.py --reanalyze-dir .\capture\parallel_tx_sweep_1_50_marker_20260625 --data-bits 14 --clock-channel CH15 --marker-channel CH14 --sample-offset -1 --counter-start 0 --skip-edges 0
```

## Result

- Cases: 100
- Passed: 3
- Failed: 97
- Passing cases:
  - rising edge, 41 MHz
  - rising edge, 42 MHz
  - rising edge, 43 MHz

Representative results:

| Edge | MHz | Checked words | Increment errors | Counter errors | Main failing bit |
| --- | ---: | ---: | ---: | ---: | --- |
| rising | 1 | 543 | 135 | 272 | D2/CH2 |
| falling | 1 | 543 | 135 | 272 | D2/CH2 |
| rising | 10 | 5431 | 1357 | 2554 | D2/CH2 |
| falling | 10 | 5431 | 1357 | 2695 | D2/CH2 |
| rising | 41 | 22281 | 0 | 0 | none |
| rising | 42 | 22817 | 0 | 0 | none |
| rising | 43 | 23328 | 0 | 0 | none |
| rising | 50 | 27156 | 6766 | 4608 | D2/CH2 |
| falling | 50 | 26399 | 7543 | 26381 | multiple bits |

## Analysis

The 1 MHz captures fail, so the dominant issue is not simply high-speed output.
Raw waveform reanalysis shows D0, D1, D3, D4, and D5 follow the expected counter
pattern at low frequency, while D2/CH2 is wrong for about half of the checked
words. That pattern is consistent with a channel/wiring/probing issue on D2/CH2
or a single-pin output problem, not with the earlier infinite DMA refill case.

The marker/trigger path is working: captures begin on `CH14` rising, include
`CH15` clock, and verification filters clock edges to the marker-high window.

## Next Action

Before treating the remaining failures as PIO/DMA timing failures, verify the
D2 physical path:

- confirm `GP2` is connected to analyzer `CH2`
- check for a short or pull on the `GP2` net
- optionally swap `GP2` and another known-good data channel at the analyzer to
  determine whether the problem follows the board pin or the analyzer channel
