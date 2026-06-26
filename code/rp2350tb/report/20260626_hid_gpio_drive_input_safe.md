# HID GPIO Drive and Input-safe Idle

Date: 2026-06-26

## Requirement

- Add a HID command to flip or drive an arbitrary GPIO level.
- PIO TX must be stopped before the GPIO operation.
- After the HID command completes, all pins must return to input state.
- On reset, all IO must initialize as inputs.

## Implementation

- Added `parallel_tx_all_gpio_inputs()`.
  - Iterates `0..NUM_BANK0_GPIOS-1`, so it covers RP2350A and RP2350B bank0 GPIO counts.
  - Sets every GPIO to SIO input, output latch low, pulls disabled.
- Changed idle behavior:
  - `parallel_tx_init()` restores all GPIO to input after PIO programs are loaded.
  - `parallel_tx_stop()` restores all GPIO to input.
  - finite burst completion restores all GPIO to input after DMA and PIO FIFO drain.
  - `parallel_tx_start()` reinitializes marker/data/clock pins before starting a burst.
- Added HID command `0x25 GPIO_DRIVE`.
  - Payload: `cmd, gpio, level, hold_us_le32`.
  - Execution order: stop PIO TX, restore all GPIO inputs, drive selected GPIO, delay, restore all GPIO inputs, ACK.
  - `hold_us=0` defaults to 1000 us; maximum is clamped to 1000000 us.
- Added matching CDC command for manual use:
  - `gpio <pin> <level> [hold_us]`
- Added host helper:
  - `python tools/gpio_hid.py <pin> <level> --hold-us <us>`

## Verification

Build passed:

```text
.\build.ps1
```

Output:

```text
build/pico2/parallel_tx_hid.uf2
```

No board-level GPIO or logic-analyzer test was run, per the request to stop testing for now.
