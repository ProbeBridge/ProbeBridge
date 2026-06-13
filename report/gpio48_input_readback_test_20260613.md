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

Flash this build, then run:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py gpio-loopback-read --src-gpio 27 --dst-gpio 48
```

Interpretation:

- PASS: GPIO48 normal GPIO input path works; investigate PARLIO/LA input routing for CH9.
- FAIL: GPIO48 input does not follow GPIO27; inspect pad input path, board route, or external electrical state.
