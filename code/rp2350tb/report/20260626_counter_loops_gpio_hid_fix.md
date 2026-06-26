# Counter Loop Count and GPIO HID Robustness

Date: 2026-06-26

## Issues

- `python tools/gpio_hid.py 0 1 --hold-us 10000` did not produce a visible pulse.
- `tools/start_counter16.py ... --burst-words 409600` still stopped at one
  `counter16` period because firmware clamped `burst_words` to two DMA buffers
  (`32768 * 2 = 65536`).

## Changes

- `gpio_hid.py`
  - Enumerates all `VID_CAFE:PID_4010` HID interfaces and tries each path.
  - Tries both HID report formats:
    - report ID 0 + payload
    - payload without report ID
  - This avoids silently writing to the wrong HID collection on a composite USB
    device.
- Firmware DMA output
  - Removed the `burst_words <= 65536` clamp.
  - Added finite ping-pong DMA refill: when one DMA channel completes, its
    buffer is refilled and re-armed while the other channel is running.
  - This allows multi-period finite counter output while still ending cleanly.
- `start_counter16.py`
  - Removed `--counter-start`.
  - Removed `--burst-words`.
  - Added positional `loops`, default `1`.
  - Sends `burst_words = loops * 65536` and always starts at counter `0`.

## Usage

```powershell
python tools/start_counter16.py 10MHz rising
python tools/start_counter16.py 10MHz falling 5 --port COM29
```

The second command outputs five full `counter16` cycles.

## Verification

Build and script syntax checks passed:

```text
python -m py_compile tools/gpio_hid.py tools/start_counter16.py
.\build.ps1
```

Output:

```text
build/pico2/parallel_tx_hid.uf2
```

Board-level waveform verification was not run in this step.
