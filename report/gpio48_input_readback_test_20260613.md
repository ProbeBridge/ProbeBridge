# GPIO48 Input Readback Test

Date: 2026-06-13

## Context

LA CH9 / GPIO48 failed in the static loopback test:

- Wiring: GPIO27 -> GPIO48
- Expected LA sample bit: `0x0200`
- Actual LA sample bit: `0x0000`

GPIO48 was then driven directly as an output and observed by DSLogic. The user reported a 76 Hz square wave, so GPIO48 pad output and external probing are functional.

The remaining question is whether GPIO48 can be read as a normal GPIO input. If normal GPIO input works but PARLIO LA capture still misses it, the failure is likely in GPIO matrix/PARLIO input routing or LA configuration. If normal GPIO input also fails, the problem is lower level: pad input, board routing, connection, or external electrical state.

## Firmware Changes

Added EP0 vendor requests:

```text
HBPROBE_REQ_GPIO_PIN_READ = 0x10
HBPROBE_REQ_BOOT_ROM_EP0  = 0x11
```

`HBPROBE_REQ_GPIO_PIN_READ`:

- `wValue`: GPIO number
- configures that GPIO as input with no pulls
- reads `gpio_get_level()`
- returns:

```c
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t gpio;
    uint16_t level;
} hbprobe_gpio_pin_read_info_t;
```

`HBPROBE_REQ_BOOT_ROM_EP0`:

- calls the same ROM download reboot path previously used by the CMSIS-DAP vendor command
- avoids macOS CMSIS-DAP interface claim failures for future flashing

## PC Tool Changes

Added:

```bash
gpio-read --gpio 48
gpio-loopback-read --src-gpio 27 --dst-gpio 48
```

`gpio-loopback-read` sequence:

1. Configure destination GPIO48 as input.
2. Drive source GPIO27 low.
3. Read GPIO48.
4. Drive GPIO27 high.
5. Read GPIO48.
6. Restore both GPIO27 and GPIO48 to input mode.

Expected pass result:

```text
GPIO27->GPIO48 low_read=0 high_read=1
```

## Build Result

Firmware build passed:

```text
Generated .../code/hbprobe/build/hbprobe.bin
hbprobe.bin binary size 0xb71b0 bytes. Smallest app partition is 0x100000 bytes. 0x48e50 bytes (28%) free.
Project build complete.
```

## Next Step

The build was flashed through `/dev/cu.usbmodem11301`:

```text
Chip type:          ESP32-P4 (revision v1.3)
USB mode:           USB-OTG
MAC:                30:ed:a0:e3:49:09
Hash of data verified.
Hard resetting with a watchdog...
Done
```

After reset, the HB Probe USB vendor device re-enumerated.

The GPIO27 to GPIO48 readback command was run:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py gpio-loopback-read --src-gpio 27 --dst-gpio 48
```

Result:

```text
GPIO27->GPIO48 low_read=0 high_read=1
{'low': {'magic': 1196443983, 'gpio': 48, 'level': 0}, 'high': {'magic': 1196443983, 'gpio': 48, 'level': 1}}
GPIO27 and GPIO48 restored to input
```

Interpretation:

- GPIO48 normal GPIO input path works.
- GPIO27 to GPIO48 physical connection works for static low/high levels.
- The earlier CH9 failure is therefore more likely in the PARLIO/LA input routing, channel mapping, or interaction with GPIO48 alternate configuration rather than a dead pad or broken jumper.

Next diagnostic should focus on LA/PARLIO:

1. Re-run CH8..CH11 static LA capture after this firmware flash to confirm the failure still reproduces.
2. If CH9 still fails, inspect the PARLIO GPIO matrix setup for GPIO48 and whether GPIO48 has a special restriction or conflicting function after being used by debug/toggle code.
3. Consider adding a narrow LA debug path that captures raw PARLIO words before BitScrambler, so GPIO48 can be checked before channel-major reorder.

## LA Re-Test After GPIO Readback Firmware

After the GPIO readback firmware was flashed, the LA CH9 path was re-tested with the same wiring:

```text
GPIO27 -> GPIO48 / LA CH9
loopback mask 0x2
expected static mask 0x0200 under compare mask 0x0f00: OK over 1024 samples
preview: 0x0200 repeated
captured_len=2048 captured=1 overflow=0 last_error=0
```

The full CH8..CH11 group was then re-tested:

```text
0x5 pattern:
expected static mask 0x0500 under compare mask 0x0f00: OK over 1024 samples
preview: 0x0500 repeated

0xa pattern:
expected static mask 0x0a00 under compare mask 0x0f00: OK over 1024 samples
preview: 0x0a00 repeated

loopback disabled after test
```

Updated interpretation:

- GPIO48 output works, confirmed externally by DSLogic.
- GPIO48 normal GPIO input works, confirmed by GPIO27 -> GPIO48 readback.
- LA/PARLIO CH9 now also works after reflashing the GPIO readback firmware and reinitializing the pin states.
- The earlier CH9 failure is likely due to transient pin state/configuration pollution from the previous GPIO48 output/toggle experiments or an earlier incomplete restoration to input mode, not a persistent hardware or PARLIO mapping defect.
