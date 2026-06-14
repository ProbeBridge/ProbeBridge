# hbprobe_bulk Executable Permission - 2026-06-14

## Change

- Set executable bit on `code/hbprobe/tools/hbprobe_bulk.py`.
- The script already had a valid shebang: `#!/usr/bin/env python3`.

## Verification

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py stats
```

Result:

- Script executed directly from zsh.
- Device responded with `usb_speed=2`.

## Notes

- Global Homebrew Python now has `pyusb` installed, so no venv is required.
- The direct invocation form now works:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-pattern-clock-start --base-hz 20000000
```
