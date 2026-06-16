# HBProbe P4 macOS workflow skill

Date: 2026-06-17

## Scope

This report documents a workspace-local skill for the current macOS ESP32-P4 HBProbe setup only. It is not intended for the Windows board.

## Files added

- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`
- `skill/hbprobe-p4-macos-workflow/agents/openai.yaml`

## Fixed process

The workflow captures the confirmed local process so future work should not rely on hand-written commands:

- Use USB Serial/JTAG before asking for manual reset.
- Use ROM diagnostics with `--before no-reset --after no-reset --no-stub`.
- Clear only `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT` bit 2 in `LP_SYSTEM_REG_SYS_CTRL_REG` with mask `0x00000004`.
- Do not clear the whole LP system control register.
- Do not run parallel esptool commands on the same `/dev/cu.usbmodem*` port.
- After `boot-rom` or flashing, recover by clearing force-download bit and issuing USB Serial/JTAG hard reset.

## Current board assumptions

Counter12 pattern wiring is recorded as:

- `GPIO26..33 -> GPIO39..46`
- `GPIO20 -> GPIO47`
- `GPIO21 -> GPIO48`
- `GPIO22 -> GPIO49`
- `GPIO6 -> GPIO50`
- `GPIO23` reserved for RX clock output

Boot strap pins `GPIO34`, `GPIO35`, `GPIO36`, `GPIO37`, and `GPIO38` are excluded from pattern output use on this board.

## Counter/gap validation defaults

The script defaults to `rx-bytes=4096` for counter12 captures because current hardware tests showed:

- `rx-bytes=32768` reproduces approximately 44 us holes in the raw-buffer capture.
- `rx-bytes=4096` removes those long holes in the current direct PSRAM raw-buffer test.

This does not mean the 12-bit counter validation is complete. Existing transition errors still need Task3 work; the current default only avoids the known large gap mode.

## Commands

Check app:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py status
```

Recover from ROM/force-download:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py reset-to-app
```

Flash and recover:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Run safe counter12 capture:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py counter12-capture
```

## Validation

Results:

- `python3 -m py_compile skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`: pass
- Manual skill frontmatter check: pass
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py --help`: pass
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py status`: pass, HBProbe app responded

The standard `skill-creator/scripts/quick_validate.py` script could not run with the current global Python because `PyYAML` is not installed. I did not install global packages for this task.
