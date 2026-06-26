# Start Glitch and Loop Count Fix

Date: 2026-06-26

## Observed

- When starting counter output, all 16 data channels showed a simultaneous
  pulse of about 22 us.
- The real counter waveform started about 4 ms later.
- A requested `loops=1` capture appeared to contain four counter periods on
  `txd15`.

## Analysis

- `loops=1` is not supposed to generate four counter periods.
  - Firmware-side definition: one loop is 65536 samples, `0x0000..0xffff`.
  - Expected `txd15`: one continuous high interval during the upper half of the
    counter range.
- The start pulse matched the old start sequence:
  - switch pins to PIO,
  - configure SM,
  - then spend several milliseconds filling the 65536-sample buffer and arming
    DMA.
- During that pre-DMA window, PIO owned the pins but was not yet producing the
  intended counter stream.

## Fix

- Reordered `parallel_tx_start()` so all slow work happens while pins are still
  GPIO outputs low:
  - apply clock plan,
  - fill the 65536-sample buffer,
  - configure all DMA chunks.
- Then configure PIO internal pin latches low, including `tx_clk`.
- Only after that, switch the data/clock pins to PIO and immediately start the
  burst.
- Removed the early PIO pin claim during firmware init.

## Verification

Build passed:

```text
.\build.ps1
```

Firmware was flashed through RP2350 bootrom.

Runtime status checks after flashing:

```text
python tools\start_counter16.py 10MHz falling 1 --settle 0.2
sent=65536 blocks=8 dma=0 fifo_empty=1
```

```text
python tools\start_counter16.py 10MHz falling 4 --settle 0.2
sent=262144 blocks=32 dma=0 fifo_empty=1
```

```text
python tools\start_counter16.py 10MHz falling 5 --settle 0.2
sent=327680 blocks=40 dma=0 fifo_empty=1
```

HID remained responsive:

```text
python tools\gpio_hid.py 0 1 --hold-us 100 --timeout-ms 3000
gpio_drive pin=0 level=1 hold_us=100 status=0
```

## Capture Status

No new local waveform was captured in this run. The logic analyzer was
previously inaccessible from this process through sigrok with
`LIBUSB_ERROR_ACCESS`, so the pulse removal still needs bench waveform
confirmation.
