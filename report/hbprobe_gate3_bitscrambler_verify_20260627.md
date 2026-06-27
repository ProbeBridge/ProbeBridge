# HBProbe Gate 3 PARLIO RX to BitScrambler validation - 2026-06-27

## Scope

Gate 3 validates `PARLIO RX -> BitScrambler` before the encoder. The test uses
external TX clock, `counter16`, all 16 channels enabled, and all channels in RAW
mode.

No offset, rotate, phase shift, byte skip, or other host-side compensation was
used.

## Test Setup

- Device debug path: `code/hbprobe/main/hb_la_bs_verify.c`
- Host tool: `code/hbprobe/tools/hb_la_bs_verify.py`
- Host tool does not import `hbprobe_bulk.py`
- TX pattern: `counter16`
- TX data drive: `1`
- TX clock drive: `1`
- RX clock: external
- macOS RX clock GPIO: `16`
- RX sample edge: negative
- Enabled mask: `0xffff`
- RAW mask: `0xffff`
- Captured samples per run: `65536`
- Captured bytes per run: `131072`

## Failure Evidence

After reflashing current source, the old fixed-EOF BS verify path still failed at
the first raw-block boundary:

- First bad sample: `16124`, which is the final 4 samples of the first
  `32256` byte raw block.
- Local decoded samples:
  - sample `16120`: `0x09f7`, expected `0x09f7`
  - sample `16121`: `0x09f8`, expected `0x09f8`
  - sample `16122`: `0x09f9`, expected `0x09f9`
  - sample `16123`: `0x09fa`, expected `0x09fa`
  - sample `16124`: `0x0003`, expected `0x09fb`
  - sample `16125`: `0x0000`, expected `0x09fc`
  - sample `16126`: `0x0001`, expected `0x09fd`
  - sample `16127`: `0x0002`, expected `0x09fe`
- The raw byte group at byte offset `32248` was corrupted by the fixed EOF
  boundary.

This proved the failing boundary was not PARLIO raw sampling and not a channel
map mismatch. Gate 2 had already validated PARLIO RX-only continuity. Gate 3
map check also passed with `logical_to_physical = 0..15`.

## Root Cause

The BS verify debug path had drifted from the product input path:

- It used fixed `eof_data_len = HB_LA_RAW_BLOCK_BYTES`, which can cut the
  BitScrambler output stream at a raw-block boundary.
- It started BitScrambler and the PARLIO delimiter before the receive DMA
  transaction was mounted.
- It used external-clock `.free_clk = 0`, unlike the current product input path
  and raw debug path.

The fixed EOF boundary was the decisive failure. After aligning start order and
then changing BS verify to continuous EOF, the same no-compensation counter test
passed.

## Code Change

Changed `hb_la_bs_verify.c` so the debug path matches the current product input
path:

- Set BS verify EOF to continuous mode (`eof=0`).
- Use the same private soft-delimiter prefix patch already used by
  `hb_la_input.c`, because the public soft-delimiter constructor rejects
  `eof_data_len=0`.
- Configure/load/reset BitScrambler first, but do not start it yet.
- Enable PARLIO, mount `parlio_rx_unit_receive()`, then start BitScrambler, then
  start the delimiter.
- Use `.free_clk = 1` so the PARLIO receive clock is enabled around the mounted
  transaction rather than starting before DMA readiness.

## Validation

Build:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Flash:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

1 MHz:

```sh
python3 code/hbprobe/tools/hb_la_bs_verify.py \
  --sample-rate-hz 1000000 \
  --frequency-hz 1000000 \
  --samples 65536 \
  --pinmap macos \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --enabled-mask 0xffff \
  --raw-mask 0xffff \
  --pattern counter16 \
  --tx-pattern counter16 \
  --data-drive 1 \
  --clk-drive 1 \
  --discard-samples 0 \
  --raw-output artifacts/gate4_mac/bs_verify_20260627/bs_counter16_1mhz_eof0.raw \
  --json-output artifacts/gate4_mac/bs_verify_20260627/bs_counter16_1mhz_eof0.json
```

Result:

- Captured: `65536 / 65536` samples
- Captured bytes: `131072`
- Partial callbacks: `33`
- Partial callback size: min `4032`, max `4032`
- Overflow: `0`
- Last error: `0x00000000`
- Counter check: `65536` checked samples, `0` bad samples
- Raw block boundaries: all OK

40 MHz:

```sh
python3 code/hbprobe/tools/hb_la_bs_verify.py \
  --sample-rate-hz 40000000 \
  --frequency-hz 40000000 \
  --samples 65536 \
  --pinmap macos \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --enabled-mask 0xffff \
  --raw-mask 0xffff \
  --pattern counter16 \
  --tx-pattern counter16 \
  --data-drive 1 \
  --clk-drive 1 \
  --discard-samples 0 \
  --raw-output artifacts/gate4_mac/bs_verify_20260627/bs_counter16_40mhz_eof0.raw \
  --json-output artifacts/gate4_mac/bs_verify_20260627/bs_counter16_40mhz_eof0.json
```

Result:

- Captured: `65536 / 65536` samples
- Captured bytes: `131072`
- Partial callbacks: `33`
- Partial callback size: min `4032`, max `4032`
- Overflow: `0`
- Last error: `0x00000000`
- Counter check: `65536` checked samples, `0` bad samples
- Raw block boundaries: all OK

## Conclusion

Gate 3 passes at both 1 MHz and 40 MHz with external RX clock and negative-edge
sampling. `PARLIO RX -> BitScrambler` produces continuous group-major samples
across multiple raw-block boundaries with no host-side compensation.
