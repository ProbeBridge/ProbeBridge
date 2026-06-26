# Idle GPIO Input Pull-down Change

Date: 2026-06-26

## Scope

Changed the firmware idle/default GPIO state from output-low to input with pull-down enabled.

## Changes

- Replaced `parallel_tx_all_gpio_outputs_low()` with `parallel_tx_all_gpio_inputs_pulldown()`.
- On reset/init, after `stop`, and after finite PIO/DMA burst drain, all bank0 GPIOs are restored to input pull-down.
- HID/CDC `GPIO_DRIVE` now:
  - stops PIO TX,
  - restores all GPIOs to input pull-down,
  - temporarily drives the selected GPIO for `hold_us`,
  - restores all GPIOs to input pull-down before ACK.
- README updated to describe the new idle state and GPIO drive behavior.

## Build

Build passed:

```text
.\build.ps1
build/pico2/parallel_tx_hid.uf2
```

## Flash Attempt

Flashing was attempted but the board was not visible as the parallel TX HID/CDC device or as a bootrom disk:

```text
python tools/enter_bootrom.py --transport hid
failed to enter bootrom: hid: HID boot command failed: open failed

python tools/enter_bootrom.py --transport cdc
failed to enter bootrom: cdc: parallel_tx CDC port not found
```

Detected serial device was only `COM23` CP210x. No `RPI`/`PICO` bootrom disk was present.
