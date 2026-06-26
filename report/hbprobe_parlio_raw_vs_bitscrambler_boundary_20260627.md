# HBProbe PARLIO Raw vs BitScrambler Boundary Check - 2026-06-27

## Scope

Retest the LA input path with `counter16` while explicitly separating:

- `PARLIO RX only`, before BitScrambler.
- `PARLIO RX -> dynamic BitScrambler`, before encoder/product PRLE.

The goal was to determine whether the raw sample block boundary problem starts
in PARLIO RX/GDMA or after BitScrambler is attached.

Constraints followed:

- Debug/validation host scripts do not import or call `hbprobe_bulk.py`.
- No offset, rotate, discard, or compensation was applied to produce a pass.
- Offset checks on BitScrambler output were diagnostic only.
- TX was ESP32-P4 testbench `counter16 1000000 1 1`.
- RX was the Mac pinmap, external RX clock GPIO16, negative sample edge.

## Code Changes

PARLIO raw-only debug:

- `code/hbprobe/main/hb_la_parlio_raw_debug.c`
  - Increased raw-only debug max/default capture to `65536` samples.
  - Changed capture to `partial_rx_en=true`.
  - Set soft delimiter EOF to `HB_LA_RAW_BLOCK_BYTES` (`32256` bytes).
  - Added partial callback statistics to `hbprobe_la_parlio_raw_debug_info_t`.
  - Kept captured payload available after stop-task completion so the host can
    read it, then frees the payload on explicit `CLEAR`.

Host debug tools:

- `code/hbprobe/tools/hb_la_parlio_raw_debug.py`
  - Removed `hbprobe_bulk.py` dependency.
  - Added per-`32256`-byte raw block continuity checks and boundary checks.
- `code/hbprobe/tools/hb_la_bs_standalone_debug.py`
  - Removed `hbprobe_bulk.py` dependency.
- `code/hbprobe/tools/hb_la_bs_verify.py`
  - Removed `hbprobe_bulk.py` dependency.

Debug memory hygiene:

- `hb_la_parlio_raw_debug.c`, `hb_la_bs_standalone_debug.c`, and
  `hb_la_bs_verify.c` now release their large internal DMA payload buffers on
  debug `CLEAR` or start-error cleanup.
- This fixes the observed pitfall where a prior raw-only capture retained about
  192 KB of internal DMA memory and made a later BS standalone start fail with a
  USB control STALL.

## Verification

Build:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result:

- Build passed.
- Existing `main.c` unused warnings remain.

Flash:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result:

- Flash passed.
- Final `la-status` returned successfully.

TX setup:

```text
counter16 1000000 1 1
```

## PARLIO RX Only Result

Command:

```text
python3 code/hbprobe/tools/hb_la_parlio_raw_debug.py \
  --sample-rate-hz 1000000 \
  --samples 65536 \
  --pinmap macos \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --pattern counter16 \
  --raw-output artifacts/gate4_mac/parlio_raw_counter16_1mhz_65536_final.raw \
  --json-output artifacts/gate4_mac/parlio_raw_counter16_1mhz_65536_final.json
```

Result:

```text
samples=65536/65536
bytes=131072
partial=4032/4032 callbacks=33
pattern_check bad_edges=0/65535
raw_block0 bad=0/16127
raw_block1 bad=0/16127
raw_block2 bad=0/16127
raw_block3 bad=0/16127
raw_block4 tail bad=0/1023
raw_boundary 0->1 ok=1
raw_boundary 1->2 ok=1
raw_boundary 2->3 ok=1
raw_boundary 3->4 ok=1
```

This covers four full `32256`-byte raw sample blocks plus a tail segment. The
raw `counter16` stream is continuous inside every block and across every block
boundary.

## PARLIO RX -> BitScrambler Result

Command:

```text
python3 code/hbprobe/tools/hb_la_bs_standalone_debug.py \
  --sample-rate-hz 1000000 \
  --samples 65536 \
  --pinmap macos \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --enabled-mask 0xffff \
  --raw-mask 0xffff \
  --pattern counter16 \
  --raw-output artifacts/gate4_mac/bs_standalone_counter16_1mhz_65536_final.raw \
  --json-output artifacts/gate4_mac/bs_standalone_counter16_1mhz_65536_final.json
```

Result:

```text
samples=65536/65536
bytes=131072
map_check pass=true
logical_to_physical=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
pattern_check bad_samples=49412/65536
first_bad_sample=16124
```

Diagnostic per-block phase check:

```text
block0 best_offset=0 best_bad=2/16127 first_bad=16124
block1 best_offset=7 best_bad=0/16123 offset0_bad=16127/16127
block2 best_offset=7 best_bad=0/16123 offset0_bad=16127/16127
block3 best_offset=7 best_bad=0/16123 offset0_bad=16127/16127
block4 best_offset=7 best_bad=0/1019  offset0_bad=1023/1023
```

The BitScrambler output starts naturally, then fails at the end of the first
`32256`-byte raw sample block. Later raw-block-sized windows are internally
continuous only when decoded from byte offset 7. No offset correction was used
for pass/fail.

## Conclusion

The `PARLIO RX only` path is not the source of the block boundary corruption.
With BitScrambler bypassed, the raw 16-bit `counter16` stream is continuous
across multiple `32256`-byte raw sample blocks.

The failure appears after BitScrambler is attached:

- Channel map is not the cause; the BS standalone map is identity and passes
  `map_check`.
- PARLIO RX sample edge and wiring are not the cause in this test; raw-only
  passes with the same external clock and negative-edge sampling.
- The failing boundary is BitScrambler output phase / BitScrambler-PARLIO attach
  behavior around the raw-block EOF/continuous receive boundary.

Next investigation should inspect the dynamic BitScrambler program and its
continuous RX attachment behavior around `HB_LA_RAW_BLOCK_BYTES` EOF boundaries,
not the encoder or host PRLE decoder.
