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
- When more than one ESP32-P4 USB Serial/JTAG port is present, never infer the target from `/dev/cu.usbmodem*` numbering. The script binds roles by USB serial: HBProbe main board `30:ED:A0:E3:49:09`, PARLIO TX testbench `30:ED:A0:E3:10:EF`. Run `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py ports` to inspect. Override with `HB_P4_ROM_SERIAL` / `HB_P4_TB_SERIAL` if the boards change.
- Do not clear all of `LP_SYSTEM_REG_SYS_CTRL_REG`. Only clear `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT` bit 2 with mask `0x00000004`.
- Use `--before no-reset --after no-reset --no-stub` for ROM register diagnostics.
- Do not run parallel esptool operations on the same `/dev/cu.usbmodem*` port.
- After `boot-rom` or flashing, if HBProbe does not re-enumerate, clear force-download bit 2 and use USB Serial/JTAG watchdog reset. On this board `hard-reset`/RTS is not reliable.
- Product LA validation must not require a full P4 reset before every capture. Use the firmware LA soft cleanup path first: `HBPROBE_REQ_LA_RESET` stops stale LA capture, GPIO trigger, PRLE USB stream, and internal pattern sources, then the host waits at least 50 ms before restarting a pattern source. `--no-la-soft-cleanup` is diagnostic-only.
- Avoid boot strap pins `GPIO34`, `GPIO35`, `GPIO36`, `GPIO37`, and `GPIO38` for pattern outputs on this board.
- The historical direct raw-buffer 44 us blank-window issue is a readback-window safety problem unless proven otherwise: direct DMA may continue writing after the target is reached until the stop task disables PARLIO. Use `pwm-gap-check` with the default 4MB payload / 1MB target / `rx-bytes=32768`; do not trust `.sr` readback when `partial_bytes_total > payload_bytes`.
- For counter12 validation, default to `rx-bytes=4096` until the physical 12-bit loopback is proven clean.

## Current Board Wiring

Counter12 pattern mapping:

- `GPIO26..33 -> LA0..LA7 / GPIO39..46`
- `GPIO20 -> LA8 / GPIO47`
- `GPIO21 -> LA9 / GPIO48`
- `GPIO22 -> LA10 / GPIO49`
- `GPIO6 -> LA11 / GPIO50`
- `GPIO13 -> LA12 / GPIO52`
- `GPIO14 -> LA13 / GPIO53`
- `GPIO15 -> LA14 / GPIO54`
- `GPIO12 -> LA15 / GPIO11`
- `GPIO23` is reserved for internal RX clock output.
- Source-clocked counter/gray tests use `GPIO17 -> GPIO16` for TX clock to RX external clock.
- For `counter15clk` / `gray15clk`, `GPIO17` is also connected to LA15 / `GPIO11`.
  In these modes firmware does not drive `GPIO12` as D15 data; D0..D14 carry the counter/gray value and D15 is the sample clock monitor.
- `counter14clk` / `gray14clk` use the same wiring but keep the pattern payload in internal DMA RAM for high-speed source validation; D0..D13 carry data and D14 is fixed.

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

This command also reboots the P4 back to the app first by default. Direct raw-buffer setup can fail with `setup_stage=3` / `0x101` after prior LA or PRLE runs leave the internal DMA heap fragmented.

Run the 16-channel walking-one-hot dynamic pin-order check:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py walking16-capture
```

This verifies all LA0..LA15 loopback pins dynamically, including the remapped
`GPIO13/14/15 -> GPIO52/53/54` and `GPIO12 -> GPIO11` high bits. The analyzer
skips the startup window by default and checks the steady-state one-hot order.

Run the current Task0 PWM direct raw-buffer gap check:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py pwm-gap-check
```

Run source-clocked 15-bit gray/counter validation:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py counter16-clocked-capture --pattern gray15clk
```

For the internal-RAM high-speed source sanity check:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py counter16-clocked-capture --pattern gray14clk --clock-hz 20000000,40000000
```

Default wiring is `GPIO17 -> GPIO16` and `GPIO17 -> LA15/GPIO11`. The default
capture path uses raw-buffer direct PSRAM mode with external RX clock. Use
`--rx-clock internal --decode-mode clock-edge` when validating D15 edge decoding
with an oversampling clock.

This command reboots the P4 back to the app first by default. That is intentional: direct raw-buffer setup needs a clean internal DMA heap, and earlier LA/PRLE runs can leave the heap fragmented enough to make the setup fail before sampling. The default payload is larger than the target so late callbacks after the target do not overwrite the logical readback window. Avoid using an 8MB direct payload for this quick check until the no-callback large-descriptor case is investigated.

Run D15 coarse-trigger plus PC-side sample-accurate Gray16 window extraction:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py gray16-trigger-capture
```

This sweeps 10/20/40MS/s by default. It uses D15 / LA15 as the GPIO coarse
trigger, direct PSRAM raw-buffer capture, reads back the bounded raw window, and
writes full and trigger-cropped `.raw`, `.sr`, `.dsl`, and `.json` files under
`capture/`. This workflow does not reset the P4 by default; the inner
`la-validate-counter` command performs LA soft cleanup plus a 50 ms settle before
starting Gray16 output. Use `--reset-first` only for recovery-oriented diagnosis.
The PC-side trigger search scans decoded samples from the beginning of readback,
but uses the firmware GPIO byte snapshot to ignore early pre-arm edges on
periodic D15/Gray signals.

Control the second ESP32-P4 PARLIO TX testbench board:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-flash-current
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern gray16 --frequency-hz 40000000
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern spi4 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern stop
```

On this macOS bench the TX testbench USB Serial/JTAG suffix can change after
reset or reconnect. The workflow resolves it by serial `30:ED:A0:E3:10:EF`
unless `HB_P4_TB_SERIAL` or `HB_P4_TB_PORT` is set. The TX testbench shifts PARLIO data on the rising edge
(`PARLIO_SHIFT_EDGE_POS`), so HB LA external-clock captures from this board
should use `--rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg`.
The current testbench firmware starts `counter16 10000000` automatically on
boot, so HBView/device-option checks have a stable low-speed 16-bit counter
source without sending a separate serial command.
The `spi4` pattern uses the same D0..D15 wiring as the counter sources and
generates four CPOL=0/CPHA=0 MSB-first SPI groups:
`D0/D1/D2/D3 = SCLK/MOSI/MISO/CS @ 300 kHz`,
`D4/D5/D6/D7 @ 7 MHz`, `D8/D9/D10/D11 @ 13 MHz`, and
`D12/D13/D14/D15 @ 19 MHz`. Use a 40 MHz TX sample clock for this pattern.

## Interpretation Notes

- `pwm-gap-check` analyzes D2/D3 rather than D0/D1 because D0 is at the 40MS/s Nyquist edge with a 20MHz source.
- Counter transition errors are not considered fixed. `counter12-capture` uses `--fail-on-errors`; Task3 requires zero transition errors, zero long runs, and zero short runs after wiring is clean.
- Normal 40 MHz streaming is not the correct path for high-rate 16-channel capture. Use direct PSRAM raw-buffer capture for bounded high-rate raw acquisition.
- A failed no-reset capture should be debugged as stale LA submodule state or start-order timing first, not worked around with an unconditional MCU reset.
