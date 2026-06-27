# HBProbe Gate 9 Full-Stop Policy

Date: 2026-06-27

## Goal

Harden the LA product PRLE path so bounded storage or raw-ring pressure stops
sampling cleanly and keeps the saved PSRAM data uploadable. This matches the
product rule: if PSRAM fills or the raw ring is about to overflow, stop capture
and upload the data already saved in PSRAM instead of silently overwriting data
or reporting the stop as a generic capture failure.

Target path remains:

`PARLIO RX -> BitScrambler -> 5 raw sample blocks -> dual PRLE worker -> DMA2D/PSRAM block ring -> host upload`

No offset, rotation, or compensation was used in the validation.

## Code Changes

- Added PRLE full-stop reasons in `hb_la_internal.h`:
  - `none`
  - `psram_low_free`
  - `raw_ring_pressure`
  - `psram_no_free`
- Changed raw-ring protective pressure in `hb_la_input.c`:
  - Records `raw_ring_pressure` with threshold and pending block count.
  - Requests stop before overwrite.
  - No longer increments `raw_overflow` for this protective stop.
  - Real queue/send faults still increment `raw_overflow`.
- Added PSRAM block-ring full-stop tracking in `hb_la_encoder.c`:
  - Records first full-stop reason and counts.
  - Requests stop when free PSRAM blocks fall to the low-free threshold.
  - Records `psram_no_free` if block allocation reaches no-free.
  - Exposes full-stop reason/count fields through PRLE status.
  - Maps input-side raw-ring pressure into the same status surface.
- Updated `hbprobe_bulk.py`:
  - Classifies `psram_full_stop_requested` as `bounded_full` before treating
    `direct_overwrite_risk_count` as a failure.
  - Prints full-stop reason names.
  - Adds `full_stop` object to product JSON summaries.
  - For raw-ring pressure, labels the count as `raw_pending_blocks`; for PSRAM
    stops, labels it as `psram_free_blocks`.
  - Product guidance now reports raw-ring pressure as
    `raw_ring_pressure_stop_upload_saved_data`.

## Validation

Build/flash:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Host checks:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
git diff --check -- code/hbprobe/main/hb_la_internal.h \
  code/hbprobe/main/hb_la_input.c \
  code/hbprobe/main/hb_la_encoder.c \
  code/hbprobe/tools/hbprobe_bulk.py
```

### PSRAM Low-Free Stop

Command used a 6-block PSRAM ring and synthetic all-raw-direct blocks:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate-hz 40000000 \
  --target-bytes 4194304 \
  --payload-bytes 161280 \
  --psram-buffer-bytes 390144 \
  --active-channels 16 \
  --synthetic-mode all_raw_direct \
  --stream-usb \
  --stream-after-stop \
  --prle-async-stream \
  --stream-chunk-size 65536 \
  --async-depth 8 \
  --stream-drain-seconds 8 \
  --summary-json artifacts/gate9_stop_20260627/psram_low.json
```

Result:

- `prle-result: class=bounded_full full_stop=1 reason=1(psram_low_free)`
- `raw_overflow=0`, `encode_overflow=0`, `psram_overflow=0`
- `psram_full_stop_threshold_blocks=5`
- `psram_full_stop_psram_free/ready/inflight=4/1/0`
- Uploaded PRLE blocks: `5`
- Decoded frames: `9`
- Frame sequence errors: `0`

### Raw-Ring Pressure Stop

TX setup:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
```

RX/product capture:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-product-capture \
  --sample-rate-hz 40000000 \
  --target-bytes 8388608 \
  --active-channels 16 \
  --pair-policy mix,mix,mix,mix,mix,mix,mix,mix \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --product-storage-bytes 31457280 \
  --stream-after-stop \
  --prle-async-stream \
  --stream-chunk-size 65536 \
  --async-depth 8 \
  --stream-drain-seconds 10 \
  --hbview-output-dir artifacts/gate9_stop_20260627 \
  --capture-name raw_pressure_counter16_40m
```

Result:

- `prle-result: class=bounded_full full_stop=1 reason=2(raw_ring_pressure)`
- `capture-guidance: action=raw_ring_pressure_stop_upload_saved_data`
- `raw_overflow=0`, `encode_overflow=0`, `psram_overflow=0`
- `direct_overwrite_risk_count=1`
  - This is now the protective pressure event marker, not a capture failure.
- `psram_full_stop_threshold_blocks=3`
- `full_stop_raw_pending/ready/inflight=3/0/0`
- Uploaded PRLE blocks: `2`
- Decoded frames: `4`
- Frame sequence errors: `0`

The test intentionally forced all pairs to MIX to create pressure. The default
40 MHz / 16-channel product policy remains conservative and forces all pairs RAW
outside the MIX safety margin.

## Artifacts

Generated but not committed:

- `artifacts/gate9_stop_20260627/psram_low.log`
- `artifacts/gate9_stop_20260627/psram_low.json`
- `artifacts/gate9_stop_20260627/hb_psram_low.prle`
- `artifacts/gate9_stop_20260627/hb_psram_low.sr`
- `artifacts/gate9_stop_20260627/raw_pressure_counter16_40m.log`
- `artifacts/gate9_stop_20260627/raw_pressure_counter16_40m.json`
- `artifacts/gate9_stop_20260627/hb_raw_pressure_counter16_40m.prle`
- `artifacts/gate9_stop_20260627/hb_raw_pressure_counter16_40m.sr`

## Notes / Pitfalls

- The fixed firmware status field name `psram_full_stop_free_count` is reused
  for raw-ring pressure. For reason `raw_ring_pressure`, the value is raw
  pending block count. The host summary now exposes `metric_name` and
  `raw_pending_blocks` to make this explicit.
- In the raw-ring pressure test, encoder completed only four raw blocks before
  pressure stop. This is expected for the forced all-MIX 40 MHz stress case and
  validates the stop policy rather than encoder throughput.
- The TX testbench was stopped after validation:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern stop --read-seconds 0.2
```

## Conclusion

Gate 9 passes. The product PRLE path now distinguishes clean bounded-full stops
from real realtime failures, and both PSRAM low-free and raw-ring pressure stops
leave uploadable PRLE data with zero decoded frame sequence errors in this
validation.
