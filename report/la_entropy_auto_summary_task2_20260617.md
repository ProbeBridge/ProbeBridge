# LA Entropy Auto Summary Closeout - 2026-06-17

## Scope

Continue Task2: make the current entropy-selected LA product path easier for a PC driver/HBView to consume.

This patch changes only the host tool. It does not change firmware, PARLIO, BitScrambler, PRLE encode, raw-buffer capture, USB endpoint layout, or the LA frame protocol.

## User-Visible Context

Task0 latest inspectable waveform:

- `capture/la_counter_gap_20260617/pwm_gap_rx32768_20260617_034722.dsl`
- Source `.sr`: `capture/la_counter_gap_20260617/pwm_gap_rx32768_20260617_034722.sr`
- Result: PWM gap check passed on D2/D3 with `rx_overflow=0`, `edata_out_of_range=0`, `descriptor_wrap_count=0`, and safe readback.

Task3 suspicious loopback pairs:

- Primary suspect: `D4 / LA4`: `GPIO30 -> GPIO43`
- Secondary suspect: `D11 / LA11`: `GPIO6 -> GPIO50`
- Historical static-scan anomalies also existed on `D2 GPIO28 -> GPIO41` and `D3 GPIO29 -> GPIO42`, but dynamic PWM validation on D2/D3 is currently usable.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added `--summary-json` for `la-capture-auto`.

The JSON summary records:

- selected mode:
  - `pair-u64-prle-usb-stream` for low entropy;
  - `direct-psram-raw-buffer` for high entropy.
- entropy decision reason and full probe status.
- final capture status.
- requested target bytes and selected/clamped target bytes.
- `psram_full_overflow` for high-entropy captures that exceed the safe bounded raw-buffer depth.
- raw-buffer validity/readback fields:
  - `validity`
  - `readback_safe`
  - `readback_bytes`
  - `raw_output`
  - `sr_output`
- `recommended_action` for the PC side.

The raw-buffer capture function now returns a structured result to the auto layer. Existing text output remains unchanged.

## Tests

Syntax:

```text
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
git diff --check -- code/hbprobe/tools/hbprobe_bulk.py
```

Result: pass.

### Low Entropy PWM

Command used PWM source and `la-capture-auto` at 40MHz.

Artifacts:

- `capture/la_entropy_task2_20260617/low_entropy_auto.prle.bin`
- `capture/la_entropy_task2_20260617/low_entropy_auto_summary.json`

Result:

| Field | Value |
| --- | ---: |
| selected mode | `pair-u64-prle-usb-stream` |
| high entropy | 0 |
| decision reason | `rle-useful` |
| target bytes | 524288 |
| PRLE frames | 16 |
| raw frames | 0 |
| raw overflow | 0 |
| encode overflow | 0 |
| PSRAM overflow | 0 |
| block/header errors | 0 |
| USB stream submit/complete | 1 / 1 |
| bad headers / sequence errors | 0 / 0 |

### High Entropy Counter

Command used counter12 source and forced high-entropy decision threshold.

Artifacts:

- `capture/la_entropy_task2_20260617/high_entropy_auto_raw.bin`
- `capture/la_entropy_task2_20260617/high_entropy_auto_summary.json`

Result:

| Field | Value |
| --- | ---: |
| selected mode | `direct-psram-raw-buffer` |
| high entropy | 1 |
| decision reason | `mixed-raw-frame` |
| requested target bytes | 2097152 |
| selected target bytes | 1048576 |
| payload bytes | 4194304 |
| stop guard bytes | 3145728 |
| `psram_full_overflow` | 1 |
| `rx_overflow` | 0 |
| `edata_out_of_range` | 0 |
| descriptor wrap count | 0 |
| observed bytes | 1052096 |
| readback bytes | 1052096 |
| readback safe | 1 |
| validity | `valid bounded burst` |
| callback window throughput | about 78.15 MB/s |

This is the intended bounded high-entropy behavior: do not attempt normal streaming; stop before the direct PSRAM payload becomes an overwritten circular view; report that the requested capture depth did not fit; keep the captured window readable by the PC.

### Normal 5MHz Streaming Regression

First run immediately after the high-entropy/raw-buffer test showed the known intermittent downstream pressure:

| Field | Value |
| --- | ---: |
| `rx_overflow` | 0 |
| `comp_overflow` | 17 |
| `usb_overflow` | 0 |
| raw ring high watermark | 3 / 8 |
| comp ring high watermark | 32 / 32 |

After `hbprobe_p4_macos.py reset-to-app`, retry passed:

| Field | Value |
| --- | ---: |
| `rx_overflow` | 0 |
| `comp_overflow` | 0 |
| `usb_overflow` | 0 |
| raw ring high watermark | 3 / 8 |
| comp ring high watermark | 32 / 32 |
| raw direct pack avg/max | 67 / 182 us |
| PC throughput | about 11.29 MB/s |

## Current Task2 Status

Task2 is now product-usable at the host-control level:

- low entropy: PRLE pair-u64 path writes fixed PSRAM blocks and drains over LA EP IN;
- high entropy: direct PSRAM raw-buffer path is selected;
- over-depth high entropy: sampling stops at a safe bounded target and reports `psram_full_overflow`;
- PC driver/HBView can use `--summary-json` instead of parsing text logs.

Remaining engineering work is separate from this host summary patch:

- reduce the intermittent 5MHz normal-streaming comp queue pressure;
- make high-entropy raw-buffer readout use the final product data plane if EP-IN block streaming is required instead of control readback;
- finish Task3 counter12 continuity after the suspect loopback pairs are fixed.
