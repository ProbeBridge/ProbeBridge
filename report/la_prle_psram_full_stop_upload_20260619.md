# LA PRLE PSRAM full-stop and drain report - 2026-06-19

## Base

- Base commit: `b42d9df la: stream variable prle blocks over usb`
- Goal: when high-rate PRLE capture produces data faster than USB can drain it, stop capture before the PSRAM block ring is overwritten, then keep uploading already captured blocks to PC.
- Scope: PRLE product path only. Normal LA streaming, RLE/RAW/AUTO policy, RAW pack kernels, BitScrambler program, and USB aggregation policy were not intentionally changed.

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Firmware behavior

The PRLE PSRAM block allocator now treats "PSRAM capture depth exhausted" as a controlled bounded-capture stop instead of an encoder/PSRAM overflow.

New stop threshold:

- `threshold = psram_block_count / 16`
- minimum free blocks: `4`
- maximum free blocks: `16`
- for the tested 8 MB / 16 KB block ring, threshold is `16` free blocks

When free blocks reach the threshold, firmware records a full-stop event and requests stop from task context:

- `psram_full_stop_requested`
- `psram_full_stop_reason`
  - `1`: high-water stop
  - `2`: no free block
- `psram_full_stop_threshold_blocks`
- `psram_full_stop_free_count`
- `psram_full_stop_ready_count`
- `psram_full_stop_inflight_count`
- `psram_full_stop_sequence_low`
- `psram_full_stop_block_index`

After full-stop is requested, failed block acquisition caused by the controlled stop no longer increments:

- `psram_overflow`
- `psram_block_overflow_count`
- `last_error`

This keeps the status distinction clear:

- bounded full: valid capture stopped because local capture depth was reached
- capture overflow: front-end/encoder/PSRAM/USB transport error

## Host behavior

`hbprobe_bulk.py` now parses the extended PRLE benchmark status and classifies results as:

- `streaming_live`: no fatal overflow and PSRAM depth was not exhausted
- `bounded_full`: no fatal overflow, but `psram_full_stop_requested=1`
- `capture_overflow`: raw/encode/PSRAM block/header/USB transfer failure, or capture did not finish

The PRLE command prints:

- full-stop reason and watermarks
- sequence/block where full-stop was requested
- final result class
- completed USB stream bytes

`la-capture-auto` also exposes `psram_full_stop` in its summary and maps bounded full to "capture depth exceeded".

## Build and flash

- `git diff --check`: pass
- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `idf.py build` via `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`: pass
- Last build size: `hbprobe.bin` about `0x908f0`; app partition free about `0x6f710`
- Flash to local ESP32-P4 via USB Serial/JTAG workflow: pass. The workflow still shows the known post-reset esptool read warning after clearing force-download, but `la-status` succeeds afterward.

## Tests

Pattern source was started with 40 MHz hardware counter pattern and external RX clock on GPIO16.

### PRLE 40 MHz, short stream

Command shape:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge pos \
  --sample-rate 40000000 --active-channels 16 --seconds 0.2 \
  --payload-bytes 193920 --psram-buffer-bytes 8388608 \
  --stream-usb --stream-ep-count 2 \
  --stream-chunk-size 65024 --stream-timeout-ms 1000 \
  --stream-drain-seconds 3 --no-active-status-poll \
  --prle-async-stream --async-depth 4 \
  --timeout-ms 15000 --quiet
```

Result:

| Field | Value |
| --- | ---: |
| result class | `streaming_live` |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| psram_block_overflow_count | 0 |
| psram_full_stop_requested | 0 |
| direct_completed/direct_encoded | 495 / 495 |
| USB submit/complete | 495 / 495 |
| host blocks | 495 |
| sorted sequence errors | 0 |
| duplicate blocks | 0 |

### PRLE 40 MHz, bounded full

Command shape was the same as above with `--seconds 1.0`, `--stream-drain-seconds 5`, and `--timeout-ms 20000`.

Final result:

| Field | Value |
| --- | ---: |
| result class | `bounded_full` |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| psram_block_overflow_count | 0 |
| psram_block_header_error_count | 0 |
| last_error | 0 |
| psram_full_stop_requested | 1 |
| psram_full_stop_reason | 1 |
| psram_full_stop_threshold_blocks | 16 |
| full-stop free/ready/inflight | 16 / 492 / 2 |
| full-stop sequence | 2385 |
| full-stop block index | 335 |
| direct_completed/direct_encoded | 2377 / 2377 |
| frame_count | 2375 |
| USB submit/complete | 2375 / 2375 |
| USB claim/xfer/stale failures | 0 / 0 / 0 |
| host payload bytes | 19,674,500 |
| host blocks | 2375 |
| sorted sequence errors | 0 |
| duplicate blocks | 0 |

Interpretation: the capture stopped before PSRAM overwrite, and the PC drained every completed block without sequence loss. This is the intended bounded high-rate product behavior when compression ratio or USB drain rate is insufficient for continuous streaming.

### Normal 5 MHz streaming regression check

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 --seconds 0.3 --timeout-ms 10000 --quiet
```

Result:

| Field | Value |
| --- | ---: |
| rx_overflow | 0 |
| comp_overflow | 2 |
| usb_overflow | 0 |
| raw_ring_high_watermark | 3 |
| comp_ring_high_watermark | 32 |
| raw_direct_pack_avg/max | 67 / 118 us |
| frames | 1501 |

This path is the older normal streaming encoder/queue path, not the PRLE bounded-full path changed here. It still needs a separate investigation because a small comp-ring overflow can occur even at 5 MHz. This patch does not claim to fix normal streaming.

## Product conclusion

The PRLE path now has the product behavior needed for high-rate bounded capture:

1. If compressed data stays below USB drain rate, it streams live.
2. If compressed data exceeds USB drain rate but PSRAM still has room, it keeps capturing into PSRAM.
3. If PSRAM capture depth approaches exhaustion, capture stops cleanly and the device continues uploading preserved blocks.
4. PC can distinguish this expected bounded-full condition from a real capture overflow.

## Remaining work

- Investigate normal 5 MHz streaming `comp_overflow=2` separately.
- Add a product-facing `la-capture-auto` default path that selects PRLE bounded capture for high-rate modes and reports bounded-full clearly.
- Add sample continuity validation on decoded PRLE data beyond block sequence checks.
