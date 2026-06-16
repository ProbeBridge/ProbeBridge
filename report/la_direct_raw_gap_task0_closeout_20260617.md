# LA Direct Raw Gap Task0 Closeout - 2026-06-17

## Base

- Base commit: `79e2249 report: document counter12 gap validation blocker`
- Goal: continue investigating the previously observed ~44us blank windows in direct raw-buffer readback.
- Result: the PWM-clock gap case is clean after the direct raw segment readback fix. The remaining counter12 failure is a separate GPIO43/LA4 physical/test-source issue.

## Prior Fix Context

Commit `60b421d la: read direct raw buffer by captured segments` changed direct raw-buffer readback from physical PSRAM-linear reads to logical segment concatenation. The previous physical-linear readback could export unwritten PSRAM regions as apparent blank windows.

The report `report/la_direct_raw_readback_segment_fix_20260617.md` already documented:

| Test | rx-bytes | long_runs | run_max | rx_overflow | edata_oor |
| --- | ---: | ---: | ---: | ---: | ---: |
| before segment copy | 4096 | 128 | 1984 samples | 0 | 0 |
| after segment copy | 4096 | 0 | 40 samples | 0 | 0 |
| after segment copy | 32768 | 0 | 40 samples | 0 | 0 |

## Live Retest

To avoid mixing this with the broken GPIO30 -> GPIO43 counter12 lane, the retest used the original four PWM/clock outputs:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-pattern-clock-start --base-hz 20000000
code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 40000000 \
  --payload-bytes 2097152 \
  --target-bytes 1048576 \
  --rx-bytes 32768 \
  --read-window first \
  --read-all \
  --output capture/la_counter_gap_20260617/task0_pwm_rx32768_raw.bin \
  --sr-output capture/la_counter_gap_20260617/task0_pwm_rx32768.sr \
  --quiet
code/hbprobe/tools/hbprobe_bulk.py la-pattern-clock-stop
```

Capture status:

| Field | Value |
| --- | ---: |
| sample_rate_hz | 40000000 |
| raw_mem_rx_bytes | 32768 |
| raw_mem_target_bytes | 1048576 |
| raw_mem_bytes_observed | 1052601 |
| capture_done | 1 |
| rx_overflow | 0 |
| edata_out_of_range | 0 |
| descriptor_wrap_count | 0 |
| callback_window_Bps | 76187531 |

## PWM Continuity Result

The `.sr` was analyzed on the lower-rate PWM channels so Nyquist-edge ambiguity on 20MHz/10MHz did not affect the result.

| Signal | Channel | Expected half-period | Run min / avg / max | Long runs |
| --- | ---: | ---: | ---: | ---: |
| 5MHz PWM | CH2 | 4 samples | 1 / 3.99997 / 4 | 0 |
| 2.5MHz PWM | CH3 | 8 samples | 5 / 7.99994 / 8 | 0 |

There is no 44us blank window in the current direct raw-buffer readback for the PWM source with `rx-bytes=32768`.

## Counter12 Retest Note

A separate counter12 retest still failed 12-bit transition validation, but static GPIO loopback showed:

```text
GPIO30 -> GPIO43: low_read=1 high_read=1
```

The other high counter lanes passed static loopback. Therefore the counter12 failure is not evidence of a direct raw readback gap; it is blocked by the LA4/GPIO43 physical path and is tracked in:

```text
report/la_counter12_gap_validation_20260617.md
```

## Conclusion

- Task0's original ~44us blank-window issue is considered resolved for the PWM/direct raw readback path.
- The current safe high-rate direct raw-buffer setting can use `rx-bytes=32768` for PWM-style validation without producing readback gaps.
- Final 12-bit counter validation remains pending the GPIO30 -> GPIO43/LA4 hardware fix.

## Remaining Risk

The direct raw-buffer path still needs a final large-window continuity validator after LA4 is fixed, because the current 12-bit counter source is the intended full-width acceptance test.
