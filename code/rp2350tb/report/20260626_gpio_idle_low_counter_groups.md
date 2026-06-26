# GPIO Idle Low and Counter Group Output

Date: 2026-06-26

Superseded note: the 128 KiB DMA read-ring approach described below was later
found invalid on RP2350 because DMA `RING_SIZE` is limited to 32768 bytes. The
counter loop implementation was replaced by the eight 32 KiB DMA chunk design
documented in `report/20260626_dma_chunk_counter_loop_fix.md`.

## Changes

- GPIO idle policy changed from input/high-Z back to driven-low output.
  - On firmware init, all bank0 GPIOs are configured output low.
  - After `stop`, finite PIO burst completion, and GPIO HID operations, GPIOs
    remain outputs instead of being restored to inputs.
  - Drive strength is the weakest available setting used by this firmware:
    `GPIO_DRIVE_STRENGTH_2MA`, with slow slew.
- `GPIO_DRIVE` now restores only the selected GPIO to its previous level after
  `hold_us`.
  - It still stops PIO TX before driving the GPIO.
  - It no longer leaves pins as inputs after the command.
- Counter multi-loop output uses one continuous DMA transfer with read-address
  ring wrap.
  - Firmware preloads one full 65536-sample `counter16` table.
  - Each sample is stored as a 16-bit halfword, so one full period is 128 KiB.
  - The DMA buffer is aligned to 128 KiB and DMA read ring is set to 17 address
    bits, so the read address wraps directly from `0xffff` back to `0x0000`.
  - `tools/start_counter16.py <freq> <edge> 5` sends `burst_words=65536*5`
    and starts one no-gap transfer.
  - This avoids high-frequency artifacts from interrupt-time buffer refill while
    preserving gapless loop-to-loop output.
  - `random16` bursts are capped at 65536 samples so the output does not
    silently repeat one precomputed random period.

## Usage

```powershell
python tools/gpio_hid.py 0 1 --hold-us 10000
python tools/start_counter16.py 10MHz rising 5 --port COM29
```

## Verification

Script syntax checks passed:

```text
python -m py_compile tools/start_counter16.py tools/gpio_hid.py
```

Firmware build passed:

```text
.\build.ps1
```

Output:

```text
build/pico2/parallel_tx_hid.uf2
```

ELF symbol check:

```text
tx_buffer address=0x20020000 size=0x20000
```

The buffer is 128 KiB and 128 KiB aligned.

Flashed:

```text
copy build/pico2/parallel_tx_hid.uf2 N:\parallel_tx_hid.uf2
```

Runtime smoke tests passed after flashing:

```text
python tools\gpio_hid.py 0 1 --hold-us 100 --timeout-ms 3000
gpio_drive pin=0 level=1 hold_us=100 status=0
```

```text
python tools\start_counter16.py 1MHz rising 1 --settle 0.05
loaded=65536 sent=65536 blocks=1
```

```text
python tools\start_counter16.py 10MHz falling 2 --settle 0.05
loaded=65536 sent=131072 blocks=1
```
