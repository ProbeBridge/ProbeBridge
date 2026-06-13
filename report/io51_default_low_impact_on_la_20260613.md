# IO51 Default-Low Impact On LA CH12

Date: 2026-06-13

## Question

The user previously requested GPIO51 to be configured as output-low to turn off an RGB LED. During LA validation, GPIO51 is now LA CH12. Confirm whether the earlier GPIO51 output-low behavior can affect the LA test.

## Finding

Yes, it can affect the LA test if that firmware behavior is active.

The earlier commit `cef7d68 Set IO51 default low` added:

```c
#define BOARD_DEFAULT_LOW_GPIO GPIO_NUM_51
```

and `board_default_gpio_init()` configured GPIO51 as:

```text
GPIO_MODE_OUTPUT
level = 0
drive = GPIO_DRIVE_CAP_1
```

That is incompatible with using GPIO51 as an LA input. If active, GPIO51 would be driven low by the P4 itself, so:

- GPIO26 -> GPIO51 loopback would read low even when GPIO26 drives high.
- LA CH12 would stay low.
- The result would match the observed failure: expected `0x1000`, actual `0x0000`.

## Current Firmware State

The later commit `288f4a1 Move LA inputs to GPIO39 through GPIO54` changed:

```c
#define BOARD_DEFAULT_LOW_GPIO GPIO_NUM_NC
```

and wrapped the default-low setup with:

```c
#if BOARD_DEFAULT_LOW_GPIO != GPIO_NUM_NC
...
#endif
```

So the current firmware no longer configures GPIO51 as default output-low at startup.

The current GPIO read diagnostic also calls `gpio_reset_pin(pin)` and configures the selected GPIO as input with no internal pulls before reading it. Therefore the current `gpio-read --gpio 51` and `gpio-loopback-read --dst-gpio 51` commands should not be affected by the old default-low firmware setting, assuming the latest firmware is running.

## Remaining Hardware Concern

Even though the firmware default-low setting is now disabled, GPIO51 is still physically shared with the RGB LED circuit on the board. That external circuit may still affect GPIO51 as an LA input, depending on how the LED is connected:

- If GPIO51 drives a simple LED or transistor input, the LED circuit can add load or a pull path.
- If GPIO51 drives a smart RGB LED data input, the load is usually lighter, but it is still a board-level connection on the LA signal.
- If any resistor, transistor, or LED path pulls GPIO51 low, GPIO26 may not be able to bring the node high reliably, especially with low drive strength and hand-held jumper contact.

This means GPIO51 is a poor candidate for a clean LA input unless the RGB LED circuit can be disconnected, isolated, or proven high impedance.

## Test Status

After confirming GPIO26 can output high externally, GPIO51 still read low in the diagnostic:

```text
GPIO26->GPIO51 low_read=0 high_read=0
GPIO26 and GPIO51 restored to input
```

Because the current firmware disables the default GPIO51 output-low behavior, this points away from the old firmware setting and toward one of:

- GPIO51 physical contact/test point issue
- RGB LED circuit holding or loading GPIO51
- wrong GPIO51 pad/probe point
- board-level routing conflict

## Recommendation

For HBProbe LA pin planning, avoid assigning GPIO51 to an LA channel if it remains connected to RGB LED circuitry. Prefer one of:

- move the RGB LED to a non-LA GPIO
- add a solder jumper / 0-ohm option to disconnect the LED from GPIO51 during LA use
- remove GPIO51 from the default 16-channel LA map and use a different clean GPIO
- keep GPIO51 as an optional/debug-only LA channel with a clear hardware note

For the current board, verify GPIO51 at the pad with GPIO26 held high. If GPIO51 pad is still low while GPIO26 is high and the jumper is confirmed, inspect the RGB LED circuit or board route before continuing LA CH12 validation.

## Final Update

The RGB LED was removed and the GPIO51 test connection was corrected. After that, GPIO51 passed both normal GPIO input readback and LA capture:

```text
GPIO26->GPIO51 low_read=0 high_read=1
GPIO26 and GPIO51 restored to input

CH12 single-wire:
expected static mask 0x1000 under compare mask 0xf000: OK over 1024 samples

CH12..CH15 0x5 pattern:
expected static mask 0x5000 under compare mask 0xf000: OK over 1024 samples

CH12..CH15 0xa pattern:
expected static mask 0xa000 under compare mask 0xf000: OK over 1024 samples
```

Final conclusion:

- The old firmware default-low setting would have been incompatible with using GPIO51 as LA CH12, but it is disabled in the current firmware.
- The remaining failure was hardware-side: RGB LED conflict and/or incorrect GPIO51 contact.
- With the LED removed and the connection corrected, GPIO51 works as LA CH12.
