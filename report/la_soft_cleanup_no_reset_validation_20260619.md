# LA Soft Cleanup No-Reset Validation - 2026-06-19

## Base

- Base commit: `8ffeb4c la: add pc trigger window extraction`
- Goal: remove the practical need for a full ESP32-P4 reset before each product LA validation/capture workflow.

## Problem

The previous safe workflow used `reset-first` before high-speed Gray/counter validation. That is acceptable for recovery, but not acceptable as product behavior: users should not need to reboot the device before every LA operation.

One no-reset run had previously failed after prior high-speed tests. The failure had:

- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- Gray validation errors beginning after startup

That pointed to stale LA/pattern/trigger state or start-order timing, not to the PARLIO front-end being unable to sample.

## Changes

### Firmware

`HBPROBE_REQ_LA_RESET` now performs a broader LA-subsystem soft cleanup:

- disarm GPIO trigger
- stop LA EP benchmark
- stop PRLE USB stream
- stop legacy pattern source
- stop hardware pattern source
- stop active LA capture
- wait for USB LA idle as before

This is a vendor-command cleanup of LA state. It does not reset the MCU and does not force USB re-enumeration.

### Host Tool

`hbprobe_bulk.py la-validate-counter` now defaults to:

1. send LA soft cleanup (`ctrl_la_reset`)
2. wait 50 ms
3. configure/start the internal Gray/counter pattern
4. run direct PSRAM raw-buffer capture

Added diagnostic options:

- `--no-la-soft-cleanup`
- `--la-soft-cleanup-settle-seconds`

### macOS Workflow

`gray16-trigger-capture` now defaults to no full P4 reset. It only resets the P4 if `--reset-first` is explicitly passed. The skill documentation records that product validation must use LA soft cleanup, not unconditional MCU reset.

## Findings

An intermediate diagnostic run showed that LA soft cleanup followed by an immediate pattern restart can still fail. Adding a 50 ms settle after soft cleanup fixed the issue.

This means the product fix is not "reset the P4"; it is "clean the LA submodules, then allow the peripheral/pattern path to settle before restart."

## Validation

Build/flash:

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`: pass
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`: pass
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`: pass

Default no-reset product workflow:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  gray16-trigger-capture \
  --sample-rate 10000000,20000000,40000000 \
  --prefix product_noreset_default
```

This command did not reboot the P4. It performed LA soft cleanup inside `la-validate-counter`.

| Sample rate | Checked samples | Bad | rx_overflow | edata OOR | Trigger count | Readback safe |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| 10 MS/s | 44,347 | 0 | 0 | 0 | 1 | yes |
| 20 MS/s | 83,419 | 0 | 0 | 0 | 1 | yes |
| 40 MS/s | 116,187 | 0 | 0 | 0 | 1 | yes |

Output examples:

- `capture/la_gray16_trigger_20260619/hb_product_noreset_default_10msps_trigger.dsl`
- `capture/la_gray16_trigger_20260619/hb_product_noreset_default_20msps_trigger.dsl`
- `capture/la_gray16_trigger_20260619/hb_product_noreset_default_40msps_trigger.dsl`

## Conclusion

The no-reset issue is fixed for the current Gray16 trigger/raw-buffer validation path. Product behavior should use LA soft cleanup plus a short settle delay before starting a new internal pattern/capture sequence. Full P4 reset remains a recovery/diagnostic action, not normal operation.

Remaining work:

- Apply the same soft-cleanup discipline to any future product command that starts internal LA pattern sources directly.
- If a future no-reset failure appears, first inspect stale LA submodule state and start-order timing before adding any reset workaround.
