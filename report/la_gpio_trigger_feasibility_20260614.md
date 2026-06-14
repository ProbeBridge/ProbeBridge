# LA GPIO Coarse Trigger Feasibility - 2026-06-14

## Base

- Base commit: `0b1b1d7`
- Scope: benchmark-only GPIO interrupt coarse trigger feasibility.
- No changes were made to normal LA streaming behavior, compression policy, RAW pack kernels, USB aggregation, BitScrambler program, host LA frame protocol, or production PARLIO defaults.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added host command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-bench-gpio-trigger \
  --mode idle|capture \
  --trigger-channel 0 \
  --edge rising|falling|either \
  --sample-rate-hz 40000000 \
  --payload-bytes 8388608 \
  --target-bytes 8323072 \
  --rx-bytes 32768 \
  --post-samples 100000
```

Added vendor requests:

- `HBPROBE_REQ_LA_GPIO_TRIGGER_START`
- `HBPROBE_REQ_LA_GPIO_TRIGGER_STOP`
- `HBPROBE_REQ_LA_GPIO_TRIGGER_SET_POST_BYTES`

GPIO/PARLIO same-pad configuration sequence:

1. Capture mode starts direct PSRAM DMA raw-memory benchmark first:
   - `partial_rx_en=true`
   - `indirect_mount=false`
   - app-owned PSRAM DMA payload
   - no encode, no RLE, no RAW pack, no USB LA stream
2. Trigger arm then calls:
   - `gpio_input_enable(trigger_gpio)`
   - pull-up/down disable
   - `gpio_set_intr_type(trigger_gpio, edge)`
   - `gpio_isr_handler_add(trigger_gpio, ISR)`
3. Same-pad mode uses LA channel GPIO directly. Channel 0 maps to GPIO39.
4. ISR is one-shot:
   - optional debug GPIO toggle first
   - timestamp
   - snapshot `raw_mem_bytes_observed`
   - snapshot descriptor wrap count
   - disable GPIO interrupt
   - notify trigger task
5. Trigger task waits until `bytes_snapshot + post_samples * 2` has been observed, then requests the existing safe raw-memory stop path.

No CPU edge scanning, PSRAM scanning, internal RAM scanning, BitScrambler decode, or sample-accurate trigger was implemented.

## Test Setup

- Pattern clock source: `GPIO26=20MHz`, `GPIO27=10MHz`, `GPIO28=5MHz`, `GPIO29=2.5MHz`
- Existing jumper used: `GPIO26 -> GPIO39`
- Trigger source: LA channel 0 / GPIO39, same-pad mode
- Edge: either
- No DSLogic debug-toggle latency measurement was taken in this run.

## Results

### Idle Same-Pad Trigger

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-pattern-clock-start --base-hz 20000000
code/hbprobe/tools/hbprobe_bulk.py la-bench-gpio-trigger \
  --mode idle --trigger-channel 0 --edge either --seconds 1 --quiet
```

| Metric | Result |
|---|---:|
| trigger GPIO | 39 |
| same-pad | 1 |
| trigger count | 1 |
| one-shot disabled | 1 |
| arm-to-ISR timestamp delta | 51 us |
| error | 0 |

The GPIO interrupt path arms and triggers in idle mode on the LA input pad.

### Capture Same-Pad Trigger

| Sample Rate | Trigger Count | ISR->Task | Bytes Snapshot | Observed Bytes | Callback Window | rx_overflow | edata OOR | Wraps | Stop |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 10MHz | 1 | 25 us | 40,825 | 257,593 | 20.003 MB/s | 0 | 0 | 0 | completed |
| 20MHz | 1 | 17 us | 65,017 | 290,361 | 37.829 MB/s | 0 | 0 | 0 | completed |
| 40MHz | 1 | 18 us | 163,833 | 417,401 | 73.540 MB/s | 0 | 0 | 0 | completed |

Commands used:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-bench-gpio-trigger \
  --mode capture --trigger-channel 0 --edge either \
  --sample-rate-hz 10000000 \
  --payload-bytes 4194304 \
  --target-bytes 4128768 \
  --rx-bytes 32768 \
  --post-samples 100000 \
  --seconds 3 --timeout-ms 15000 --quiet
```

Equivalent commands were run at 20MHz and 40MHz. The 40MHz run used an 8MB payload and `target-bytes=8323072`.

The 20MHz/40MHz callback-window throughput is lower than the long direct-PSRAM benchmark because this test intentionally stops shortly after trigger with only 100k post samples. The important feasibility indicators are clean: `rx_overflow=0`, `edata_out_of_range=0`, and post-trigger stop completed.

## Normal Streaming Regression

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture-pattern \
  --sample-rate 5000000 --seconds 0.1 \
  --timeout-ms 10000 --max-error-pct 10 --quiet
```

Result:

- First retry after trigger tests showed intermittent queue pressure: `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`.
- Clean retry passed:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - raw ring high watermark: 5
  - comp ring high watermark: 10

This matches the previously observed intermittent streaming sensitivity. The GPIO trigger state was cleared before normal LA start, and no trigger ISR remained enabled during the streaming test.

## Answers

1. A PARLIO LA input GPIO can also be used as a GPIO interrupt source on the same pad in this benchmark. GPIO39, used as LA channel 0, triggered successfully in idle and while direct PSRAM DMA capture was running.
2. Enabling GPIO interrupt did not disturb direct raw capture in the tested runs: 10/20/40MHz all completed with `rx_overflow=0` and `edata_out_of_range=0`.
3. Idle firmware arm-to-ISR timestamp delta was 51us with a 20MHz input already toggling. This is not a true external edge latency measurement; DSLogic measurement with `--debug-toggle-gpio` is still needed for physical latency.
4. During direct PSRAM DMA capture, ISR-to-task notification latency was 17-25us in these runs. Firmware arm-to-ISR timestamps were 38-57us with the same continuously toggling input caveat.
5. GPIO ISR works as a one-shot coarse trigger and can request post-trigger auto-stop through a task. Capture stopped after the post-trigger byte target was reached.

## Conclusion

GPIO interrupt is feasible as a coarse trigger for direct raw-memory capture. Same-pad mode is usable on the tested LA channel 0 / GPIO39 path, so an extra trigger fanout GPIO is not required for this case.

Expected uncertainty is coarse: firmware ISR timestamp is only tied to the GPIO interrupt, not to a decoded sample index. With the current task path, post-trigger stopping is at callback/block granularity plus task scheduling latency. Sample-accurate trigger still requires a later stage that correlates the GPIO trigger timestamp or edge event to PARLIO/BitScrambler sample position, likely by scanning/decoding a bounded window after capture.
