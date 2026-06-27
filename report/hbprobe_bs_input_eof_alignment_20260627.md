# HBProbe BS Input EOF Alignment Check - 2026-06-27

## Goal

Verify whether fixed-length PARLIO EOF can be kept if the EOF length is treated
as the BitScrambler input length, with the BS program using upstream/read EOF
accounting.

## Current BS Unit Assumption

For the current 16-channel identity/debug path, the runtime BS program processes:

- input: 4 PARLIO RX samples = `4 * 16 bit = 64 bit = 8 bytes`
- output: `4s * 16 logical lanes = 64 bit = 8 bytes`

So the fixed EOF length must be a multiple of 8 bytes. The current raw sample
block already satisfies this:

```text
HB_LA_RAW_BLOCK_BYTES = 32256
32256 / 8 = 4032 BS input groups
32256 / 2 = 16128 16-bit samples
```

The important distinction is that `eof_data_len` is on the PARLIO/BS input side.
If using BS EOF accounting, the BS program header should use `eof_on upstream`
for this model. The production input path was not changed in this step because
the validation below still failed.

## Code Changes

- Extended `hb_la_bs_standalone_debug` with configurable BS EOF mode, EOF byte
  length, prefetch mode, start order, and program shape.
- Added BS RX control/state snapshots to the standalone debug info path.
- Updated `hb_la_bs_standalone_debug.py` to drive these options directly without
  importing `hbprobe_bulk.py`.
- Removed the temporary `frame_eof stop` experiment before committing this
  report; this run only evaluates fixed-length EOF.

## Tests

All tests used the Mac pin map, external RX clock GPIO 16, falling-edge sample,
`counter16` TX pattern, 1 MHz clock, 16 channels enabled/raw, and no offset or
rotation compensation.

| Case | Result |
| --- | --- |
| `pipeline`, `prefetch=1`, `eof_on=upstream`, `eof_bytes=32256`, `65536` samples | Failed: `first_bad_sample=16124`, `bad_samples=49412` |
| `explicit-read`, `eof_on=upstream`, `eof_bytes=32256`, `65536` samples | Failed: `first_bad_sample=16124`, `bad_samples=49412` |
| `pipeline`, `prefetch=1`, `eof_on=upstream`, `eof_bytes=32264`, `65536` samples | Failed: `first_bad_sample=16128`, `bad_samples=49407` |
| `pipeline`, `prefetch=1`, `eof_on=upstream`, `eof_bytes=32264`, first `16128` samples only | Passed: `bad_samples=0` |

Artifacts:

- `artifacts/gate4_mac/bs_boundary_20260627/current_pf1_up_inputeof_32256_retest.json`
- `artifacts/gate4_mac/bs_boundary_20260627/current_explicit_up_inputeof_32256.json`
- `artifacts/gate4_mac/bs_boundary_20260627/current_pf1_up_inputeof_32264.json`
- `artifacts/gate4_mac/bs_boundary_20260627/current_pf1_up_inputeof_32264_firstblock.json`

Build verification:

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
- Result: passed, `hbprobe.bin` size `0x77270`
- Warnings were the existing unused symbols in `main.c`.

## Conclusion

`32256` bytes is already aligned to the BS 8-byte input unit, and changing the BS
header to `eof_on upstream` is not sufficient. The first bad sample at `16124`
is exactly the start of the final 8-byte group in a `32256`-byte block:

```text
16128 samples/block - 4 samples/group = 16124
```

Adding an 8-byte input guard (`eof_bytes=32264`) makes the first `32256` bytes
of output valid, but it only moves the failure to the next block boundary in a
continuous capture. That is not directly usable as a zero-copy continuous raw
sample block stream unless a carry/guard policy is added.

Encoder-side skipping of EOF events is therefore not enough if the BS output
bytes at the boundary are already wrong. The next design choice is either:

- keep fixed EOF and add an explicit 8-byte input guard/carry rule between raw
  blocks, or
- avoid frame EOF at raw block boundaries and use DMA descriptor/block boundaries
  only for software slicing.
