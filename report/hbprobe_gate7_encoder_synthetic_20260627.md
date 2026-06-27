# HBProbe Gate 7 Encoder Synthetic Modes

Date: 2026-06-27

## Scope

Gate 7 measures encoder worst-case behavior separately from the all-raw fast
path. The product capture path was not changed for this test. The benchmark
uses the existing synthetic PRLE bench path with a fixed internal raw block and
reads finalized PRLE blocks after capture stops.

Implemented synthetic modes:

- `all_raw_direct`: high-entropy bytes, expected group-raw direct frame.
- `mixed_raw_rle`: even pairs raw, odd pairs RLE.
- `rle_abort_to_raw`: entropy precheck permits RLE, then pair RLE aborts to raw.
- `checker_by_pair`: all pairs RLE with frequent pair-word changes.
- `boundary_mix`: low pairs raw, high pairs RLE, frame sizes near PSRAM block boundaries.

## Code Changes

- `code/hbprobe/main/hbprobe_la.c`
  - Added selector `12` for synthetic mode selection.
  - Added pair-word raw block generation in the current group-major layout:
    `raw[group * 8 + pair]`.
  - Synthetic raw data is generated once per selected mode and reused during the
    measured loop, so data generation is not in the encoder hot path.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added `--synthetic-mode`.
  - Sends selector `12` only for synthetic `la-parlio-rle-psram-bench`, not for
    product capture.
  - Writes compact PRLE decode summary into `--summary-json`.

## Commands

Build and flash:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Per mode:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate-hz 40000000 \
  --target-bytes 4194304 \
  --payload-bytes 161280 \
  --psram-buffer-bytes 8388608 \
  --active-channels 16 \
  --synthetic-mode <mode> \
  --stream-usb \
  --stream-after-stop \
  --prle-async-stream \
  --stream-chunk-size 65536 \
  --async-depth 8 \
  --stream-drain-seconds 8 \
  --prle-output artifacts/gate7_encoder_20260627/<mode>.prle \
  --sr-output artifacts/gate7_encoder_20260627/<mode>.sr \
  --summary-json artifacts/gate7_encoder_20260627/<mode>.json \
  --timeout-ms 10000 \
  --quiet
```

Artifacts are under `artifacts/gate7_encoder_20260627/`. The host tool also
writes HBView-friendly `hb_<mode>.prle`, `hb_<mode>.sr`, and `hb_<mode>.dsl`
files.

## Results

The 40 MHz 16-channel raw input rate is 80 MB/s. A raw sample block is 32256
bytes, so the real input block interval is about 403 us. With two workers, each
worker effectively gets every other block, but the total device throughput still
must exceed 80 MB/s to avoid raw-ring growth in sustained capture.

| mode | raw mask | RLE mask | frame bytes | encode avg/max us | worker0 enc avg/max us | worker1 enc avg/max us | DMA2D avg/max us | raw throughput MB/s | PSRAM blocks | splits | host decode |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `all_raw_direct` | `0xff` | `0x00` | 32304 | 161 / 1163 | 158 / 623 | 164 / 1163 | 104 / 1026 | 95.7 | 66 | 64 | 131 frames, 0 frame seq errors |
| `mixed_raw_rle` | `0x55` | `0xaa` | 16312 | 441 / 2414 | 424 / 1176 | 458 / 2414 | 68 / 571 | 66.4 | 44 | 42 | 131 frames, 0 frame seq errors |
| `rle_abort_to_raw` | `0xff` | `0x00` | 32400 | 985 / 2672 | 991 / 2290 | 980 / 2672 | 94 / 448 | 43.8 | 66 | 64 | 131 frames, 0 frame seq errors |
| `checker_by_pair` | `0x00` | `0xff` | 18288 | 653 / 2321 | 639 / 1354 | 667 / 2321 | 71 / 510 | 54.1 | 44 | 42 | 131 frames, 0 frame seq errors |
| `boundary_mix` | `0x0f` | `0xf0` | 16312 | 437 / 2156 | 428 / 1191 | 445 / 2156 | 67 / 403 | 65.8 | 44 | 42 | 131 frames, 0 frame seq errors |

Host stream checks for every mode:

- `missing_sequences=0`
- `sorted_sequence_errors=0`
- `bad_headers=0`
- `invalid_payload_lengths=0`
- PRLE decode `frame_sequence_error_count=0`
- Device overflow counters: `raw_overflow=0`, `encode_overflow=0`,
  `psram_overflow=0`

## Interpretation

- `all_raw_direct` sustains more than 80 MB/s in this synthetic bench and is the
  only tested mode with enough margin for continuous 40 MHz / 16-channel input.
- Mixed RLE/raw cases are around 66 MB/s, below the 80 MB/s input rate.
- `checker_by_pair` is around 54 MB/s.
- `rle_abort_to_raw` is the worst measured mode at about 44 MB/s. This mode is
  expensive because it pays RLE scan cost and then emits raw pair payloads.
- DMA2D/PSRAM write time is not the dominant cost in these tests. Encoder time is
  the bottleneck in the synthetic mixed/RLE cases.

## Pitfalls

- The first attempt used EP0 `--psram-readback`; it failed immediately with a
  USB pipe error while reading the first PRLE block header. The final run uses
  `--stream-after-stop`, so USB readback happens after encoder completion and
  does not affect the measured encoder hot path.
- The current profile/entropy detail counters in PRLE status stayed at zero in
  this run, even though frame masks and frame sizes prove the selected modes were
  exercised. This report therefore uses frame masks, frame size, worker timing,
  DMA2D timing, PSRAM block stats, and host decode checks as the reliable Gate 7
  evidence. If fine-grained pair RLE/raw profile counts are needed later, the
  status snapshot path needs a separate fix.
- Dual-endpoint host arrival can report nonzero unsorted arrival
  `sequence_errors`, but the sorted stream checks, missing sequence count, block
  headers, payload lengths, and decoded frame sequence were all clean.

## Conclusion

Gate 7 is complete. The all-raw fast path is fast enough for the 80 MB/s input
rate in this synthetic test. Worst-case RLE/mixed synthetic modes are not fast
enough for sustained 40 MHz / 16-channel input, so product behavior must continue
to rely on stopping capture when raw ring or PSRAM pressure indicates the encoder
cannot keep up.
