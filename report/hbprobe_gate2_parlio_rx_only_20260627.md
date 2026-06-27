# HBProbe Gate 2 PARLIO RX-only counter16 validation - 2026-06-27

## Scope

Gate 2 validates the raw PARLIO RX path before BitScrambler and before the
encoder. The test uses the external TX clock so the RX sample timing is locked
to the ESP32-P4 TX testbench counter source.

No offset, rotate, or compensation preprocessing was applied.

## Test Setup

- HBProbe RX firmware path: `hb_la_parlio_raw_debug.c`
- Host tool: `code/hbprobe/tools/hb_la_parlio_raw_debug.py`
- Host tool is independent and does not import `hbprobe_bulk.py`.
- TX pattern: `counter16`
- TX data drive: `1`
- TX clock drive: `1`
- RX clock: external
- macOS RX clock GPIO: `16`
- RX sample edge: negative
- Captured samples per run: `65536`
- Captured bytes per run: `131072`
- Raw block size used by host analysis: `32256` bytes, `16128` samples

## Commands

1 MHz TX:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern counter16 --frequency-hz 1000000 --data-drive 1 --clk-drive 1
```

1 MHz RX-only capture:

```sh
python3 code/hbprobe/tools/hb_la_parlio_raw_debug.py \
  --sample-rate-hz 1000000 \
  --samples 65536 \
  --pinmap macos \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --pattern counter16 \
  --raw-output artifacts/gate4_mac/parlio_raw_debug_20260627/raw_only_counter16_1mhz.raw \
  --json-output artifacts/gate4_mac/parlio_raw_debug_20260627/raw_only_counter16_1mhz.json
```

40 MHz TX:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern counter16 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
```

40 MHz RX-only capture:

```sh
python3 code/hbprobe/tools/hb_la_parlio_raw_debug.py \
  --sample-rate-hz 40000000 \
  --samples 65536 \
  --pinmap macos \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --pattern counter16 \
  --raw-output artifacts/gate4_mac/parlio_raw_debug_20260627/raw_only_counter16_40mhz.raw \
  --json-output artifacts/gate4_mac/parlio_raw_debug_20260627/raw_only_counter16_40mhz.json
```

## Results

### 1 MHz

- Captured: `65536 / 65536` samples
- Captured bytes: `131072`
- Partial callbacks: `33`
- Partial callback size: min `4032`, max `4032`
- Overflow: `0`
- Last error: `0x00000000`
- Counter check: `65535` checked edges, `0` bad edges
- Raw block analysis:
  - block 0: `16128` samples, `0 / 16127` bad edges
  - block 1: `16128` samples, `0 / 16127` bad edges
  - block 2: `16128` samples, `0 / 16127` bad edges
  - block 3: `16128` samples, `0 / 16127` bad edges
  - block 4 tail: `1024` samples, `0 / 1023` bad edges
- Block boundaries:
  - `0 -> 1`: OK
  - `1 -> 2`: OK
  - `2 -> 3`: OK
  - `3 -> 4`: OK

### 40 MHz

- Captured: `65536 / 65536` samples
- Captured bytes: `131072`
- Partial callbacks: `33`
- Partial callback size: min `4032`, max `4032`
- Overflow: `0`
- Last error: `0x00000000`
- Counter check: `65535` checked edges, `0` bad edges
- Raw block analysis:
  - block 0: `16128` samples, `0 / 16127` bad edges
  - block 1: `16128` samples, `0 / 16127` bad edges
  - block 2: `16128` samples, `0 / 16127` bad edges
  - block 3: `16128` samples, `0 / 16127` bad edges
  - block 4 tail: `1024` samples, `0 / 1023` bad edges
- Block boundaries:
  - `0 -> 1`: OK
  - `1 -> 2`: OK
  - `2 -> 3`: OK
  - `3 -> 4`: OK

## Conclusion

The PARLIO RX-only path captured continuous `counter16` samples at both
1 MHz and 40 MHz with external RX clock and negative-edge sampling. The raw
sample stream is continuous across multiple raw-block boundaries.

This result narrows the next investigation step to the BitScrambler path or
later stages, not the raw PARLIO RX sampling path.

## Notes

- The current raw debug device path uses external PARLIO clock source and does
  not start BitScrambler or encoder.
- The previously noted `.free_clk` difference was not changed in this gate,
  because this gate intentionally keeps the current external-clock debug path
  stable while validating raw data correctness.
