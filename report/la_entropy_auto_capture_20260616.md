# LA Entropy Auto Capture

Date: 2026-06-16

Base commit: `1ec01de la: add protocol batch test harness`

## Goal

Finish the high-entropy capture workflow without changing the normal LA streaming hot path. The product direction remains:

- low-entropy or protocol-like waveforms: 2ch-pair u64 PRLE, streamed from PSRAM blocks over LA EP IN
- high-entropy waveforms: bounded direct-PSRAM raw-buffer capture, then read the valid captured window after stop

## Files changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added `la-capture-auto`.

Flow:

1. Run a short direct-internal-pair PRLE entropy probe.
2. Treat the signal as high entropy when any of these is true:
   - probe overflow is reported
   - no probe frames are produced
   - any PRLE frame falls back to RAW
   - `compression_ratio_x1000 <= --entropy-threshold-x1000`
3. High entropy path:
   - calls existing `la-capture-raw-buffer`
   - uses direct PSRAM raw-memory capture
   - does not run encode/RLE/RAW pack during capture
   - supports `--read-all` to read back the whole valid bounded payload window after stop
4. Low entropy path:
   - keeps `direct-internal-pair`
   - forces PRLE USB streaming
   - preserves the 2ch-pair u64 PRLE scheme as the product path

New options:

- `--entropy-probe-bytes`, default `1048576`
- `--entropy-threshold-x1000`, default `1500`
- `--read-all`, for raw-buffer readback

`la-capture-raw-buffer` itself keeps its previous default behavior. It only reads all valid bytes when `--read-all` is specified.

## Example commands

High-entropy bounded raw-buffer capture with full readback:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --seconds 0.05 \
  --payload-bytes 4194304 \
  --target-bytes 4128768 \
  --rx-bytes 32768 \
  --read-all \
  --read-window first \
  --output capture/high_entropy_40m.raw \
  --sr-output capture/high_entropy_40m.sr \
  --quiet
```

Low-entropy PRLE stream:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --seconds 0.05 \
  --target-bytes 4194304 \
  --prle-output capture/low_entropy_40m.prle \
  --sr-output capture/low_entropy_40m.sr \
  --quiet
```

## Verification

Host-side checks:

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: PASS
- `code/hbprobe/tools/hbprobe_bulk.py --help`: PASS, `la-capture-auto`, `--read-all`, and entropy options are visible

Hardware test:

- Not run in this step. The board still enumerates as `/dev/cu.usbmodem11101`, and the CMSIS-DAP/LA USB device `0d28:0205` is not present:
  - `code/hbprobe/tools/hbprobe_bulk.py la-status` reports `device 0d28:0205 not found`.

## Notes

This patch intentionally does not modify:

- normal LA streaming
- RLE/RAW/AUTO streaming policy
- RAW pack kernels
- BitScrambler code
- USB aggregation policy
- firmware hot path

## Remaining Work

- Task0: hardware retest of the 44us gap after the board exits ROM/download mode.
- Task2: run real high-entropy and low-entropy auto-capture validation on hardware.
- Task3: implement and validate the 12-bit counter source/check.
