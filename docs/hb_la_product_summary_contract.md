# HB LA Product Summary JSON Contract

Status: draft contract  
Schema: `hb_la_product_summary`  
Schema version: `1`

This document defines the host-visible JSON contract used by HBView and CLI
tools for LA product captures. GUI code should prefer this summary over parsing
human-readable logs.

## Producing Commands

Commands that may write this schema:

- `hbprobe_bulk.py la-product-capture --summary-json <path>`
- `hbprobe_bulk.py la-capture --summary-json <path>`
- `hbprobe_bulk.py la-capture-auto --summary-json <path>`
- `hbprobe_bulk.py la-hbview-capture --summary-json <path>`
- `hbprobe_bulk.py la-capture-raw-buffer --summary-json <path>`
- `hbprobe_bulk.py la-parlio-rle-psram-bench --summary-json <path>`

`la-product-capture` is the preferred product-facing CLI entry.

## Top-Level Identity

| Field | Type | Meaning |
| --- | --- | --- |
| `schema` | string | Must be `hb_la_product_summary`. |
| `schema_version` | integer | Current version is `1`. |
| `command` | string | CLI entry point that produced the summary. |
| `selected_mode` | string | Capture backend selected by the governor. |
| `decision_reason` | string | Why the product governor selected this mode. |
| `high_entropy` | bool/null | Whether the entropy probe classified input as high entropy. |
| `capture_config` | object | Normalized command/config snapshot used to start capture. |

Known `selected_mode` values:

| Value | Meaning |
| --- | --- |
| `block-worker-prle-usb-stream` | Low-entropy PRLE path: PARLIO/BitScrambler -> PRLE -> PSRAM fixed blocks -> LA EP IN readout. |
| `direct-psram-raw-buffer` | High-entropy bounded raw-buffer path: direct PSRAM DMA payload, no realtime encode. |

## Result Classification

| Field | Type | Meaning |
| --- | --- | --- |
| `result_class` | string | Product result class. |
| `overflow_class` | string | More specific failure/overflow class, or `none`. |
| `recommended_action` | string | Machine-readable user action. |
| `user_message` | string | Human-readable guidance. |

Known `result_class` values:

| Value | GUI treatment |
| --- | --- |
| `streaming_live` | Success. Streaming/readout completed. |
| `bounded_complete` | Success. Requested bounded target was captured. |
| `bounded_full` | Partial success. Storage depth was reached cleanly; saved data is valid up to depth. |
| `capture_overflow` | Failure. Capture data is incomplete or unsafe. |

`bounded_full` is not a device failure. HBView should present the saved window
as valid and offer a shorter/lower-rate capture for a longer time span.

## Capture Geometry

| Field | Type | Meaning |
| --- | --- | --- |
| `sample_rate_hz` | integer | Configured sample rate. |
| `active_channels` | integer | Active LA channel count. |
| `channel_mask` | integer | Bit mask of active channels when reported by firmware. |
| `requested_target_bytes` | integer | User-requested raw-equivalent target. |
| `target_bytes` | integer | Actual firmware target after clamping/alignment. |
| `payload_bytes` | integer | Direct raw payload or direct internal PRLE payload, depending on mode. |
| `storage_bytes` | integer | Capture storage budget visible to the selected backend. |
| `captured_bytes` | integer | Raw-equivalent bytes captured/encoded. |
| `readout_bytes` | integer | Bytes read out to host or available in artifact. |
| `readback_safe` | bool/null | Whether raw-buffer readback is a valid bounded burst. |
| `validity` | string | Human-readable validity note. |

## Capture Config

`capture_config` is the normalized input configuration used by HBView/CLI to
start capture. It intentionally duplicates some top-level output fields so GUI
code can display "what was requested" separately from "what happened".

Known fields:

| Field | Type | Meaning |
| --- | --- | --- |
| `sample_rate_hz` | integer | Requested sample rate. |
| `seconds` | number | Requested duration when target bytes were not explicit. |
| `active_channels` | integer | Requested active channel count. |
| `active_pairs` | integer | Active two-channel pairs. |
| `target_bytes` | integer | Requested raw-equivalent target bytes, before firmware status correction. |
| `product_storage_bytes` | integer | Product storage budget requested by host. |
| `rx_clock` | string | `internal` or `external`. |
| `rx_clk_gpio` | integer | External RX clock GPIO when used. |
| `rx_sample_edge` | string | RX sample edge. |
| `trigger` | string | `none`, `pc`, or `gpio`. |
| `trigger_channel` | integer | Requested trigger channel. |
| `edge` | string | Requested trigger edge. |
| `pre_samples` | integer | Requested pre-trigger samples. |
| `post_samples` | integer | Requested post-trigger samples. |
| `pair_policy` | object | Requested per-pair RAW/MIX policy. |
| `outputs` | object | Requested artifact paths. |

## Rates

`rates` is an object:

| Field | Type | Meaning |
| --- | --- | --- |
| `raw_input_bytes_per_sec` | integer | Raw-equivalent input rate. For 16ch this is normally `sample_rate_hz * 2`. |
| `observed_bytes_per_sec` | integer | Device-observed capture rate for the selected path. |
| `usb_bytes_per_sec` | integer | Device-side LA USB stream completion rate when applicable. |

CLI text may also print decimal MB/s and MiB/s, but JSON stores raw B/s.

## Overflow Counters

`overflows` is an object:

| Field | Meaning |
| --- | --- |
| `rx_overflow` | Front-end receive overflow. |
| `raw_overflow` | PRLE direct raw queue overflow. |
| `encode_overflow` | PRLE encoder did not keep up. |
| `psram_overflow` | PSRAM writer/block ring overflow. |
| `usb_overflow` | Legacy normal-streaming USB overflow. |
| `edata_out_of_range` | PARLIO callback pointer outside expected DMA payload. |
| `overwrite_risk` | Direct internal payload was at risk of being overwritten before encode completed. |

HBView should not treat USB backlog in bounded mode as a capture failure if the
result is `bounded_full` or `bounded_complete`.

## Channel And Pair Policy

Product UI is physical-channel based. `pair_policy` describes the fixed PRLE
encoder two-channel pairs. The P4 encoder does not dynamically repack channels;
PC/HBView is responsible for applying the fixed BitScrambler lane-to-D-channel
display mapping before protocol decode.

| Field | Type | Meaning |
| --- | --- | --- |
| `active_pairs` | integer | Number of active 2-channel pairs. |
| `raw_mask` | integer | Raw-forced pair mask. |
| `mix_mask` | integer | Mixed entropy/RLE pair mask. |
| `raw_channel_mask` | integer | Product/user physical D-channel RAW request mask; firmware applies it at containing-pair granularity. |
| `text` | string | Human-readable pair policy, e.g. `0:mix,1:raw`. |
| `tier_40m` | object/null | 40MS/s guidance tier when applicable. |

Product-visible pair modes are:

- `mix`: entropy-guided RAW/RLE
- `raw`: skip RLE for this pair and emit raw

There is no product-visible RLE-only mode.

HBView and protocol decoders must consume samples in physical D-channel order.
The fixed BitScrambler lane mapping is a PC-side decode/display concern, not a
dynamic firmware encoder policy.

Known `tier_40m.tier` values:

| Value | Meaning |
| --- | --- |
| `raw-only` | All active pairs are RAW. |
| `recommended` | 1-5 MIX pairs; current conservative 40MS/s recommendation. |
| `low-margin` | 6 MIX pairs; user opt-in/low-margin. |
| `risky` | 7-8 MIX pairs; default product UI should warn or reject. |

## Trigger

`trigger` is an object:

| Field | Type | Meaning |
| --- | --- | --- |
| `mode` | string | `none`, `pc`, or `gpio`. |
| `ok` | bool | Whether trigger selection succeeded. |
| `channel` | integer/null | Trigger LA channel. |
| `edge` | string/null | `rising`, `falling`, or `either`. |
| `sample_index` | integer/null | Trigger sample index in decoded capture. |
| `window_start_sample` | integer/null | Start of exported trigger window. |
| `window_end_sample` | integer/null | End of exported trigger window. |
| `sample_in_window` | integer/null | Trigger sample offset inside exported window. |

Final product triggering is PC/HBView-side sample search. Firmware GPIO trigger
is only a coarse optional helper.

## Artifacts

`artifacts` is an object:

| Field | Meaning |
| --- | --- |
| `raw_output` | Raw direct-capture file when produced. |
| `sr_output` | Sigrok `.sr` file when produced. |
| `dsl_output` | DSView `.dsl` file when produced by the converter. |
| `prle_output` | Fixed-block PRLE stream file when produced. |
| `trigger_raw_output` | Trigger-window raw file. |
| `trigger_sr_output` | Trigger-window `.sr` file. |
| `trigger_dsl_output` | Trigger-window `.dsl` file. |
| `trigger_json_output` | Trigger-window JSON metadata. |

Paths are workspace-relative unless the caller supplied an absolute path.
HBView should check file existence before enabling an import action.

## Compatibility Rules

- Readers must ignore unknown fields.
- Writers must increment `schema_version` for incompatible field meaning
  changes.
- Adding fields is backward-compatible within version `1`.
- GUI code should use `result_class`, `selected_mode`, `artifacts`, `trigger`,
  `capture_config`, `pair_policy.tier_40m`, and `user_message` first; detailed
  counters are for diagnostics.

## Minimal HBView Decision Flow

1. Load JSON and verify `schema == "hb_la_product_summary"`.
2. Display `result_class`, `selected_mode`, `user_message`.
3. If `result_class` is `capture_overflow`, show `recommended_action`.
4. If `trigger.ok`, prefer trigger-window artifacts for first view.
5. Otherwise prefer full `.dsl`, then `.sr`, then `.prle`/`.raw` with a decode
   prompt.
