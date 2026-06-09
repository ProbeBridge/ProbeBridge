# HB Probe SWD SPI3 Decode Fix - 2026-06-09

## Problem

DSView SWD decode failed on the earlier SPI3 acceleration captures.

Two issues were identified:

- The SPI prototype used mode0 while the GPIO SWD implementation leaves SWCLK idle high. Releasing SPI mode0 back to GPIO high can add an extra rising edge at the end of a sequence.
- Several captures used `pulse_swd.py --fill 0xAA`. That pattern is useful for frequency and edge stability checks, but it is not a legal SW-DP request/ACK stream, so protocol decode failure is expected.

## Fix

Changed the SPI3 SWD output-sequence backend to SPI mode3:

- SCLK idles high.
- The first transaction edge is falling, then data is sampled on the following rising edge.
- Restoring GPIO high after SPI no longer creates a synthetic extra rising edge.

The SPI3 backend is still disabled by default and only enabled through vendor request `0x07`.

## Verification

Build and flash:

- `idf.py build` passed.
- Flashed to ESP32-P4 via `COM23`.

OpenOCD protocol validation:

- GPIO baseline capture: `capture\swd_spi3\swd_gpio_openocd_baseline_20260609_152318.sr/.dsl`
- SPI3 mode3 enabled capture: `capture\swd_spi3\swd_spi3_mode3_openocd_1m_20260609_152352.sr/.dsl`
- Both OpenOCD runs read `SWD DPIDR 0x6ba02477` and completed target examination.

Pattern validation:

- SPI3 mode3 1 MHz waveform capture: `capture\swd_spi3\swd_spi3_mode3_1m_swj_20260609_152119.sr/.dsl`
- Local timing analyzer reported about 1 MHz SWCLK burst and SWDIO stable on SWCLK rising edges.

## Usage

Use waveform stress pattern:

```text
python .\skill\pulse_swd.py --spi-accel on --spi-khz 1000 --loops 64 --bits 64 --fill 0xAA --delay 0
```

Use protocol-decodable OpenOCD capture stimulus:

```text
python .\skill\swd_openocd_stimulus.py --spi-accel on --spi-khz 1000 --adapter-khz 100
```
