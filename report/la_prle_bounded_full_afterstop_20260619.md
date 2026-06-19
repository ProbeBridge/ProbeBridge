# LA PRLE Bounded-Full Upload-After-Stop - 2026-06-19

## Scope

Goal: verify product behavior when PRLE PSRAM storage reaches the configured stop threshold before the requested target length. The device should stop sampling cleanly, preserve finalized blocks, and upload saved blocks afterward.

This patch adds a host-side test option only:

```bash
--stream-after-stop
```

It does not change firmware, PRLE encoding, PARLIO, BitScrambler, USB endpoint descriptors, or normal product capture policy.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

`la-parlio-rle-psram-bench --stream-after-stop` changes host behavior:

1. Configure and start PRLE capture normally.
2. Do not start LA EP IN streaming while capture is active.
3. Wait until firmware reports `done` or stop condition.
4. Start PRLE USB stream after capture has stopped.
5. Drain ready PSRAM blocks over LA EP IN.
6. Validate host block ordering with the existing stream stats.

This directly tests the product requirement:

```text
PSRAM full is a bounded capture stop, not data loss.
Saved blocks must still upload after sampling stops.
```

## Failed Setup Attempts

Two attempted ways to fill the ring were invalid for this test:

| Attempt | Result | Reason |
| --- | --- | --- |
| 40MHz + `--prle-force-group-raw` + 512KiB ring | failed | `encode_overflow=130`, no frames/blocks emitted |
| 20MHz + all pair policy RAW + 512KiB ring | failed | `encode_overflow=65`, no frames/blocks emitted |

These attempts show that the current direct-block worker path should not be used this way for bounded-full validation. The valid bounded-full test uses normal MIX/RLE output and delays USB stream start until after stop.

## 512KiB Ring Smoke

Command shape:

```bash
tb: walking16 20000000 1 0
hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 20000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --active-channels 16 \
  --target-bytes 2097152 \
  --payload-bytes 193536 \
  --psram-buffer-bytes 524288 \
  --stream-usb --stream-after-stop --stream-ep-count 2 \
  --prle-output capture/prle_bounded_full_20260619/hb_prle_bounded_full_512k_afterstop.prle \
  --sr-output capture/prle_bounded_full_20260619/hb_prle_bounded_full_512k_afterstop.sr \
  --stream-drain-seconds 4 \
  --no-active-status-poll \
  --quiet --timeout-ms 10000
```

Result:

- `prle-result: class=bounded_full`
- `psram_full_stop_requested=1`
- `psram_full_stop_reason=1`
- `psram_full_stop_free_count=4`
- `psram_full_stop_ready_count=27`
- `psram_block_finalized_count=27`
- `usb_stream_submit/complete=27/27`
- host stream blocks: `27`
- `sorted_sequence_errors=0`
- `duplicate_sequences=0`
- PRLE decode: `27 frames`, `435456 samples`, `frame_seq_errors=0`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `usb_stream_xfer_fail_count=0`

Artifacts:

- `capture/prle_bounded_full_20260619/hb_prle_bounded_full_512k_afterstop.prle`
- `capture/prle_bounded_full_20260619/hb_prle_bounded_full_512k_afterstop.sr`
- `capture/prle_bounded_full_20260619/hb_prle_bounded_full_512k_afterstop.dsl`

## 30MiB Product Ring

Command shape:

```bash
tb: walking16 20000000 1 0
hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 20000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --active-channels 16 \
  --target-bytes 83886080 \
  --payload-bytes 193536 \
  --psram-buffer-bytes 31457280 \
  --stream-usb --stream-after-stop --stream-ep-count 2 \
  --prle-output capture/prle_bounded_full_20260619/hb_prle_bounded_full_30m_afterstop.prle \
  --stream-drain-seconds 8 \
  --no-active-status-poll \
  --quiet --timeout-ms 10000
```

Result:

- `prle-result: class=bounded_full`
- `psram_buffer_bytes=31457280`
- `psram_block_count=1912`
- `psram_full_stop_requested=1`
- `psram_full_stop_reason=1`
- `psram_full_stop_free_count=16`
- `psram_full_stop_ready_count=1896`
- `psram_block_finalized_count=1896`
- `psram_block_last_sequence_low=1895`
- `psram_full_stop_sequence_low=1896`
- `usb_stream_submit/complete=1896/1896`
- host stream blocks: `1896`
- `sorted_sequence_errors=0`
- `duplicate_sequences=0`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `psram_block_overflow_count=0`
- `usb_stream_xfer_fail_count=0`
- `direct_overwrite_risk_count=0`
- `direct_edata_out_of_range_count=0`

Key rates:

- observed raw input: `39.922 MB/s`
- encoded raw-equivalent: `39.676 MB/s`
- USB readout after stop: `546048 bytes` completed

Artifact:

- `capture/prle_bounded_full_20260619/hb_prle_bounded_full_30m_afterstop.prle`

The 30MiB test intentionally did not write `.sr`, because decoding 1896 frames into full sigrok logic would create a large inspection file and was not needed for block-order validation.

## Conclusion

The PRLE PSRAM ring correctly supports bounded-full behavior:

- firmware stops capture when the free-block threshold is reached;
- no encoder, PSRAM, USB, or direct-buffer overflow occurs;
- finalized PSRAM blocks are preserved;
- USB streaming can start after sampling stops and upload all finalized blocks;
- host-side block sequence sorting reports no missing/duplicate blocks.

This validates the product behavior that PSRAM-full is a clean bounded capture result, not a failure, when `result_class=bounded_full` and overflow/error counters are clean.

## Next

Run arbitrary-channel PC trigger matrix tests across raw-buffer and PRLE paths.
