# LA Counter12 Task3 Blocker - 2026-06-17

## Base

- Base commit: `c717281 la: guard entropy raw buffer captures`
- Scope: Task3 counter continuity validation and workflow hardening.

## Files Changed

- `skill/la_counter_gap_analyze.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

## Workflow Fixes

`counter12-capture` now reboots the P4 back to the app first by default, matching `pwm-gap-check`.

Reason: before reboot, direct raw-buffer setup failed with:

```text
setup_stage=3
setup_error=0x00000101@10783
raw_mem_receive_call_entered=0
raw_mem_first_callback_seen=0
```

After clean reboot, raw-buffer capture started and completed.

The counter analyzer now supports:

```text
--fail-on-errors
```

The macOS workflow uses this flag so a counter capture with transition errors no longer exits as success.

## Counter12 Capture Result

Command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  counter12-capture --prefix counter12_task3_default_retry
```

Capture status:

- sample rate: 40MHz
- counter source rate: 1MHz
- payload: 4MB
- target: 1MB
- rx-bytes: 4096
- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `partial_bytes_total=1052601`
- `late_callbacks=0`
- `readback_safe=1`
- `.sr` written successfully

Analyzer result:

```text
samples=526300
runs=13174
run_min/avg/max=1/39.950/160
expected_run=40.000
transition_errors=848
long_runs=4
short_runs=0
```

This is not a passing 12-bit counter result.

## Root Cause Evidence

Per-channel edge counts from the generated `.sr`:

| Channel | Edge count | Interpretation |
|---:|---:|---|
| D0 | 13150 | correct bit0 scale |
| D1 | 6574 | correct bit1 scale |
| D2 | 3290 | correct bit2 scale |
| D3 | 1646 | correct bit3 scale |
| D4 | 4 | missing/stuck |
| D5 | 412 | correct bit5 scale |
| D6 | 208 | correct bit6 scale |
| D7 | 107 | correct bit7 scale |
| D8 | 53 | correct bit8 scale |
| D9 | 31 | close to bit9 scale |
| D10 | 16 | close to bit10 scale |
| D11 | 13 | close to bit11 scale |

No channel D0..D15 shows the expected bit4 edge count of about 822 edges, so bit4 is not merely mapped to a different LA channel.

Static loopback tests:

```text
GPIO26->GPIO39 low/high = 0/1
GPIO27->GPIO40 low/high = 0/1
GPIO28->GPIO41 low/high = 0/0
GPIO29->GPIO42 low/high = 0/0
GPIO30->GPIO43 low/high = 1/1
GPIO31->GPIO44 low/high = 0/1
GPIO32->GPIO45 low/high = 0/1
GPIO33->GPIO46 low/high = 0/1
GPIO20->GPIO47 low/high = 0/1
GPIO21->GPIO48 low/high = 0/1
GPIO22->GPIO49 low/high = 0/1
GPIO6 ->GPIO50 low/high = 0/1
```

The counter capture itself proves D2/D3 toggle dynamically, but D4 is effectively absent. The missing D4 explains the transition errors: for example expected `0x5b0` appears as `0x5a0` when bit4 should be high.

## Conclusion

Task3 is blocked by the D4 physical/IO path, currently GPIO30 -> GPIO43. The LA capture path for this run did not overflow, and the raw-buffer readback was safe; the failure is the counter input content.

Required before Task3 can pass:

- reseat or replace the GPIO30 -> GPIO43 jumper, or
- choose another known-good output/input pair for counter bit4 and update the firmware/workflow mapping.

Until then, 12-bit counter validation must remain failed.
