# LA Counter12 Gap Validation - 2026-06-17

## Base

- Base commit: `8de608b la: stabilize entropy auto capture path`
- Goal: validate 12-bit counter capture at 40MSPS and check for sample gaps.
- Status: pending hardware fix. The current failure is a physical LA4/GPIO43 path issue, not a proven PARLIO capture gap.

## Test Setup

Configured the firmware hardware pattern source:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind counter12 \
  --base-hz 1000000
```

The firmware maps the 12-bit counter source as:

| Counter bit | Source GPIO | LA input GPIO | LA channel |
| ---: | ---: | ---: | ---: |
| 0 | 26 | 39 | 0 |
| 1 | 27 | 40 | 1 |
| 2 | 28 | 41 | 2 |
| 3 | 29 | 42 | 3 |
| 4 | 30 | 43 | 4 |
| 5 | 31 | 44 | 5 |
| 6 | 32 | 45 | 6 |
| 7 | 33 | 46 | 7 |
| 8 | 20 | 47 | 8 |
| 9 | 21 | 48 | 9 |
| 10 | 22 | 49 | 10 |
| 11 | 6 | 50 | 11 |

Capture command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 40000000 \
  --payload-bytes 2097152 \
  --target-bytes 1048576 \
  --rx-bytes 4096 \
  --read-window first \
  --read-all \
  --output capture/la_counter_gap_20260617/task3_counter12_1mhz_40msps_raw.bin \
  --sr-output capture/la_counter_gap_20260617/task3_counter12_1mhz_40msps.sr \
  --quiet
```

Analyzer command:

```bash
python3 skill/la_counter_gap_analyze.py \
  capture/la_counter_gap_20260617/task3_counter12_1mhz_40msps.sr \
  --channels 0,1,2,3,4,5,6,7,8,9,10,11 \
  --counter-hz 1000000 \
  --max-run-factor 2.5 \
  --min-run-samples 1 \
  --skip-samples 1000 \
  --skip-tail-samples 1000 \
  --json-output capture/la_counter_gap_20260617/task3_counter12_1mhz_40msps_analysis.json
```

## Capture Result

| Field | Value |
| --- | ---: |
| sample_rate_hz | 40000000 |
| target_bytes | 1048576 |
| observed bytes | 1048633 |
| readback bytes | 1048632 |
| capture_done | 1 |
| rx_overflow | 0 |
| edata_out_of_range | 0 |
| descriptor_wrap_count | 0 |
| setup_stage | 11 |
| setup_error | 0 |
| validity | valid bounded burst |

The raw-buffer capture itself completed cleanly.

## Counter Analyzer Result

| Field | Value |
| --- | ---: |
| samples analyzed | 522316 |
| expected run samples | 40 |
| run min / avg / max | 1 / 35.462 / 40 |
| transition errors | 2138 |
| long runs | 0 |
| short runs | 0 |

There were no long runs, so this test did not reproduce the 44us gap signature. However, the counter state transitions were not valid 12-bit binary increments.

## Root-Cause Evidence

The raw 16-bit run sequence shows the low nibble counting correctly, but bit4 is missing on carry:

```text
0xbe4, 0xbe5, 0xbe6, ... 0xbef, 0xbe0, 0xbe1, ...
0xc00, 0xc01, ... 0xc0f, 0xc00, ... 0xc20, ...
```

For a valid binary counter, `0xbef` should advance to `0xbf0`, and `0xc0f` should advance to `0xc10`. This points at the bit4 physical path:

```text
counter bit4 = GPIO30 -> GPIO43 / LA4
```

Static GPIO loopback tests confirmed the same issue:

| Loopback | Result |
| --- | --- |
| GPIO30 -> GPIO43 | FAIL, low_read=1 high_read=1 |
| GPIO31 -> GPIO44 | PASS, low_read=0 high_read=1 |
| GPIO32 -> GPIO45 | PASS, low_read=0 high_read=1 |
| GPIO33 -> GPIO46 | PASS, low_read=0 high_read=1 |
| GPIO20 -> GPIO47 | PASS, low_read=0 high_read=1 |
| GPIO21 -> GPIO48 | PASS, low_read=0 high_read=1 |
| GPIO22 -> GPIO49 | PASS, low_read=0 high_read=1 |
| GPIO6 -> GPIO50 | PASS, low_read=0 high_read=1 |

Additional scan attempts from GPIO26..38, GPIO20, GPIO21, GPIO22, and GPIO6 into GPIO43 all read `1/1`, so no currently tested output pin can drive LA4/GPIO43 through the existing wiring.

## Conclusion

- Direct PSRAM raw-buffer capture did not overflow.
- The analyzer did not detect long-run gaps in this 1MiB bounded capture.
- 12-bit counter validation cannot pass with the current wiring because LA4/GPIO43 is not being driven by GPIO30.
- This is marked as pending hardware/wiring fix before final 12-bit counter validation.

## Next Step

Fix or replace the GPIO30 -> GPIO43 jumper, then rerun the same capture/analyzer commands. A passing result should have:

```text
transition_errors = 0
long_runs = 0
rx_overflow = 0
edata_out_of_range = 0
```
