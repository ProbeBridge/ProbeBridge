# LA PRLE dual worker marker report - 2026-06-18

## Goal

Add separate external LA markers for PRLE block worker0 and worker1 so the PSRAM backend pipeline can be inspected with GPIO waveforms.

## Firmware change

- PRLE direct block-worker mode now uses split marker ownership:
  - CH0 / GPIO26: PARLIO callback / direct queue marker, main-core marker bundle.
  - CH1 / GPIO27: worker0 active marker, created inside worker0 task on its own core.
  - CH2 / GPIO32: PSRAM header/cache-sync/finalize marker, main marker bundle.
  - CH3 / GPIO33: worker1 active marker, created inside worker1 task on its own core.
  - CH4 / GPIO48: start trigger/window marker.
- The main marker bundle intentionally excludes GPIO27/GPIO33 in split-worker mode so each worker can own a local dedicated-GPIO bundle on the core that toggles it.
- This fixes the previous visibility problem where CH1 only showed one core because dedicated GPIO output is core-local.

## Build and flash

Build and flash both completed successfully after the marker change.

Firmware image summary from build:

```text
hbprobe.bin size: 0x9b480 bytes
app partition free: 0x64b80 bytes (39%)
```

## Capture

Capture command used CH4 rising edge trigger and 200 MS/s sampling. Output files:

```text
capture/la_psram_fake_usb_20260618/la_prle_fake_15m_dual_worker_ch4trig_20260618_114701.sr
capture/la_psram_fake_usb_20260618/la_prle_fake_15m_dual_worker_ch4trig_20260618_114701.dsl
```

Stimulus:

```text
la-hw-pattern-start --hw-kind counter8clk --base-hz 15000000
la-parlio-rle-psram-bench --mode direct-internal-block --rx-clock external --rx-clk-gpio 36 --rx-sample-edge pos --sample-rate-hz 15000000 --active-channels 16 --seconds 5 --payload-bytes 193920 --psram-buffer-bytes 8388608 --fake-usb-stream --stream-ep-count 2
```

## Firmware benchmark result

```text
rate: 15 MHz x 16ch
target bytes: 150,000,000
observed bytes: 150,391,673
raw overflow: 0
encode overflow: 0
psram overflow: 0
late callbacks: 0
direct_completed_blocks: 4641
direct_encoded_blocks: 4641
worker0 blocks: 3475
worker1 blocks: 1166
worker0 total avg/max: 955 / 3151 us
worker1 total avg/max: 1051 / 1924 us
worker0 encode avg/max: 888 / 3071 us
worker1 encode avg/max: 948 / 1751 us
PSRAM/cache-sync avg/max: 33 / 191 us
fake USB completed bytes: 301,776,384
fake USB stream rate: 58.322 MB/s
```

## Waveform statistics

Parsed from the `.sr` file at 200 MS/s over a 1.000003 s window.

| Channel | Meaning | Edges | High duty | High median | Low median | Notes |
|---|---:|---:|---:|---:|---:|---|
| CH0 GPIO26 | callback / queue | 15938 | 0.77% | 0.335 us | 133.450 us | ISR/direct queue work is short. |
| CH1 GPIO27 | worker0 active | 1317 | 63.15% | 799.570 us | 296.805 us | worker0 is busy most of the capture window. |
| CH2 GPIO32 | PSRAM finalize/cache-sync | 436 | 1.19% | 47.015 us | 2786.650 us | finalize/cache-sync is not the current throughput limit. |
| CH3 GPIO33 | worker1 active | 444 | 23.29% | 985.775 us | 1544.890 us | worker1 is visible and mostly idle. |
| CH4 GPIO48 | trigger/window | 1 | 99.00% | 990007.450 us | 9995.700 us | capture window trigger. |

The CH1/CH3 pulse counts match firmware block distribution: worker0 handled about 75% of blocks and worker1 handled about 25%. This confirms the waveform is tracking both workers, and the observed core1 idle time is real.

## Sigrok PWM decoder summary

Added `skill/sigrok_pwm_duty_csv.py` to summarize worker marker duty through sigrok's built-in `pwm` protocol decoder. The default path only calls `sigrok-cli -P pwm:data=<channel> -A pwm=duty-cycle` and writes a small summary report. Full per-period CSV export is available only when explicitly passing `--csv`.

Command used:

```text
python skill/sigrok_pwm_duty_csv.py capture\la_psram_fake_usb_20260618\la_prle_fake_15m_dual_worker_ch4trig_20260618_114701.sr --channels CH1 CH3 --output-dir capture\la_psram_fake_usb_20260618 --prefix la_prle_fake_15m_dual_worker_ch4trig_20260618_114701_summaryonly
```

Output file:

```text
capture/la_psram_fake_usb_20260618/la_prle_fake_15m_dual_worker_ch4trig_20260618_114701_summaryonly_pwm_summary.txt
```

Decoder summary:

```text
CH1 worker0 PWM periods: n=654 min=28.987% median=72.912% avg=68.714% max=99.885%
CH3 worker1 PWM periods: n=217 min=7.097% median=39.464% avg=36.608% max=99.855%
```

This PWM duty list measures each active/idle cycle seen by the decoder. It complements the full-window high-duty calculation above, which measures total high time over the entire one-second capture window.

## Interpretation

The current block-worker implementation uses one shared raw-ready queue. The two worker tasks race on that queue instead of receiving explicitly balanced per-core work. In this run worker0 consumed 3475 blocks while worker1 consumed 1166 blocks, so the encoder backend is underutilizing core1.

This means the next LA backend optimization should focus on worker scheduling and queue topology before spending more time on the PRLE encode inner loop. The likely next change is one of:

1. Replace the single shared worker queue with two per-worker queues and dispatch each completed raw block to the worker with lower pending count.
2. Keep a shared queue but add bounded batch stealing / work donation so worker1 does not stay idle when worker0 repeatedly wins the queue wakeup race.
3. Increase block granularity only after queue fairness is fixed, because larger blocks may reduce overhead but can also increase latency and worsen imbalance.

## Conclusion

Worker1 tracking has been added and verified with external waveform capture. The marker evidence shows the PSRAM/cache-sync backend is not the immediate bottleneck; PRLE worker utilization is imbalanced, with core1 mostly idle under the current shared-queue scheduling.
