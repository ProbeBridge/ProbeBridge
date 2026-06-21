# HBView SPI4 CS Timing Fix - 2026-06-21

## Goal

Fix the generated SPI4 waveform so CS has realistic timing:

- CS goes low before SCK starts.
- SCK starts only after several SCK periods of CS-low setup time.
- After the last SCK edge, CS remains low for several SCK periods.
- CS high is held for several SCK periods before the next transaction.

## Change

Updated the `spi4` generator in `code/esp32p4_tb/main/esp32p4_tb.c` from a
tightly coupled CS/SCK state machine to explicit phases:

1. `CS_HIGH`
2. `CS_SETUP_LOW`
3. `TRANSFER`
4. `CS_HOLD_LOW`

Default timing:

- CS-low setup: 2 SCK periods, minimum 4 TX samples.
- CS-low hold after final SCK: 2 SCK periods, minimum 4 TX samples.
- CS-high idle: 4 SCK periods, minimum 8 TX samples.

The SPI format is still CPOL=0, CPHA=0, MSB-first, one byte per CS-low
transaction.

## Test

Build and flash testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-flash-current
```

Start SPI4:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern spi4 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
```

HBView capture:

```bash
python3 /Users/franklong/esp/HBView/tools/hbview_hbla_until_stopped_smoke.py --channels 16 --sample-rate 40000000 --seconds 0.2 --force
```

PRLE decode check:

```bash
python3 code/hbprobe/tools/hb_prle_spi4_check.py --max-samples 2000000 --min-match-pct 90
```

## Results

40 MHz TX sample clock, 40 MS/s HB LA capture:

| Bus | Target | Median SCLK | MOSI valid | MISO valid | Result |
| --- | ---: | ---: | ---: | ---: | --- |
| bus0 D0-D3 | 300 kHz | 300.8 kHz | 98.56% | 97.90% | PASS |
| bus1 D4-D7 | 7 MHz | 6.67 MHz | 99.99% | 100.00% | PASS |
| bus2 D8-D11 | 13 MHz | 13.33 MHz | 99.59% | 97.55% | PASS |
| bus3 D12-D15 | 19 MHz | 20.0 MHz | 99.97% | 0.00% | PARTIAL |

80 MHz TX sample clock, 40 MS/s HB LA capture:

| Bus | Target | Median SCLK | MOSI valid | MISO valid | Result |
| --- | ---: | ---: | ---: | ---: | --- |
| bus0 D0-D3 | 300 kHz | 300.8 kHz | 98.09% | 98.31% | PASS |
| bus1 D4-D7 | 7 MHz | 6.67 MHz | 99.89% | 99.89% | PASS |
| bus2 D8-D11 | 13 MHz | 13.33 MHz | 99.95% | 99.95% | PASS |
| bus3 D12-D15 | 19 MHz | 20.0 MHz | 99.96% | 0.00% | PARTIAL |

## Interpretation

The CS timing bug is fixed. The previous "CS edge too close to SCK" waveform is
no longer used.

After the fix, HBView can decode:

- 300 kHz SPI MOSI/MISO
- 7 MHz SPI MOSI/MISO
- 13 MHz SPI MOSI/MISO
- 19 MHz SPI SCLK/CS/MOSI

The remaining failure is bus3 MISO on D14 at the 19 MHz group. It is stable and
byte-like, but does not match the generated expected MISO byte sequence. Because
MOSI on the same 19 MHz group passes, the remaining issue is likely the marginal
40 MS/s sampling phase / D14 jumper SI path near Nyquist, not the CS timing.

This should not be used as a product claim that 19 MHz SPI can be decoded at
40 MS/s on the current jumper-wire dev setup. For product validation, retest on
the PCB or use external clocking/higher sample rate.

## Next

- If 19 MHz SPI MISO must be validated on the dev setup, swap D14 with another
  known-good high bit or lower bus3 to 16 MHz to separate SI from decoder logic.
- Add a sigrok SPI decoder integration test for the three fully passing buses.
