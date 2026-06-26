# HBProbe Gate 4 Item 2 Mac Product Path Analysis - 2026-06-27

## Scope

- Reset the local tracked tree to `origin/main`.
- Analyze Gate 4 Item 2 from code and current reports, not only from report text.
- Reproduce on the current Mac bench:
  - HBProbe RX: ESP32-P4, current `origin/main` firmware.
  - TX: ESP32-P4 testbench, not RP2350.
  - Pinmap: Mac LA pinmap.
  - RX clock: external TX clock on GPIO16.
  - RX sample edge: negative edge, because the P4 TX changes data on the positive edge.

Base commit after reset:

```text
49906a1 hbprobe: add gated RP2350 product validation
```

## Reproduction

TX was explicitly set to low-speed `counter16`:

```text
counter16 1000000 1 1
```

Direct PARLIO raw debug passed:

- Command path: `code/hbprobe/tools/hb_la_parlio_raw_debug.py`
- `--pinmap macos --rx-clk-gpio 16 --rx-sample-edge neg`
- `samples=4096/4096`
- `bad_edges=0`
- This confirms the Mac/P4 wiring and the selected sampling edge for the simple raw path.

Product input-debug passed:

- Command path: `code/hbprobe/tools/hb_la_runtime_format_debug.py`
- Captured length: `32256` bytes.
- Device channel map: identity `logical_to_physical=[0..15]`.
- Counter check: `bad=0`, `ok=True`.
- First decoded samples were natural counter values, for example:

```text
0x19ea 0x19eb 0x19ec 0x19ed ...
```

Formal product PRLE validation still failed:

- Command path:
  - `code/hbprobe/tools/hb_la_product_validate.py`
  - wrapper into `code/hbprobe/tools/hbprobe_bulk.py la-product-capture`
  - product firmware path via `HBPROBE_REQ_LA_START`
- Device-side product status was clean:
  - `direct_origin_valid=1`
  - `direct_origin_offset=0`
  - `direct_completed_blocks=33`
  - `direct_encoded_blocks=33`
  - `raw_overflow=0`
  - `encode_overflow=0`
  - `psram_overflow=0`
- Host USB stream had separate block/header issues in this run:
  - `bad_headers=3`
  - `missing_sequences=1`
  - `resync_bytes=86089`
- The decoded PRLE frames that were available still showed a deterministic byte-phase symptom:

```text
0x492f 0x892f 0xc92f 0x0930 ...
```

For these frames, `rol16(actual, 2)` was 100% continuous over the checked window.

A second product test bypassed live USB stream:

- Called `hbprobe_bulk.la_parlio_rle_psram_bench()` directly with `product_start=True`.
- Used `--psram-readback` behavior only, no `stream_usb`.
- Forced group-raw PRLE frames with `prle_force_group_raw=True`.
- Device-side status:
  - `direct_completed_blocks=9`
  - `direct_encoded_blocks=9`
  - `raw_frame_count=9`
  - `last_raw_mask=0x00ff`
  - `raw_overflow=0`
  - `encode_overflow=0`
  - `psram_overflow=0`
- Read frames again showed the same symptom:

```text
0x2c4e 0x6c4e 0xac4e 0xec4e ...
```

For those frames, identity continuity was `0/63`, while `rol16(actual, 2)` continuity was `63/63`.

The PSRAM readback helper reported missing sequences in this test, but that is a separate host-tool limitation: it scans physical PSRAM blocks `0..N`, while the dual-worker writer partitions blocks, so worker1 blocks can be outside that physical prefix.

## Byte-Offset Diagnosis

The correct product input-debug raw block was decoded with all 8 possible byte offsets.

Result:

```text
offset=0: identity continuity 255/255
offset=1: rol16(actual,2) continuity 255/255
```

This exactly matches the product PRLE frame shape. Therefore the current failure is best described as:

```text
the encoder is receiving product raw blocks whose 8-byte group-major boundary
is effectively at raw_block_base + 1 byte, while the product code submits
raw_block_base.
```

This is a raw group byte-phase issue. It appears as a one-pair/channel-2 rotation when decoded as normal group-major data.

## Code Path Findings

The runtime BitScrambler generator in `code/hbprobe/main/hb_la_input.c` currently uses natural pair order:

```c
const uint32_t output_pair = global_bit / 8U;
const uint32_t logical_pair = output_pair;
```

So the current source is not using the older `dd25c1b` pair pre-rotation expression.

The product input path:

- Allocates `5 * 32256` bytes of internal DMA memory.
- Starts PARLIO receive into that payload with `partial_rx_en=true` and `indirect_mount=false`.
- Starts BitScrambler after the receive is mounted.
- Uses two full payload rings as warmup:

```c
s_direct_warmup_bytes = s_payload_bytes * HB_LA_PRLE_DIRECT_WARMUP_RINGS;
```

The partial callback records the first GDMA node buffer address as `origin_offset`, then later submits fixed raw block bases:

```c
.data = s_payload + block_idx * HB_LA_RAW_BLOCK_BYTES
```

This assumes that the GDMA node address phase and the BitScrambler 8-byte group phase remain identical after circular ring wrap.

The product input-debug path does not validate that assumption. In `debug_capture_only`, it stops after the requested first block and returns before the warmup/submission path is exercised.

The encoder is not creating the rotation in group-raw mode. In `code/hbprobe/main/hb_la_encoder.c`, the all-raw fast path writes the group-raw flag and directly copies the raw block:

```c
memcpy(dst + HB_LA_FRAME_HEADER_BYTES, raw, raw_len);
```

The PC decoder is also not applying a hidden rotation. `decode_prle_pair_frame_to_sigrok_logic()` decodes group-raw payloads with `decode_la_reordered_block()`, and that same natural decoder validates the input-debug raw block.

IDF PARLIO partial callbacks provide the finished GDMA node buffer address, not a logical 8-byte sample-group boundary. The current code derives raw block readiness from those node addresses and byte counts.

## Current Cause Assessment

Most likely cause:

```text
Gate 4 Item 2 is caused by product zero-copy raw ring submission using a raw
block base that is one byte earlier than the actual BitScrambler 8-byte group
boundary after warmup / circular DMA operation.
```

Excluded by current evidence:

- Mac/P4 wiring or RX sample edge: direct raw debug passed.
- Stale firmware: current `origin/main` was built and flashed before testing.
- Host channel map or PRLE decode rotation: product input-debug and PRLE decode use the same natural group-major interpretation, and group-raw PRLE copies bytes directly.
- Encoder transform: forced group-raw mode still shows the symptom, and group-raw is a direct raw `memcpy`.

Not yet proven:

- Whether the one-byte phase shift occurs exactly at PARLIO/GDMA circular ring wrap, BitScrambler continuous output after warmup, or the product submit boundary calculation.
- Whether changing start/delimiter timing can keep the group boundary at `raw_block_base`.
- Whether a deterministic submit phase offset is stable enough to use, if a hardware/driver phase constraint makes it unavoidable.

No compensation was added in host tools, encoder, or BitScrambler mapping.

## Next Plan

1. Add a debug-only product multi-block raw capture that records the exact blocks submitted to the encoder after warmup.
   - It should inspect the same `item.data` pointer and `item.len` passed to `hb_la_encoder_submit_block_from_isr()`.
   - Capture either full raw blocks or a compact fingerprint/first bytes plus offset scoring for several submitted blocks.
   - It must not rotate, skip, or compensate data.

2. Use that debug path to answer the boundary question:
   - Is the first startup block natural but submitted post-warmup blocks offset `+1`?
   - Does the offset appear at the first payload ring wrap, after two warmup rings, or only when encoder submission starts?
   - Is the offset stable at 1 MHz and 40 MHz?

3. Fix only after the debug path proves the failing boundary.
   - Preferred fix is to keep the product raw block base aligned to the real BitScrambler group boundary.
   - Avoid restoring the old pair pre-rotation unless the new debug evidence proves the runtime BitScrambler map itself is the failing boundary; current evidence does not support that.

4. Separately fix or document the PSRAM readback helper limitation for dual-worker block partitioning.
   - Current `read_prle_psram_blocks()` physical-prefix scan can miss worker1 blocks.
   - This is separate from Gate 4 Item 2, but it makes PSRAM-only diagnosis noisier.
