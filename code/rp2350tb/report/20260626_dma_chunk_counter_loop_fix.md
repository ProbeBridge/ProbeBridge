# Counter16 Multi-loop DMA Chunk Fix

Date: 2026-06-26

## Problem

- The previous 128 KiB `DMA_SIZE_16` read-ring implementation was not valid for
  RP2350 DMA.
- RP2350 DMA `RING_SIZE` is a 4-bit field and supports at most 32768 bytes
  (`size_bits=15`). The previous `size_bits=17` exceeded the hardware field.
- Observed result from the bench: 5 loops had 4 normal loops and a bad fifth
  loop; after trying 4 loops there was no output.

## Fix

- Replaced the invalid large DMA ring with eight legal DMA chunks.
- Each chunk contains 8192 32-bit PIO FIFO words, exactly 32 KiB.
- Each DMA channel uses legal read wrapping with `RING_SIZE=15`.
- Eight data DMA channels chain chunk0 -> chunk1 -> ... -> chunk7 -> chunk0.
- IRQ only counts completed chunks and arms the final chunk to stop chaining.
  It does not refill data and is not in the loop-to-loop data path.
- PIO TX FIFO writes are back to 32-bit transfers, avoiding uncertainty around
  halfword writes to a 32-bit FIFO register.

## Verification

Build passed:

```text
.\build.ps1
build/pico2/parallel_tx_hid.uf2
```

Firmware was flashed through RP2350 bootrom.

Runtime smoke tests after flashing:

```text
python tools\start_counter16.py 10MHz falling 4 --settle 0.2
sent=262144 blocks=32 dma=0 fifo_empty=1
```

```text
python tools\start_counter16.py 10MHz falling 5 --settle 0.2
sent=327680 blocks=40 dma=0 fifo_empty=1
```

```text
python tools\start_counter16.py 40MHz falling 5 --settle 0.2
actual_clk=40000000 sys_clk=160000000 pio_clkdiv=2
sent=327680 blocks=40 dma=0 fifo_empty=1
```

HID remained responsive after the bursts:

```text
python tools\gpio_hid.py 0 1 --hold-us 100 --timeout-ms 3000
gpio_drive pin=0 level=1 hold_us=100 status=0
```

## Capture Status

Attempted to enumerate the Kingst logic analyzer for wave evidence:

```text
sigrok-cli --scan
```

Result:

```text
kingst-la2016: Cannot open device: LIBUSB_ERROR_ACCESS.
kingst-la2016: Cannot communicate to MCU firmware.
```

No new waveform file was generated in this run because the analyzer was not
accessible through sigrok from this process.
