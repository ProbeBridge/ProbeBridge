# LA PC Trigger Matrix - 2026-06-19

## Scope

Goal: verify that PC-side trigger search supports any LA channel without using ESP32-P4 CPU for waveform scanning.

This patch adds a host-only self-test command. It does not change firmware or capture paths.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## New Command

```bash
hbprobe_bulk.py la-trigger-matrix-selftest \
  --summary-json capture/hb_trigger_matrix_selftest_20260619.json
```

The command generates synthetic sample words and validates the shared PC trigger search against both host-side source formats:

- `raw-16x4-group-major`: encode words to the current BitScrambler raw layout, then decode back through `iter_16x4_group_major_words()`.
- `prle-decoded-logic`: use decoded 16-bit sample words, matching the PRLE decode path.

For each source, it checks:

- channels `CH0..CH15`
- `rising`
- `falling`
- `either` on a rising transition
- `either` on a falling transition

## Test Result

Static check:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result: pass.

Matrix self-test:

```text
la-trigger-matrix-selftest: ok=1 passed=128/128 sources=raw-16x4-group-major,prle-decoded-logic channels=0..15 edges=rising,falling,either
```

JSON output:

```text
capture/hb_trigger_matrix_selftest_20260619.json
```

## Conclusion

The common PC-side trigger search logic works across all 16 channels for both raw-buffer readback and PRLE-decoded samples. This satisfies the current product requirement that arbitrary-channel trigger search is a host/HBView operation, not a P4 waveform-scanning task.

## Next

Improve user-facing failure messages and downgrade guidance for overflow/error cases.
