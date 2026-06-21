# HBView SPI4 Decode Check - 2026-06-21

## Goal

Use the second ESP32-P4 PARLIO TX testbench board to generate four SPI groups
and verify whether HBView can capture/decode the received HB LA data.

## Changes

- Added `spi4` TX pattern in `code/esp32p4_tb/main/esp32p4_tb.c`.
- Added `spi4` to the macOS workflow `tb-pattern` command.
- Added `code/hbprobe/tools/hb_prle_spi4_check.py` to parse HBView PRLE disk
  capture and decode SPI bytes.

## SPI4 TX Mapping

The TX testbench uses the existing 16-bit wiring:

| SPI group | Channels | Meaning | Target SCLK |
| --- | --- | --- | --- |
| bus0 | D0/D1/D2/D3 | SCLK/MOSI/MISO/CS | 300 kHz |
| bus1 | D4/D5/D6/D7 | SCLK/MOSI/MISO/CS | 7 MHz |
| bus2 | D8/D9/D10/D11 | SCLK/MOSI/MISO/CS | 13 MHz |
| bus3 | D12/D13/D14/D15 | SCLK/MOSI/MISO/CS | 19 MHz |

Format: CPOL=0, CPHA=0, MSB-first, CS low active, one byte per CS-low
transaction.

## Test Commands

Build/flash testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-flash-current
```

Start SPI4 pattern:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern spi4 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
```

I also retested with an 80 MHz TX sample clock to separate TX grid artifacts
from HB LA 40 MS/s sampling limits:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern spi4 --frequency-hz 80000000 --data-drive 1 --clk-drive 1
```

HBView capture:

```bash
python3 /Users/franklong/esp/HBView/tools/hbview_hbla_until_stopped_smoke.py --channels 16 --sample-rate 40000000 --seconds 0.2 --force
```

Decode check:

```bash
python3 code/hbprobe/tools/hb_prle_spi4_check.py --max-samples 2000000 --min-match-pct 90
```

The latest PRLE file was copied to:

```text
capture/hbview_spi4_40msps_300k_7m_13m_19m.prle
```

## Result

HBView capture completed:

```text
ok until-stopped channels=16 sample_rate=40000000 seconds=0.2 estimated_bps=80000000 stream_safe=False
```

Resolved HBView/P4 channel map was identity:

```text
enabled=0xffff raw=0xffff valid=0xffff raw_pairs=0xff l2p=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
```

80 MHz TX sample clock, HB LA 40 MS/s capture, 2M samples checked:

| Bus | Target | Measured median SCLK | Decoded bytes | MOSI valid | MISO valid | Result |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| bus0 | 300 kHz | 300.8 kHz | 1473 | 95.59% | 95.86% | PASS |
| bus1 | 7 MHz | 6.67 MHz | 34148 | 99.93% | 99.92% | PASS |
| bus2 | 13 MHz | 13.33 MHz | 61487 | 99.94% | 99.93% | PASS |
| bus3 | 19 MHz | 20.0 MHz | 47 | 0.00% | 10.64% | FAIL |

The 40 MHz TX sample clock run had the same conclusion: bus0/bus1/bus2 pass,
bus3 at 19 MHz fails.

## Interpretation

HBView can receive and decode the SPI groups at 300 kHz, 7 MHz, and 13 MHz
from the PRLE disk capture.

The 19 MHz SPI group does not decode reliably at HB LA 40 MS/s. This is
expected to be marginal because 19 MHz SPI is only about 2.1 samples per SCLK
period at 40 MS/s, with independent TX/RX clocks and jumper-wire SI limits. The
median edge estimator sees the clock near 20 MHz, but there is not enough sample
margin to reconstruct byte transactions reliably.

The `valid` columns test whether decoded bytes belong to the generated MOSI/MISO
byte streams. The `contiguous sequence` score printed by the tool is lower
because capture can start/stop mid-pattern and PRLE frame boundaries are not
treated as protocol transaction boundaries. For protocol decoder feasibility,
the valid-byte score is the relevant check.

## Next

- For HB LA 40 MS/s product validation, treat SPI decode above roughly 13 MHz as
  a marginal/board-SI-dependent case unless using external clocking or a higher
  capture rate.
- Add an HBView/libsigrok integration check that feeds the captured channels
  into the standard SPI decoder for bus0/bus1/bus2.
- If 19 MHz SPI decode must be claimed, test a product PCB or external-clocked
  capture path; the current jumper-wire dev setup is not a good basis for that
  claim.
