# HBProbe continuous DMA raw blocks, 2026-06-27

## Goal

Make LA raw sample blocks be contiguous data moved by PARLIO RX DMA through
BitScrambler into the 5-block internal raw ring, without relying on a fixed
length EOF boundary that can insert gaps or short callbacks. The encoder should
only see complete `HB_LA_RAW_BLOCK_BYTES` blocks.

## Root cause

With soft delimiter EOF set to one raw block (`32256` bytes), PARLIO/BS partial
callbacks showed a repeatable discontinuity:

- `eof=32256`: the descriptor before EOF reported `4025` bytes instead of
  `4032`, leaving a 7-byte accounting gap before the next callback.
- `eof=32264`: the first block could be made complete, but the next descriptor
  stream developed a larger hole, so this is not a continuous raw-block model.

The local ESP-IDF driver has internal support for `eof_data_len == 0`, which
selects `PARLIO_LL_RX_EOF_COND_EN_INACTIVE`, but
`parlio_new_rx_soft_delimiter()` rejects 0 for soft delimiters. The current
patch creates the delimiter with 1 byte, then patches the private delimiter
prefix `eof_data_len` back to 0 before RX start. This is a controlled private
IDF-driver dependency and should be revisited if IDF updates the delimiter
layout or exposes a public continuous soft-RX API.

## Firmware changes

- `hb_la_input.c`
  - Added continuous soft RX mode by passing `eof=0` for LA product/debug input.
  - Replaced byte-count threshold submission with a strict DMA callback block
    assembler:
    - validates every `edata->data` is inside the raw payload ring,
    - initializes origin from the first callback,
    - requires each callback offset to match the next expected payload offset,
    - handles raw-block and payload-ring boundaries,
    - submits only full `32256` byte raw blocks.
  - Preserves the old warmup behavior as two full 5-block rings before encoder
    submission.
  - Adds ISR stop notification for direct input faults, encoder stop, and raw
    ring pressure.
  - Stops on raw ring pressure before the DMA ring is full. With 5 raw blocks,
    the pressure limit is now 3 outstanding blocks, leaving 2 spare blocks for
    stop latency.

- `hbprobe_la.c`
  - Stop task now blocks on task notification with a 1 ms timeout instead of
    only polling once per tick.
  - Product/debug/submit-debug paths register the stop task handle with the
    input module so input ISR can wake it immediately.

- `hb_la_product_validate.py`
  - Accepts the newer `hb_la_product_summary` schema where device status is in
    `capture_status`, while still supporting the older `product_summary/status`
    layout.

## Validation

Build and flash:

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
  passed, final `hbprobe.bin` size `0x776c0`.
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`
  passed on HBProbe board `30:ed:a0:e3:49:09`.

1 MHz counter16, all 16 channels forced raw:

- Command output artifact:
  `artifacts/gate4_mac/product_strict_raw_block_20260627/counter16_1mhz_continuous_eof0_reserve2.summary.json`
- Result: `streaming_live`, wrapper exit 0.
- Device input:
  - `direct_completed_blocks=17`
  - `direct_encoded_blocks=17`
  - `direct_edata_out_of_range_count=0`
  - `direct_overwrite_risk_count=0`
  - `raw_queue_high_watermark=1/5`
  - `raw_overflow=0`
  - `partial_callback_count=216`
  - partial size min/avg/max = `4032/4032/4032`
- Encoder:
  - `frame_count=17`
  - `encode_avg/max=144/233 us`
  - worker total avg/max:
    - worker0 `622/996 us`
    - worker1 `559/859 us`
  - DMA2D-to-PSRAM avg/max `115/471 us`
- Host validation:
  - counter16 continuity `ok=True`, bad samples `0`
  - BER line reported 0 sample errors and 0 bit errors in command output.

40 MHz counter16, all 16 channels forced raw:

- Command output artifact:
  `artifacts/gate4_mac/product_strict_raw_block_20260627/counter16_40mhz_continuous_eof0_reserve2.summary.json`
- Result: expected `capture_overflow`, because all 8 pairs were forced raw at
  40 MHz and the dual-worker path cannot keep up indefinitely.
- Device input still stayed continuous until stop:
  - `direct_edata_out_of_range_count=0`
  - partial size min/avg/max = `4032/4032/4032`
  - `raw_queue_high_watermark=3/5`
  - `direct_overwrite_risk_count=1`
  - `raw_overflow=1`
- Uploaded data before the raw-ring pressure stop is valid:
  - `frame_count=4`
  - counter16 continuity `ok=True`, bad samples `0`
  - command output reported BER 0 over 64,000 checked samples.

This separates the two issues:

1. PARLIO RX + BitScrambler DMA block continuity is fixed for the tested path:
   no EOF-induced short descriptor and no `edata` offset fault.
2. 40 MHz all-raw counter16 is a throughput/pressure case, not a DMA continuity
   case. The firmware now stops and reports raw overflow instead of silently
   returning corrupted PRLE data.

## Caveats

- The continuous soft-RX mode depends on the private prefix layout of
  ESP-IDF's `parlio_rx_delimiter_t` in the local IDF tree.
- The raw pressure limit is intentionally conservative for a 5-block raw ring.
  If a future design increases raw block count or provides an ISR-safe PARLIO
  stop path, this threshold can be revisited.
