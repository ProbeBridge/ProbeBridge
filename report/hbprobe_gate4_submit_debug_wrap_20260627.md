# HBProbe Gate 4 Submit-Debug Raw Block Wrap

Date: 2026-06-27

## Scope

Gate 4 verifies the rebuilt product LA input path:

`PARLIO RX -> BitScrambler -> continuous raw sample blocks`

The check is intentionally pre-encoder. It verifies that submitted raw blocks are natural offset-0 group-major counter16 data, that raw block boundaries are continuous, and that the 5-slot raw ring wraps without a sample discontinuity. No offset, rotate, phase, or delimiter compensation is applied by the host tool.

## Root Cause Found

The earlier 5-block submit-debug failure was a debug readback artifact, not a PARLIO or BitScrambler data-path fault.

The old submit-debug path captured exactly 5 blocks from a 5-slot DMA raw ring, then read those same ring slots after stopping. With an external TX clock still running, the next DMA round could begin overwriting slot 0 before the host readback, so a small part of block 0 could contain later samples. This matched the observed symptom: only block 0 had a local corruption while block-to-block sequence metadata and later blocks were otherwise consistent.

The fix is debug-only: when submit-debug requests at least the ring depth, the ISR records metadata and queues the block to a copy task. The task cache-syncs the DMA block and copies it into an independent capture buffer before the ring slot can be reused. Normal product input and encoder submission do not use this copy buffer.

## Code Changes

- `code/hbprobe/main/hbprobe_usb.h`
  - Added `HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS = 8`.
  - Expanded submit-debug metadata arrays from 5 to 8 entries.

- `code/hbprobe/main/hb_la_input.c`
  - Added submit-debug copy capture task and queue.
  - Requests below raw ring depth still use the old zero-copy ring readback.
  - Requests at or above raw ring depth use an independent copy buffer, allowing 5-slot wrap verification.
  - Submit-debug start now allows up to 8 captured blocks.

- `code/hbprobe/main/hbprobe_la.c`
  - Submit-debug config accepts up to 8 blocks.

- `code/hbprobe/tools/hb_la_submit_debug.py`
  - Parses 8 metadata entries.
  - Adds cross-block counter16 boundary checks.
  - Pass/fail still requires natural offset-0 decode; offset scores remain diagnostic only.

- `code/hbprobe/tools/hb_la_bs_verify.py`
  - Host-side diagnostic enhancement from the previous Gate 3 work: reports raw-block-level counter16 checks and boundaries for BitScrambler verify captures.

## Validation

Build:

```sh
cd code/hbprobe
. /Users/franklong/esp/esp-idf/export.sh
idf.py build
```

Result: PASS. Existing unrelated `main.c` unused-symbol warnings remain.

Flash:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current --baud 460800
```

Result: PASS. HBProbe re-entered application mode and `la-status` responded.

TX status:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-send status --read-seconds 0.8
```

Result: PASS. TX testbench firmware responds; default and commanded drive are data=1, clk=1.

1MHz wrap verification:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 1000000 --data-drive 1 --clk-drive 1

python3 code/hbprobe/tools/hb_la_submit_debug.py \
  --sample-rate-hz 1000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --blocks 8 --bytes-per-block 32256 \
  --raw-output artifacts/gate4_mac/submit_debug_20260627/submit_8blocks_1mhz_copy.raw \
  --json-output artifacts/gate4_mac/submit_debug_20260627/submit_8blocks_1mhz_copy.json
```

Result: PASS.

- Captured: 8/8 blocks, 258048 bytes.
- PARLIO callback chunks: 4032/4032 bytes.
- Raw block sequence: `0,1,2,3,4,0,1,2`.
- Every block: `natural_bad=0/16127`.
- Every boundary: PASS, including raw ring wrap `4->0`.

40MHz hot-path validation:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000 --data-drive 1 --clk-drive 1

python3 code/hbprobe/tools/hb_la_submit_debug.py \
  --sample-rate-hz 40000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --blocks 4 --bytes-per-block 32256 \
  --raw-output artifacts/gate4_mac/submit_debug_20260627/submit_4blocks_40mhz.raw \
  --json-output artifacts/gate4_mac/submit_debug_20260627/submit_4blocks_40mhz.json
```

Result: PASS.

- Captured: 4/4 blocks, 129024 bytes.
- PARLIO callback chunks: 4032/4032 bytes.
- Raw block sequence: `0,1,2,3`.
- Every block: `natural_bad=0/16127`.
- Every boundary: PASS.

## Notes And Pitfalls

- The 8-block copy capture is a debug verification tool, not a performance path. It should not be used to measure 40MHz hot-path timing.
- The 40MHz check intentionally uses 4 blocks so it does not trigger copy capture and remains close to the product input hot path.
- External RX clock is used for these validations: RX clock GPIO16, RX sample edge neg. The TX changes data on the rising edge.
- No host-side data alignment compensation was used. Any future mismatch should be treated as a root-cause investigation item, not patched with offset or rotation.

## Next Gate

Gate 4 input continuity is verified. Wait for manual confirmation before moving to the next planned item.
