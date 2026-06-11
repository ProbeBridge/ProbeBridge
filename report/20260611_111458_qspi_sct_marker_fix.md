# QSPI SCT Marker Trigger Fix - 2026-06-11 11:14:58

## Background

The external LA capture still showed only about 819 us of 80 MHz SCK in the GPIO48 high window.

That duration matches the earlier `single_80mhz` baseline transfer:

- 32764 bytes
- QSPI RX, 4 bits per SCK
- 80 MHz SCK
- Expected duration: about 819 us

The raw SCT ring test was not the waveform being triggered. GPIO48 was also asserted by `run_single_80mhz()`, so CH1 rising-edge capture could trigger on the baseline single transaction before the raw ring transfer started.

## Change

Only `code/hbprobe/main/main.c` was changed.

- Removed `MARKER_GPIO` high/low toggling from `run_single_80mhz()`.
- Kept `MARKER_GPIO` ownership in `run_raw_ring_80mhz()`.
- The CH1 trigger window now corresponds to the raw SCT ring transfer instead of the short single baseline transfer.

## Current Raw SCT Ring Test

- Host: `SPI2_HOST`
- Mode: raw GP-SPI2 DMA-controlled configurable segmented transfer attempt
- SCK: GPIO32
- CS: GPIO28
- IO0: GPIO30
- IO1: GPIO31
- IO2: GPIO29
- IO3: GPIO33
- Marker: GPIO48
- Clock target: 80 MHz
- Segment bytes: 4092
- Ring segments: 64
- Total mounted RX buffer: 261888 bytes
- Marker expected behavior: high only during raw SCT ring transfer

## Build And Flash

Build succeeded.

Flash to ESP32-P4 on `COM23` succeeded.

## Next Capture

Use CH1/GPIO48 as rising-edge trigger and CH3/GPIO32 as SCK.

Expected result after this fix:

- The first GPIO48 high window after reset should no longer be the 819 us baseline single transaction.
- The captured SCK window should correspond to the raw SCT ring path.
- If SCK still stops early, it is then a raw SCT implementation/descriptor issue rather than the previous marker-trigger ambiguity.

