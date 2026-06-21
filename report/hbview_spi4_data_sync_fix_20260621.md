# HBView SPI4 Data/SCK Synchronization Fix - 2026-06-21

## Goal

Fix the generated SPI4 waveform so MOSI/MISO do not change while SCK is low,
and keep CS low for several SCK periods after the final bit.

## Changes

Updated `code/esp32p4_tb/main/esp32p4_tb.c`:

- Added explicit timing constants:
  - `TB_SPI4_CS_SETUP_SCK_CYCLES = 2`
  - `TB_SPI4_CS_HOLD_SCK_CYCLES = 2`
  - `TB_SPI4_CS_HIGH_SCK_CYCLES = 4`
- Kept the existing `CS_HIGH -> CS_SETUP_LOW -> TRANSFER -> CS_HOLD_LOW`
  state machine.
- Moved bit advance/load out of the SCK-low path.
- MOSI/MISO now load the next bit only while SCK is high.
- The final bit is followed by an SCK falling edge and then a dedicated
  CS-low hold stage before CS is raised.

This keeps SCK-low samples stable and makes the generated waveform easier for
logic analyzer decoders to interpret.

## Test Commands

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-flash-current
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern spi4 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
python3 /Users/franklong/esp/HBView/tools/hbview_hbla_until_stopped_smoke.py --channels 16 --sample-rate 40000000 --seconds 0.2 --force
python3 code/hbprobe/tools/hb_prle_spi4_check.py --max-samples 2000000 --min-match-pct 90
```

## Result

Build and flash succeeded.

HBView capture succeeded:

```text
ok until-stopped channels=16 sample_rate=40000000 seconds=0.2 estimated_bps=80000000 stream_safe=False
```

Decode result:

| Bus | Target | Median SCLK | MOSI valid | MISO valid | Result |
| --- | ---: | ---: | ---: | ---: | --- |
| bus0 D0-D3 | 300 kHz | 300.8 kHz | 93.36% | 96.90% | PASS |
| bus1 D4-D7 | 7 MHz | 6.67 MHz | 93.90% | 93.97% | PASS |
| bus2 D8-D11 | 13 MHz | 13.33 MHz | 98.57% | 96.88% | PASS |
| bus3 D12-D15 | 19 MHz | 20.0 MHz | 99.96% | 0.01% | PARTIAL |

## Interpretation

The waveform-generation issue is fixed:

- CS has setup/hold/high idle phases.
- The final bit is not immediately followed by CS high.
- MOSI/MISO no longer advance in the SCK-low path.

The remaining bus3 D14/MISO mismatch persists after fixing CS and data/SCK
synchronization. Since bus3 SCLK/CS/MOSI decode correctly at the same 19 MHz
group, this is now a separate high-speed lane/sample-margin issue rather than a
basic SPI waveform-generation bug.

## Next

- For decoder validation, use the fully passing 300 kHz, 7 MHz, and 13 MHz
  groups.
- To isolate 19 MHz D14/MISO, swap D14 with another lane or lower bus3 from
  19 MHz to 16 MHz on the current jumper-wire setup.
