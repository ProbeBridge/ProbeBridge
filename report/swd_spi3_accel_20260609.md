# HB Probe SWD SPI3 Acceleration Report - 2026-06-09

## Scope

- Added an experimental GP-SPI3 backend for CMSIS-DAP SWD/SWJ output-only sequences.
- Default remains the original GPIO bitbang SW-DP path.
- SPI3 acceleration is enabled only by vendor request `HBPROBE_REQ_SET_SWD_SPI_ACCEL` (`0x07`).

## Implementation

- Vendor control:
  - `bRequest = 0x07`
  - `wValue = 0`: disable SPI3 acceleration
  - `wValue != 0`: enable SPI3 acceleration
  - `wIndex`: requested SPI SWCLK in kHz, clamped by firmware to `100..80000`
- Accelerated paths:
  - `SWJ_Sequence(count, data)`
  - `SWD_Sequence(info, swdo, swdi)` only when `SWD_SEQUENCE_DIN` is not set
- Non-accelerated paths still use GPIO bitbang:
  - SWD ACK/read turnaround
  - `SWD_Transfer`
  - all GPIO mode operation when vendor acceleration is disabled
- The SPI3 output pins are reconnected before each SPI transaction, then restored to GPIO control after the transaction so normal GPIO bitbang can continue.

## PC Test Script

`skill/pulse_swd.py` now supports:

```text
--spi-accel keep|on|off
--spi-khz <100..80000>
```

Example:

```text
python .\skill\pulse_swd.py --spi-accel on --spi-khz 10000 --loops 128 --bits 64 --fill 0xAA --delay 0
```

## Build And Flash

- Build passed with ESP-IDF 6.0.1.
- Flashed to ESP32-P4 over `COM23`.
- Final firmware keeps SPI3 CS disabled (`spics_io_num = -1`) and uses only P4 GPIO47/GPIO48 for SWDIO/SWCLK.

## Logic Analyzer Results

Channels:

- CH8: P4 GPIO47 / SWDIO
- CH9: P4 GPIO48 / SWCLK
- CH10: SWO
- CH11: NRST

Captured files retained under `capture\swd_spi3` and converted to DSView `.dsl`.

| Requested SPI SWCLK | LA samplerate | Observed burst result | Capture |
| --- | ---: | ---: | --- |
| GPIO baseline 100 kHz | 100 MHz | 104.659 kHz median burst | `swd_gpio_swj_baseline_20260609_145909.sr/.dsl` |
| 1 MHz | 100 MHz | 1.000 MHz median, SWDIO stable 100% | `swd_spi3_1m_swj_no_cs_final_20260609_151215.sr/.dsl` |
| 10 MHz | 500 MHz | 10.000 MHz median, SWDIO stable 100% | `swd_spi3_10m_swj_20260609_150752.sr/.dsl` |
| 40 MHz | 500 MHz | about 40.008 MHz average | `swd_spi3_40m_swj_20260609_150812.sr/.dsl` |
| 60 MHz | 500 MHz | about 59.94 MHz average | `swd_spi3_60m_swj_20260609_150905.sr/.dsl` |
| 64 MHz | 500 MHz | fell back to about 41.6 MHz | `swd_spi3_64m_swj_20260609_150953.sr/.dsl` |
| 70 MHz | 500 MHz | fell back to about 4.44 MHz | `swd_spi3_70m_swj_20260609_150925.sr/.dsl` |
| 80 MHz | 500 MHz | fell back to about 13.3 MHz | `swd_spi3_80m_swj_20260609_150832.sr/.dsl` |

## Findings

- The first failed SPI3 attempts were caused by restoring GPIO matrix immediately after SPI bus initialization. That disconnected the SPI3 SCLK/MOSI output signals from GPIO48/GPIO47. The final code reconnects SPI3 signals before each transaction.
- Low-speed SPI3 output is confirmed working without CS.
- 60 MHz is the highest confirmed normal SPI3 SWCLK result in this test pass.
- Requests at 64/70/80 MHz are non-monotonic and select unexpected lower effective clocks. This looks like ESP-IDF/P4 SPI3 clock-divider or clock-source selection behavior, not an SWD pin wiring issue.

## 2026-06-09 SW-DP Decode Fix

After manual DSView inspection, the SPI mode0 prototype was found to be a bad fit for the CMSIS-DAP GPIO SWD idle convention:

- GPIO bitbang leaves SWCLK high.
- SPI mode0 idles SCLK low.
- Restoring GPIO after a mode0 SPI transaction can create an extra low-to-high SWCLK edge at the end of each sequence.
- That extra edge can shift DSView SWD decode bit boundaries.

The SPI3 device was changed to mode3. In mode3, SCLK idles high, starts with a falling edge, and presents data for the following rising edge. This matches the existing CMSIS-DAP bitbang convention more closely and avoids the extra rising edge when GPIO control is restored.

Important decode note:

- The `pulse_swd.py --fill 0xAA` captures are deterministic waveform stress patterns, not valid SW-DP request/ACK transactions. DSView protocol decode can fail on those captures even when timing is electrically correct.
- For protocol decode validation, use an OpenOCD capture.

New validation captures:

| Mode | Result | Capture |
| --- | --- | --- |
| GPIO OpenOCD baseline | OpenOCD read `SWD DPIDR 0x6ba02477`; local analyzer decoded `OK=363`, `WAIT=66`, `FAULT=8` | `swd_gpio_openocd_baseline_20260609_152318.sr/.dsl` |
| SPI3 mode3 enabled, 1 MHz sequence accel | OpenOCD read `SWD DPIDR 0x6ba02477`; local analyzer decoded `OK=362`, `WAIT=66`, `FAULT=8` | `swd_spi3_mode3_openocd_1m_20260609_152352.sr/.dsl` |
| SPI3 mode3 1 MHz pattern | 1 MHz SWCLK burst, SWDIO stable at rising edge, pattern-only capture | `swd_spi3_mode3_1m_swj_20260609_152119.sr/.dsl` |

## Next Work

- Read or expose the SPI driver's actual selected frequency for each request, then map valid SPI3 clock bins instead of accepting arbitrary kHz.
- Try explicit SPI clock source selection or lower-level GPSPI register setup to target 80 MHz.
- After output-only sequence acceleration is stable, evaluate whether SWD write data phases can be batched through SPI while keeping ACK/read turnaround on GPIO.
