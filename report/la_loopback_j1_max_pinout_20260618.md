# LA PARLIO Loopback J1 Pinout - 2026-06-18

Board: ESP32-P4-Function-EV-Board v1.4.

Goal: maximize PARLIO TX -> PARLIO RX loopback wires on the J1 header for LA backend testing. Temporary use of HBProbe SWD/CDC/SWO/T_NRST pins is allowed in this bench profile.

## Counting Rule

For a Dupont-wire loopback test where both the TX source and RX input must be on J1:

```text
data_pairs = floor((usable_j1_gpio - excluded_gpio - marker_gpio - clock_gpio_pair) / 2)
```

For this board:

- `usable_j1_gpio = 25` without resistor rework.
- `excluded_gpio = 1`: do not use `GPIO38 / J1-10` because it is `U0RXD` and is connected to CP2102N TXD, which can actively drive the line.
- `clock_gpio_pair = 2`: one `TX_CLK` output and one `RX_CLK_IN` input.
- `marker_gpio` depends on the debug profile.

Result:

| Profile | Markers kept | Data pairs |
| --- | ---: | ---: |
| debug, full markers | 5: GPIO26/27/32/33 plus GPIO48 trigger | 8 |
| debug, no trigger marker | 4: GPIO26/27/32/33 | 9 |
| max data, no markers | 0 | 11 |

This is only the J1 loopback limit. In a product board or a different fixture, PARLIO RX pins can be moved to non-J1 GPIOs, including pins used by onboard Ethernet PHY signals, as long as those pads are electrically usable for the intended test.

## Recommended First Test: 8 Data + 5 Markers

Use this first because it maps cleanly to the existing `8x8` raw-memory format and preserves all current marker pins.

| Signal | TX GPIO / J1 pin | RX GPIO / J1 pin | Notes |
| --- | --- | --- | --- |
| CLK | GPIO23 / J1-7 | GPIO36 / J1-24 | RX external clock |
| D0 | GPIO20 / J1-13 | GPIO46 / J1-36 | LA0 |
| D1 | GPIO21 / J1-11 | GPIO47 / J1-37 | LA1 |
| D2 | GPIO22 / J1-12 | GPIO53 / J1-35 | LA2 |
| D3 | GPIO2 / J1-21 | GPIO54 / J1-32 | LA3 |
| D4 | GPIO3 / J1-19 | GPIO37 / J1-8 | LA4 |
| D5 | GPIO4 / J1-18 | GPIO24 / J1-27 | LA5 |
| D6 | GPIO5 / J1-16 | GPIO25 / J1-28 | LA6 |
| D7 | GPIO6 / J1-15 | GPIO7 / J1-3 | LA7 |

Markers:

- CH0 marker: GPIO26 / J1-31
- CH1 marker: GPIO27 / J1-38
- CH2 marker: GPIO32 / J1-26
- CH3 marker: GPIO33 / J1-29
- trigger/window: GPIO48 / J1-33

Spare in this profile:

- GPIO8 / J1-5

## Optional: 9 Data + 4 Markers

If the GPIO48 trigger/window marker is not needed, use GPIO48 as the ninth RX data pin.

Add:

| Signal | TX GPIO / J1 pin | RX GPIO / J1 pin | Notes |
| --- | --- | --- | --- |
| D8 | GPIO8 / J1-5 | GPIO48 / J1-33 | LA8, trigger marker disabled |

Markers kept:

- GPIO26 / J1-31
- GPIO27 / J1-38
- GPIO32 / J1-26
- GPIO33 / J1-29

## Optional: 11 Data, No Markers

This is the maximum as-is J1 loopback width after excluding GPIO38 and reserving two clock pins.

| Signal | TX GPIO / J1 pin | RX GPIO / J1 pin | Notes |
| --- | --- | --- | --- |
| CLK | GPIO23 / J1-7 | GPIO36 / J1-24 | RX external clock |
| D0 | GPIO20 / J1-13 | GPIO46 / J1-36 | LA0 |
| D1 | GPIO21 / J1-11 | GPIO47 / J1-37 | LA1 |
| D2 | GPIO22 / J1-12 | GPIO53 / J1-35 | LA2 |
| D3 | GPIO2 / J1-21 | GPIO54 / J1-32 | LA3 |
| D4 | GPIO3 / J1-19 | GPIO26 / J1-31 | LA4 |
| D5 | GPIO4 / J1-18 | GPIO27 / J1-38 | LA5 |
| D6 | GPIO5 / J1-16 | GPIO32 / J1-26 | LA6 |
| D7 | GPIO6 / J1-15 | GPIO33 / J1-29 | LA7 |
| D8 | GPIO7 / J1-3 | GPIO37 / J1-8 | LA8 |
| D9 | GPIO8 / J1-5 | GPIO48 / J1-33 | LA9 |
| D10 | GPIO24 / J1-27 | GPIO25 / J1-28 | LA10 |

## Rework Case

If GPIO0/GPIO1 are enabled by moving `R61/R59` to `R199/R197`, and GPIO45 is enabled by moving `R231` to `R100`, then three more J1 GPIOs are available.

After still excluding GPIO38:

| Profile | Markers kept | Data pairs |
| --- | ---: | ---: |
| full markers | 5 | 10 |
| no trigger marker | 4 | 10 with one spare |
| no markers | 0 | 12 with one spare |

## Firmware Notes

- Keep the product/formal LA pin profile unchanged in source.
- Add bench-only compile-time profiles:
  - `HBPROBE_LA_PIN_PROFILE_PRODUCT_16CH`
  - `HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_8CH_DEBUG`
  - `HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_9CH_DEBUG_NO_TRIGGER`
  - `HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_11CH_MAX`
- The J1 loopback profiles consume pins currently used for DAPLink signals and/or markers; they are not product pinouts.
- For immediate backend testing, start with `8CH_DEBUG` because it maps to existing firmware format support and keeps marker timing visibility.
