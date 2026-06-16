---
name: hbprobe-p4-macos-workflow
description: Fixed macOS-only workflows for this ESP32-P4 HBProbe board in the ProbeBridge workspace. Use when working on local P4 firmware flashing, USB Serial/JTAG ROM recovery, force-download boot cleanup, LA raw-buffer capture, or counter12 gap validation on the current macOS development machine. Do not use for Windows or another board.
---

# HBProbe P4 macOS Workflow

This skill is only for `/Users/franklong/ProbeBridge` on macOS with the current ESP32-P4 board. Do not apply it to the Windows board or any other hardware setup.

Use the bundled script as the source of truth instead of rewriting terminal commands:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py <command>
```

## Hard Rules

- Do not ask for manual reset while USB Serial/JTAG is available. Use the script reset/recovery commands first.
- Do not clear all of `LP_SYSTEM_REG_SYS_CTRL_REG`. Only clear `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT` bit 2 with mask `0x00000004`.
- Use `--before no-reset --after no-reset --no-stub` for ROM register diagnostics.
- Do not run parallel esptool operations on the same `/dev/cu.usbmodem*` port.
- After `boot-rom` or flashing, if HBProbe does not re-enumerate, clear force-download bit 2 and hard-reset through USB Serial/JTAG.
- Avoid boot strap pins `GPIO34`, `GPIO35`, `GPIO36`, `GPIO37`, and `GPIO38` for pattern outputs on this board.
- For current counter/gap validation, default to `rx-bytes=4096`. `rx-bytes=32768` is known to reproduce about 44 us holes in direct raw-buffer captures.

## Current Board Wiring

Counter12 pattern mapping:

- `GPIO26..33 -> LA0..LA7 / GPIO39..46`
- `GPIO20 -> LA8 / GPIO47`
- `GPIO21 -> LA9 / GPIO48`
- `GPIO22 -> LA10 / GPIO49`
- `GPIO6 -> LA11 / GPIO50`
- `GPIO23` is reserved for RX clock output.

## Common Commands

Check whether HBProbe app is alive:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py status
```

Read ROM strap and force-download registers without resetting:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py rom-regs
```

Clear force-download bit and reset back to app:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py reset-to-app
```

Flash current firmware and recover to app:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Build current firmware without flashing:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Run the current safe counter12 direct raw-buffer capture and analyzer:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py counter12-capture
```

## Interpretation Notes

- `rx-bytes=4096` currently removes the large repeated 44 us holes seen with `rx-bytes=32768`.
- Counter transition errors are not yet considered fixed. A clean Task0 mitigation means no long runs/gaps first; Task3 still requires correct 12-bit counter sequence validation.
- Normal 40 MHz streaming is not the correct path for high-rate 16-channel capture. Use direct PSRAM raw-buffer capture for bounded high-rate raw acquisition.
