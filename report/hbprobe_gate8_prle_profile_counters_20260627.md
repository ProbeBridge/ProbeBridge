# HBProbe Gate 8 PRLE Profile Counters

Date: 2026-06-27

## Scope

Gate 8 fixes the PRLE encoder profile counters that stayed at zero during Gate
7. Product encoding behavior was not changed. The added per-pair timing/profile
path is disabled by default and is enabled explicitly with selector `13` /
`--prle-profile-counters`.

## Code Changes

- `code/hbprobe/main/hb_la_internal.h`
  - Added `profile_enabled` to `hb_la_config_t`.
- `code/hbprobe/main/hbprobe_la.c`
  - Added PRLE config selector `13` to enable/disable profile counters.
- `code/hbprobe/main/hb_la_encoder.c`
  - Added an internal `hb_la_encode_profile_t`.
  - Records last entropy/user raw masks, entropy checks, raw-forced pair count,
    RLE-allowed pair count, RLE attempts, RLE aborts, raw emits, raw-by-entropy
    count, and group-raw fast-path count.
  - Accumulates profile data only for successfully finalized frames.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added `--prle-profile-counters`, which sends selector `13`.

## Verification Commands

Build and flash:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Per synthetic mode:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate-hz 40000000 \
  --target-bytes 4194304 \
  --payload-bytes 161280 \
  --psram-buffer-bytes 8388608 \
  --active-channels 16 \
  --synthetic-mode <mode> \
  --prle-profile-counters \
  --stream-usb \
  --stream-after-stop \
  --prle-async-stream \
  --stream-chunk-size 65536 \
  --async-depth 8 \
  --stream-drain-seconds 8 \
  --prle-output artifacts/gate8_profile_20260627/<mode>.prle \
  --sr-output artifacts/gate8_profile_20260627/<mode>.sr \
  --summary-json artifacts/gate8_profile_20260627/<mode>.json \
  --timeout-ms 10000 \
  --quiet
```

Artifacts are under `artifacts/gate8_profile_20260627/`.

## Results

Each full run encoded 131 raw blocks. With 8 pairs per frame, a full per-pair
path should account for 1048 pair decisions.

| mode | frames | last entropy raw | entropy checks | raw-forced pairs | RLE-allowed pairs | RLE attempts | RLE aborts | raw emits | raw-by-entropy | group raw fast | final masks |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `all_raw_direct` | 131 | `0xff` | 131 | 1048 | 0 | 0 | 0 | 0 | 1048 | 131 | raw `0xff`, RLE `0x00` |
| `mixed_raw_rle` | 131 | `0x55` | 131 | 524 | 524 | 524 | 0 | 524 | 524 | 0 | raw `0x55`, RLE `0xaa` |
| `rle_abort_to_raw` | 131 | `0x00` | 131 | 0 | 1048 | 1048 | 1048 | 1048 | 0 | 0 | raw `0xff`, RLE `0x00` |
| `checker_by_pair` | 131 | `0x00` | 131 | 0 | 1048 | 1048 | 0 | 0 | 0 | 0 | raw `0x00`, RLE `0xff` |
| `boundary_mix` | 131 | `0x0f` | 131 | 524 | 524 | 524 | 0 | 524 | 524 | 0 | raw `0x0f`, RLE `0xf0` |

Host-side checks for every mode:

- `missing_sequences=0`
- `bad_headers=0`
- `invalid_payload_lengths=0`
- PRLE decode `frame_sequence_error_count=0`
- Device overflows: `raw_overflow=0`, `encode_overflow=0`, `psram_overflow=0`

Profile-enabled encode averages stayed close to the Gate 7 ordering:

| mode | Gate 7 encode avg us | Gate 8 profile encode avg us | Gate 8 raw throughput MB/s |
|---|---:|---:|---:|
| `all_raw_direct` | 161 | 177 | 93.5 |
| `mixed_raw_rle` | 441 | 454 | 65.0 |
| `rle_abort_to_raw` | 985 | 978 | 44.5 |
| `checker_by_pair` | 653 | 669 | 53.6 |
| `boundary_mix` | 437 | 461 | 64.9 |

## Interpretation

- The profile counters are now internally consistent with the selected synthetic
  modes and final frame masks.
- `rle_abort_to_raw` is confirmed as the critical worst case: every pair first
  attempts RLE, every attempt aborts, and every pair then emits raw.
- `checker_by_pair` confirms the pure RLE path: all 1048 pair decisions emit RLE
  and none fall back to raw.
- `mixed_raw_rle` and `boundary_mix` confirm the expected 4 raw-by-entropy pairs
  plus 4 RLE pairs per frame.
- `all_raw_direct` confirms the group-raw fast path: 131 frames, 131 group-raw
  fast-path hits, no pair raw emit and no RLE attempt.

## Pitfalls

- The profile timing path uses `esp_timer_get_time()` inside the encoder. It is
  therefore explicit opt-in and should not be enabled for normal product timing.
- `profile_pair_rle_emit_count` means RLE attempts, including attempts that later
  abort and fall back to raw. This is intentional because the scan cost is paid
  before the abort decision.
- The host `sequence_errors` value can reflect dual-endpoint arrival order, but
  sorted sequence checks, missing sequence count, block headers, payload lengths,
  and decoded frame sequence are clean.

## Conclusion

Gate 8 is complete. PRLE profile/entropy counters are now credible enough to
drive the next optimization or policy decision. The next planned gate is Gate 9:
hardening product stop behavior when raw ring or PSRAM pressure indicates the
encoder cannot keep up.
