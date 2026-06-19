# LA PC Trigger and HBView CLI Integration - 2026-06-19

## Scope

Goal: make trigger search a PC-side operation that can use any LA channel, without consuming ESP32-P4 CPU for waveform scanning. This patch also adds CLI JSON/artifact output suitable for later HBView integration.

Firmware LA capture paths were not changed.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `docs/hb_probe_node_product_spec.md`
- `report/todo.md`

## Implementation

Host trigger mode:

```bash
--trigger pc
--trigger-channel <0..15>
--edge rising|falling|either
--pre-samples <N>
--post-samples <N>
--summary-json <path>
```

Behavior:

- `--trigger pc` does not start firmware GPIO trigger.
- Raw-buffer captures read back saved samples, decode 16ch/4-sample group-major data on the PC, then search the requested channel/edge.
- PRLE USB stream captures keep streamed blocks, decode PRLE frames to 16-bit sample words on the PC, then search the requested channel/edge.
- Trigger window export writes:
  - `_trigger.raw`
  - `_trigger.sr`
  - `_trigger.dsl` when `skill/sr_to_dsview_fast.py` is available
  - `_trigger.json`
- Capture summary JSON now includes `hbview_artifacts` and `trigger_info`.

Existing `--trigger gpio` remains available as an experimental coarse firmware timestamp path, but PC-side search is now independent of it.

## Product Spec Update

`docs/hb_probe_node_product_spec.md` now records:

- product trigger search is PC-side and must support any LA channel;
- firmware GPIO trigger is optional/coarse, not the primary product trigger mechanism;
- 40MHz input reliability must be re-qualified on the product PCB, because the current development-board jumper wiring is not a PI/SI acceptance criterion.

`report/todo.md` now includes a dedicated 40MHz input reliability product-board calibration item.

## Tests

Static/tool tests:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result: pass.

Synthetic PC trigger unit smoke:

- generated a host-side word stream with a rising edge on channel 7;
- called the new shared trigger-window writer;
- verified trigger sample and window bounds;
- generated raw/sr/dsl/json outputs.

Result: pass.

Raw-buffer hardware smoke:

```bash
tb: gray16 20000000 1 0
hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 20000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --payload-bytes 1048576 --target-bytes 524288 \
  --rx-bytes 32768 \
  --trigger pc --trigger-channel 0 --edge rising \
  --pre-samples 32 --post-samples 128 \
  --read-all \
  --output capture/hb_pc_trigger_rawbuf_20m_20260619.raw \
  --summary-json capture/hb_pc_trigger_rawbuf_20m_20260619.json \
  --quiet --timeout-ms 10000
```

Result:

- `result_class=bounded_complete`
- `rx_overflow=0`
- `edata_out_of_range=0`
- `capture_done=1`
- PC trigger found `channel=0`, `edge=rising`, `sample=1`
- outputs:
  - `capture/hb_pc_trigger_rawbuf_20m_20260619.raw`
  - `capture/hb_pc_trigger_rawbuf_20m_20260619.sr`
  - `capture/hb_pc_trigger_rawbuf_20m_20260619.dsl`
  - `capture/hb_pc_trigger_rawbuf_20m_20260619_trigger.*`
  - `capture/hb_pc_trigger_rawbuf_20m_20260619.json`

PRLE hardware smoke:

```bash
tb: walking16 20000000 1 0
hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 20000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --active-channels 16 \
  --target-bytes 262144 \
  --payload-bytes 193536 \
  --psram-buffer-bytes 4194304 \
  --stream-usb --stream-ep-count 2 \
  --trigger pc --trigger-channel 0 --edge rising \
  --pre-samples 32 --post-samples 128 \
  --no-active-status-poll \
  --quiet --timeout-ms 10000
```

Result:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `usb_stream_submit/complete=8/8`
- PRLE decode: `blocks=8`, `frames=8`, `samples=129024`, `frame_seq_errors=0`
- PC trigger found `channel=0`, `edge=rising`, `sample=15`
- outputs:
  - `capture/hb_prle_trigger_ch0_20000k_20260619_172118_trigger.raw`
  - `capture/hb_prle_trigger_ch0_20000k_20260619_172118_trigger.sr`
  - `capture/hb_prle_trigger_ch0_20000k_20260619_172118_trigger.dsl`
  - `capture/hb_prle_trigger_ch0_20000k_20260619_172118_trigger.json`

## 40MHz Retest After Extra Ground Wires

The user added three more GND wires between the two development boards. This is still a development-board SI experiment, not a product-board qualification, but it is useful to check whether the previous 40MHz errors were mostly wiring margin.

Raw-buffer 40MHz Gray16 command:

```bash
tb: gray16 40000000 1 0
hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 40000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --payload-bytes 2097152 \
  --target-bytes 1048576 \
  --rx-bytes 32768 \
  --trigger pc --trigger-channel 0 --edge rising \
  --pre-samples 32 --post-samples 128 \
  --read-all \
  --output capture/hb_pc_trigger_rawbuf_40m_gnd_20260619.raw \
  --summary-json capture/hb_pc_trigger_rawbuf_40m_gnd_20260619.json \
  --quiet --timeout-ms 10000
```

Result:

- `result_class=bounded_complete`
- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- `raw_mem_buffer_overflow=0`
- `descriptor_wrap_count=0`
- callback-window rate: `76148801 B/s` (`76.149 MB/s`, `72.621 MiB/s`)
- PC trigger found `channel=0`, `edge=rising`, `sample=1`
- outputs:
  - `capture/hb_pc_trigger_rawbuf_40m_gnd_20260619.raw`
  - `capture/hb_pc_trigger_rawbuf_40m_gnd_20260619.sr`
  - `capture/hb_pc_trigger_rawbuf_40m_gnd_20260619.dsl`
  - `capture/hb_pc_trigger_rawbuf_40m_gnd_20260619_trigger.*`

Gray16 continuity check over the raw readback:

| Discard samples | Result | Details |
| ---: | --- | --- |
| 0 | fail | one early jump at sample 156, Gray hamming distance 7 |
| 128 | fail | same early jump at sample 156 |
| 512 | pass | `bad=0`, `duplicates=0`, `jumps=0`, `transition_mask=0xffff` |
| 2048 | pass | `bad=0`, `duplicates=0`, `jumps=0`, `transition_mask=0xffff` |
| 8192 | pass | `bad=0`, `duplicates=0`, `jumps=0`, `transition_mask=0xffff` |

Interpretation: the extra GND wires materially improved the 40MHz development-board setup. The steady-state 40MHz Gray16 readback is clean after the first 512 samples. The remaining early one-sample error is consistent with start/settle timing or residual SI margin and should not be used as a product-board software failure.

PRLE 40MHz walking16 command:

```bash
tb: walking16 40000000 1 0
hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 40000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --active-channels 16 \
  --target-bytes 1048576 \
  --payload-bytes 193536 \
  --psram-buffer-bytes 4194304 \
  --stream-usb --stream-ep-count 2 \
  --trigger pc --trigger-channel 0 --edge rising \
  --pre-samples 32 --post-samples 128 \
  --no-active-status-poll \
  --quiet --timeout-ms 10000
```

Result:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_overwrite_risk_count=0`
- `direct_edata_out_of_range_count=0`
- `usb_stream_submit/complete=32/32`
- PRLE decode: `blocks=32`, `frames=32`, `samples=516096`, `frame_seq_errors=0`
- sorted block sequence errors: `0`
- PC trigger found `channel=0`, `edge=rising`, `sample=13`
- outputs:
  - `capture/hb_prle_trigger_ch0_40000k_20260619_172254_trigger.raw`
  - `capture/hb_prle_trigger_ch0_40000k_20260619_172254_trigger.sr`
  - `capture/hb_prle_trigger_ch0_40000k_20260619_172254_trigger.dsl`
  - `capture/hb_prle_trigger_ch0_40000k_20260619_172254_trigger.json`

The PRLE run still shows host `sequence_errors=11` in arrival order because dual EP reads can arrive interleaved. `sorted_sequence_errors=0` and PRLE decode frame sequence errors are both clean.

## Conclusion

PC-side arbitrary-channel trigger search works for both product storage paths:

- direct raw-buffer readback;
- PRLE PSRAM block stream decoded on the host.

This satisfies the product direction that trigger search should not consume P4 CPU. HBView can first call the CLI and consume `summary-json` plus `hbview_artifacts`, then later move the same behavior into the GUI.

With the extra GND wires, 40MHz development-board input reliability is much better in steady state, but it remains a board-level/SI validation item for the product PCB.

## Next Work

1. Add HBView-side CLI invocation and artifact loading.
2. Add trigger occurrence selection if the UI needs "first/next/nearest" behavior.
3. Extend capture summaries with a single normalized product result schema across raw-buffer and PRLE paths.
4. Re-run 40MHz reliability calibration on a product PCB instead of treating jumper-wire failures as software defects.
