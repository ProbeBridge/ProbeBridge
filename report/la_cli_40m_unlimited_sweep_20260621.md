# LA CLI 40MHz Unlimited-Time Sweep

Date: 2026-06-21

## Purpose

Verify whether the tested Python CLI product capture path can support "unlimited time" behavior at 40MHz while the requested capture duration is more than 3x the sample count that PSRAM can hold.

The product PRLE path was tested, not normal LA streaming. Firmware was not changed in this task.

## Test Setup

Repository state:

- ProbeBridge branch: `main`
- No firmware or CLI source changes in this task.
- Capture logs: `capture/cli_40m_unlimited_sweep_20260621_205144_2s/`

Command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-product-capture \
  --sample-rate 40000000 \
  --seconds 2 \
  --active-channels <N> \
  --enabled-channels <mask> \
  --product-storage-bytes 31457280 \
  --summary-json capture/cli_40m_unlimited_sweep_20260621_205144_2s/chNN_40m_2s.json \
  --no-product-artifacts \
  --quiet \
  --timeout-ms 30000
```

For 40MHz x 16ch, raw front-end data is 80,000,000 B/s. A 30MiB PSRAM buffer corresponds to about 0.393s of raw 16ch samples. The 2s test requests 160,000,000 raw bytes, which is over 5x that raw PSRAM depth.

An initial 4s sweep was attempted, but the CLI rejected the target before capture because `target_bytes=320,000,000` exceeds the current control encoding limit. This is a host/control-format limit, not a capture-performance result.

## 2s Sweep Results

| Ch | Result | Overflow | Frames | Raw ovf | Enc ovf | PSRAM full | USB completed | USB B/s | Bytes written | Ratio x1000 |
|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | streaming_live | none | 4960 | 0 | 0 | 0 | 1,003,781 | 502,387 | 1,002,693 | 159,560 |
| 2 | streaming_live | none | 4960 | 0 | 0 | 0 | 1,066,906 | 547,084 | 1,065,754 | 150,118 |
| 3 | streaming_live | none | 4960 | 0 | 0 | 0 | 21,185,058 | 5,304,907 | 21,163,618 | 7,559 |
| 4 | streaming_live | none | 4960 | 0 | 0 | 0 | 21,160,413 | 5,196,908 | 21,139,037 | 7,568 |
| 5 | bounded_full | none | 3179 | 0 | 0 | 1 | 19,023,812 | 5,790,508 | 26,197,603 | 3,914 |
| 6 | bounded_full | none | 3173 | 0 | 0 | 1 | 0 | 0 | 26,145,233 | 3,914 |
| 7 | bounded_full | none | 2725 | 0 | 0 | 1 | 19,156,640 | 6,171,532 | 25,537,546 | 3,441 |
| 8 | bounded_full | none | 2730 | 0 | 0 | 1 | 0 | 0 | 25,572,899 | 3,443 |
| 9 | bounded_full | none | 2740 | 0 | 0 | 1 | 19,659,689 | 6,311,233 | 26,746,932 | 3,304 |
| 10 | bounded_full | none | 2726 | 0 | 0 | 1 | 0 | 0 | 26,363,692 | 3,335 |
| 11 | capture_overflow | front_end_or_queue_overflow | 2723 | 23,574 | 0 | 1 | 19,380,567 | 6,004,479 | 26,852,694 | 3,270 |
| 12 | capture_overflow | front_end_or_queue_overflow | 2723 | 23,621 | 0 | 1 | 0 | 0 | 26,845,926 | 3,271 |
| 13 | capture_overflow | front_end_or_queue_overflow | 2721 | 25,761 | 0 | 1 | 19,217,123 | 5,793,865 | 27,138,282 | 3,234 |
| 14 | capture_overflow | front_end_or_queue_overflow | 2721 | 25,889 | 0 | 1 | 0 | 0 | 27,159,275 | 3,231 |
| 15 | capture_overflow | front_end_or_queue_overflow | 2717 | 27,841 | 0 | 1 | 19,743,604 | 5,772,841 | 27,363,982 | 3,202 |
| 16 | capture_overflow | front_end_or_queue_overflow | 2727 | 28,089 | 0 | 1 | 0 | 0 | 27,370,007 | 3,213 |

## Findings

1. Python CLI product capture is clean live streaming at 40MHz for 1~4 enabled channels under this test pattern.
2. 5~10 channels do not overflow the front-end or encoder, but they fill the bounded PSRAM store before the 2s target. This is not unlimited-time behavior; it is valid bounded capture followed by drain.
3. 11~16 channels hit `raw_overflow`, with `encode_overflow=0` and `psram_overflow=0`. The failure class is front-end/raw-queue consumption pressure, not USB overflow.
4. Several even-channel runs reported `usb_completed=0` despite successful PSRAM writes and no encoder overflow. This points to a separate stream-claim/drain sequencing issue in the CLI/product stream path and should be investigated independently from encoder throughput.
5. The 4s run cannot currently be used for this sweep because the host control encoding cannot express the required target byte count.

## Conclusion

The Python CLI path does not currently prove unlimited-time capture for 40MHz across 1~16 channels.

Current observed 40MHz behavior:

- 1~4ch: live streaming works.
- 5~10ch: bounded PSRAM fills before a 2s target; usable as bounded capture, not unlimited streaming.
- 11~16ch: raw queue overflow occurs under the tested product PRLE mode.

This supports using CLI as the reference for HBView only after defining per-channel-count limits and fixing the intermittent `usb_completed=0` stream-drain symptom.

## Next Steps

1. Add a CLI unlimited/manual-stop equivalent test that does not rely on oversized `target_bytes`.
2. Investigate why some successful bounded captures show `usb_completed=0`.
3. Use the validated CLI limits to drive HBView UI policy: 40MHz unlimited should only be enabled for configurations that can live stream; otherwise it should be bounded PSRAM capture.
4. Re-test HBView against the CLI after the GUI receive path uses the same drain/stream semantics.
