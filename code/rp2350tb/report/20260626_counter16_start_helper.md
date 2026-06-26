# Counter16 Start Helper

Date: 2026-06-26

## Requirement

Provide a simple script where the operator inputs TX frequency and data-change
edge, then the board outputs `counter16` for manual testing.

## Implementation

Added:

```text
tools/start_counter16.py
```

The script uses the CDC console command path:

```text
stop
cfg 0 <edge> <freq_hz> 1 <counter_start> <burst_words>
status
start
```

Defaults:

- mode: `counter16`
- seed: `1` (unused for counter mode)
- counter start: `0`
- burst length: `65536` words, one full counter16 period
- port: auto-detect `VID_CAFE:PID_4010`

Examples:

```powershell
python tools/start_counter16.py 10MHz rising
python tools/start_counter16.py 25MHz falling --port COM29
python tools/start_counter16.py 1000000 0 --counter-start 0x8000 --burst-words 4096
```

## Verification

Syntax check passed:

```text
python -m py_compile tools/start_counter16.py
```

No board-level test was run; this helper is intended for manual testing.
