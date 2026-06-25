# Bootrom Entry Verification

Date: 2026-06-25

## Scope

Both host-control paths must be able to request RP2350 USB bootrom disk mode:

- HID command path
- CDC/UART console command path

## Firmware Updates

- HID boot magic now accepts both spellings:
  - `PICOBOOT`
  - `PICOBoot`
- CDC/UART console accepts these bootrom aliases:
  - `boot`
  - `bootrom`
  - `usb_boot`
  - `reset_usb_boot`
- Added host helper:

```powershell
python tools\enter_bootrom.py --transport hid
python tools\enter_bootrom.py --transport cdc --port COM29
```

## Verification

The updated UF2 was flashed through the RP2350 bootrom disk.

CDC/UART path:

```powershell
python tools\enter_bootrom.py --transport cdc --port COM29 --settle 3
```

Result:

- command reported success
- RP2350 bootrom disk appeared as `N: RP2350`

HID path:

```powershell
python tools\enter_bootrom.py --transport hid --settle 3
```

Result:

- command reported success
- RP2350 bootrom disk appeared as `N: RP2350`

After both checks, the application UF2 was copied back to the bootrom disk and
the device re-enumerated as `COM29`, VID/PID `CAFE:4010`.

## Status

Pass. Both HID and CDC/UART command paths can enter bootrom disk mode.
