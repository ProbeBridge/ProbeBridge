# LA PRLE Host Decode Report - 2026-06-16

## Scope

Completed item 2: PC-side PRLE receive/decode with sequence checks.

This change does not modify firmware, USB aggregation, PRLE frame protocol, RLE policy, PARLIO mode, or normal LA streaming. It only extends `code/hbprobe/tools/hbprobe_bulk.py`.

## Base

- Base commit: `a2aece0 la: stream prle psram blocks over usb`
- Changed file:
  - `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added host decoding for streamed fixed-size PRLE PSRAM blocks:

- Parses outer PRLE block header:
  - magic `0x424c5250`
  - block sequence
  - payload length
  - frame count
  - sample rate and channel mask
- Stores streamed blocks by block sequence when decode/output is requested.
- Adds sorted block sequence continuity checks:
  - read-order `sequence_errors`
  - sorted-order `sorted_sequence_errors`
  - duplicate sequence count
- Parses inner PRLE pair frame:
  - magic `0x3150525a`
  - 48-byte frame header
  - pair mask
  - sample count
  - payload length
- Parses 12-byte channel headers:
  - pair index
  - encoding
  - initial level
  - aux word size
  - encoded length
  - run count
- Decodes `WORD_RLE` pair payload:
  - one record is little-endian `u64` value plus uint32 LEB128 run length
  - each `u64` covers 8 groups x 4 samples = 32 samples for one 2-channel pair
  - output is restored into sigrok `unitsize=2`, 16-channel logic samples

New command options for `la-parlio-rle-psram-bench`:

- `--prle-output <file>` writes streamed fixed-size PRLE blocks in sequence order.
- Existing `--sr-output <file>` now writes decoded sigrok `.sr` for this command when used with `--stream-usb`.
- Existing `--sigrok-decode` can be used after `.sr` generation.

## Validation

Syntax check:

```text
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
PASS
```

Hardware smoke test:

```text
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 5000000 \
  --target-bytes 12582912 \
  --psram-buffer-bytes 2097152 \
  --payload-bytes 196608 \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-drain-seconds 1.0 \
  --timeout-ms 10000 \
  --stream-timeout-ms 100 \
  --prle-output /tmp/hbprobe_prle_blocks.bin \
  --sr-output /tmp/hbprobe_prle_decode.sr \
  --quiet
```

Result:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
usb_stream_submit/complete=2/2
usb_stream_claim/xfer/stale=0/0/0
host reads=2
host blocks=2
payload_bytes=86016
bad_headers=0
sequence_errors=0
sorted_sequence_errors=0
duplicates=0
decoded blocks=2
decoded frames=384
decoded samples=6291456
decoded sample_rate=5000000
```

Output files:

```text
/tmp/hbprobe_prle_blocks.bin  127 KiB
/tmp/hbprobe_prle_decode.sr    12 MiB
```

Sigrok compatibility check:

```text
sigrok-cli -i /tmp/hbprobe_prle_decode.sr --show
Samplerate: 5000000
Channels: 16
Logic unitsize: 2
Logic sample count: 6291456
```

The `.sr` logic data size is `12582912` bytes, matching `6291456 samples * 2 bytes/sample`.

## Notes

- Dual EP read order is still reported separately. The decoded `.sr` is generated from sorted block sequence order.
- This decoder currently targets the production PRLE direct-internal-pair frame format, not the older per-channel RLE/raw fallback frame formats.
- Full protocol decoder validation with real SPI/UART/PWM waveforms remains item 3.

## Next Item

Proceed to item 3: 40MHz real waveform end-to-end validation using the host PRLE decode path and sigrok/DSView-compatible output.
