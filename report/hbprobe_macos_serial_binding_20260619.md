# macOS ESP32-P4 Serial Binding

Date: 2026-06-19

## Problem

The local bench has two ESP32-P4 USB Serial/JTAG devices connected at the same
time. macOS `/dev/cu.usbmodem*` suffixes are not stable enough to infer board
roles. During recovery work this can target the PARLIO TX testbench when the
HBProbe main board was intended.

## Binding

The macOS workflow now binds board roles by USB Serial/JTAG serial number:

```text
HBProbe main board      30:ED:A0:E3:49:09
PARLIO TX testbench     30:ED:A0:E3:10:EF
```

Current local enumeration:

```text
/dev/cu.usbmodem11101 serial=30:ED:A0:E3:49:09 role=hbprobe
/dev/cu.usbmodem101   serial=30:ED:A0:E3:10:EF role=tx-testbench
/dev/cu.usbmodem0001A00000001 serial=0001A0000000 product=HB Probe Basic
```

The HBProbe HS application CDC/vendor device is not a flashing target.

## Files Changed

- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `report/la_prle_pair_policy_product_path_20260619.md`

## Workflow Changes

Added:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py ports
```

The command prints port, serial, VID/PID, USB location, product, and inferred
role.

`find_rom_port()` now resolves the HBProbe main board by:

1. explicit `--port`
2. `HB_P4_ROM_PORT`
3. `HB_P4_ROM_SERIAL`, defaulting to `30:ED:A0:E3:49:09`

TX testbench commands now resolve by:

1. explicit `--tb-port`
2. `HB_P4_TB_PORT`
3. `HB_P4_TB_SERIAL`, defaulting to `30:ED:A0:E3:10:EF`

The script refuses ambiguous ESP32-P4 USB Serial/JTAG auto-selection instead of
choosing the first `/dev/cu.usbmodem*` port.

## Validation

Port list:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py ports
```

Result: PASS. Roles were identified correctly.

Python syntax:

```text
python3 -m py_compile skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py
```

Result: PASS.

Firmware build:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: PASS.

Serial-bound flash of the HBProbe main board:

```text
python -m esptool --chip esp32p4 \
  -p /dev/cu.usbmodem11101 -b 460800 \
  --before usb-reset --after hard-reset write-flash @flash_args
```

Result: PASS. Esptool connected to MAC `30:ed:a0:e3:49:09`.

HBProbe HS control:

```text
LA status state=0 active=0 last_error=0
```

Result: PASS.

PRLE pair policy smoke:

```text
pair_policy_raw_mask = 0x04
pair_policy_mix_mask = 0x3b
raw_overflow = 0
encode_overflow = 0
psram_overflow = 0
```

Result: PASS.

## Next Step

Continue the product PRLE path from the validated serial-bound setup. The next
technical target is bounded-capture result handling and per-pair RAW/MIX
policy validation on real high-density patterns.
