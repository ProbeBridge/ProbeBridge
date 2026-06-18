# LA D15 GPIO Coarse Trigger Validation - 2026-06-19

## Scope

This task validates D15/LA15 as a one-shot coarse GPIO trigger while direct
PSRAM raw-buffer LA capture is running.

The test uses the same deterministic source as the Gray16 counter validation:

- PARLIO TX `gray16` source
- GPIO17 TX clock output looped to GPIO16 external LA RX clock input
- D15/LA15 same-pad trigger
- Direct PSRAM raw-buffer capture
- No RLE, no RAW pack, no USB streaming during capture

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

The existing `la-validate-counter` command now accepts the existing trigger
options:

```bash
--trigger gpio --trigger-channel 15 --edge either --post-samples 100000
```

It starts the Gray16 source, starts direct raw-buffer capture, arms the GPIO
trigger, stops after the configured post-trigger samples, reads the bounded
window back, and runs the same Gray-to-binary continuity validation.

## Test Commands

10MS/s:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-validate-counter \
  --sample-rate 10000000 \
  --payload-bytes 4194304 \
  --rx-bytes 32768 \
  --trigger gpio \
  --trigger-channel 15 \
  --edge either \
  --post-samples 100000 \
  --quiet
```

40MS/s:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-validate-counter \
  --sample-rate 40000000 \
  --payload-bytes 4194304 \
  --rx-bytes 32768 \
  --trigger gpio \
  --trigger-channel 15 \
  --edge either \
  --post-samples 100000 \
  --quiet
```

## Results

| Sample Rate | D0 Frequency | Trigger GPIO | Same Pad | Count | ISR->Task | Bytes Snapshot | Gray Check | RX Overflow | OOR |
|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|
| 10 MHz | 5 MHz | GPIO11 / LA15 | 1 | 1 | 14 us | 48889 | pass | 0 | 0 |
| 40 MHz | 20 MHz | GPIO11 / LA15 | 1 | 1 | 18 us | 171897 | pass | 0 | 0 |

Representative generated captures:

- `capture/hb_gray16_sample_10000k_20260619_014821.dsl`
- `capture/hb_gray16_sample_40000k_20260619_014830.dsl`

Each run also generated matching `.raw`, `.sr`, and `.json` files.

## Notes

- Same-pad GPIO interrupt on LA15 worked while PARLIO direct raw-buffer capture
  was active.
- The GPIO ISR did not stop PARLIO directly. It recorded the trigger timestamp
  and byte snapshot, notified the trigger task, and the task requested the safe
  raw-memory stop path after post-trigger bytes had been observed.
- At 40MS/s, the callback-window rate reported during this short post-trigger
  capture was about 69MB/s because the window is short and includes stop timing
  effects. The capture still completed with `rx_overflow=0` and correct Gray
  sample sequence.

## Conclusion

D15/LA15 can be used as a coarse same-pad trigger input for the direct PSRAM
raw-buffer LA path on the local product profile. This is sufficient for the
first product trigger layer: coarse trigger timestamp plus post-trigger bounded
capture stop.

Sample-accurate trigger alignment still requires a later offline or firmware
search inside the captured raw window.
