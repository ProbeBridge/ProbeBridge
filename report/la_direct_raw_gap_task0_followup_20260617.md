# LA Direct Raw Gap Task0 Follow-up - 2026-06-17

## Base

- Base commit: `64327b5 la: fix prle protocol batch path`
- Scope: host/workflow/report only. No firmware code was changed in this step.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

## Changes

### Raw-buffer readback safety

`la-capture-raw-buffer` now treats direct-PSRAM DMA readback as safe only when:

- `target_bytes <= payload_bytes`
- `partial_bytes_total <= payload_bytes`
- `raw_mem_buffer_overflow == 0`
- `raw_mem_bytes_observed > 0`

If DMA continues after the target is reached and total DMA writes exceed the payload capacity, the host refuses `.raw` / `.sr` readback instead of exporting an overwritten logical window.

The summary now prints:

- `partial_bytes_total`
- `late_callbacks`
- `buffer_overflow`
- `readback_safe`
- `total_dma_bytes`

### macOS workflow

Added:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py pwm-gap-check
```

Default parameters:

- sample rate: 40 MHz
- PWM source: GPIO26/27/28/29 = 20/10/5/2.5 MHz
- payload: 4 MB
- target: 1 MB
- rx-bytes: 32768
- reboot-to-app first: enabled

The workflow decodes the generated `.sr` and checks D2/D3 run lengths. D0 is not used for this check because 20 MHz is at the 40 MS/s Nyquist edge.

## Results

### 2MB payload / 1MB target

Command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py pwm-gap-check \
  --payload-bytes 2097152 --target-bytes 1048576 \
  --prefix pwm_gap_unsafe_2m_1m_verify
```

Result:

- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `partial_bytes_total=1052601`
- `late_callbacks=0`
- `readback_safe=1`
- D2: `run_min/avg/max=1/3.999969/4`, long runs `0`
- D3: `run_min/avg/max=6/7.999939/8`, long runs `0`

This run did not reproduce the overwritten-window case.

### 4MB payload / 1MB target

Command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py pwm-gap-check \
  --payload-bytes 4194304 --target-bytes 1048576 \
  --prefix pwm_gap_4m_1m_verify
```

Result:

- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `partial_bytes_total=3210745`
- `late_callbacks=592`
- `readback_safe=1`
- callback-window rate: about `76.17 MB/s`
- D2: `run_min/avg/max=2/3.999969/5`, long runs `0`
- D3: `run_min/avg/max=5/7.999939/8`, long runs `0`

Late callbacks occurred, but total DMA writes stayed below the 4 MB payload, so the logical 1 MB readback window was not overwritten.

### Default workflow

Command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py pwm-gap-check \
  --prefix pwm_gap_default_4m_1m_verify
```

Result:

- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `partial_bytes_total=1052601`
- `late_callbacks=0`
- `readback_safe=1`
- callback-window rate: about `76.45 MB/s`
- D2: `run_min/avg/max=2/3.999969/4`, long runs `0`
- D3: `run_min/avg/max=5/7.999939/8`, long runs `0`

### 8MB payload observation

An 8 MB direct payload run returned setup success but observed no partial callbacks:

- `raw_mem_receive_call_entered=1`
- `raw_mem_receive_call_result=0`
- `raw_mem_first_callback_seen=0`
- `raw_mem_bytes_observed=0`
- descriptor estimate: `2049`

The host now treats this as an invalid capture. This remains a separate large-descriptor/PARLIO-GDMA diagnostic item.

### 5MHz normal streaming regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 --seconds 0.5 --timeout-ms 10000 --quiet
```

Result:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- raw ring high watermark: `3/8`
- comp ring high watermark: `30/32`
- PC throughput: about `11.28 MB/s`

## Validation

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`
- Hardware raw-buffer PWM gap checks above
- Hardware 5 MHz normal streaming regression above

## Conclusion

The previously observed 44 us blank-window symptom is consistent with unsafe direct-DMA payload readback after stop-late overwrite, not with proven PARLIO front-end capture gaps. The host now refuses unsafe readback, and the macOS workflow uses a 4 MB payload / 1 MB target margin that passed the current 40 MHz PWM continuity check.

Remaining follow-up:

- Investigate why 8 MB direct-PSRAM payload can return receive success but no callback.
- Reduce direct raw stop latency or add a firmware-side safety margin estimate.
- Apply the same readback-safety rule to entropy/raw-buffer product paths before exposing long high-entropy captures as valid data.
