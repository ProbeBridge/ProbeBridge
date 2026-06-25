# LA PARLIO RX Legacy Direct Path Restore - 2026-06-25

## Goal

Make the refactored LA input path match the pre-refactor product PRLE direct
PARLIO RX behavior for the items identified during review:

- parameterized PARLIO RX creation;
- runtime direct payload block count;
- PRLE direct start order;
- BitScrambler start order;
- direct block origin algorithm.

## Changes

- Restored the old `create_parlio()` shape in `hb_la_input.c`:
  - caller passes sample rate, max receive size, EOF length, data width,
    external-clock flag, clock GPIO, and sample edge;
  - `max_recv_size` is cache-line aligned;
  - `eof_data_len` is clamped to `max_recv_size`.
- Kept the old RX start order:
  - build/start BitScrambler;
  - enable PARLIO RX;
  - start soft delimiter;
  - call `parlio_rx_unit_receive()`.
- Kept the old BitScrambler order:
  - new, enable, load program, reset, start.
- Added runtime direct payload sizing:
  - default request remains 5 blocks;
  - selector 5 now accepts 2..5 x 32256-byte direct payloads;
  - allocation tries the requested block count and falls back down to 2 blocks,
    matching the old direct-worker allocation strategy.
- Direct block origin logic remains the old first-`edata->data` based algorithm;
  no byte-phase repair was added in this change.

## Verification

Build:

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
  passed.

Flash:

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`
  passed; the helper still prints the known ROM read-mem reconnect warning before
  app status returns.

Input-only BitScrambler readback:

```bash
tb-send "static16 0xa55a 1000000 1 1"
hbprobe_bulk.py la-debug-reorder \
  --sample-rate 1000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --expected-static-mask 0xa55a \
  --auto-byte-offset
```

Result:

- `raw byte offset: 1`
- decoded preview: `0xa55a 0xa55a 0xa55a 0xa55a`
- static mask check passed over 16124 samples.

PRLE direct 2-block payload:

```bash
hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 1000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --payload-bytes 64512 \
  --target-bytes 64512 \
  --psram-buffer-bytes 1048576 \
  --psram-readback \
  --enabled-channels 0xffff \
  --prle-force-group-raw
```

Result:

- `raw_block_count=2`
- `direct_payload_bytes=64512`
- `direct_block_count=2`
- `direct_completed_blocks=2`
- `direct_encoded_blocks=2`
- `raw_overflow=0`, `encode_overflow=0`, `psram_overflow=0`

## Notes

This change intentionally does not fix the byte-phase issue observed by direct
raw readback. It first restores the pre-refactor PARLIO RX operating model so
future byte-phase diagnosis is not mixed with refactor drift.
