# LA PARLIO Loopback J1 Max Pinout - 2026-06-18

Board: ESP32-P4-Function-EV-Board v1.4.

Goal: use the J1 header to connect the maximum practical PARLIO TX to PARLIO RX loopback wires for LA backend testing. Temporary use of the HBProbe SWD/CDC/SWO/T_NRST pins is allowed for this bench profile.

## J1 as-is maximum

The v1.4 J1 header exposes 25 usable GPIOs without resistor rework. With one TX clock output and one RX external clock input, the maximum complete loopback is 11 data channels:

- `TX_CLK GPIO23 J1-7 -> RX_CLK_IN GPIO36 J1-24`
- 11 data wires, `TXD0..TXD10 -> RX LA0..LA10`
- no dedicated marker/trigger GPIOs left in this max-data profile
- `GPIO25 J1-28` remains spare

| Signal | TX GPIO / J1 pin | RX GPIO / J1 pin | Notes |
| --- | --- | --- | --- |
| CLK | GPIO23 / J1-7 | GPIO36 / J1-24 | RX uses external clock mode |
| D0 | GPIO20 / J1-13 | GPIO46 / J1-36 | LA0 |
| D1 | GPIO21 / J1-11 | GPIO47 / J1-37 | LA1 |
| D2 | GPIO22 / J1-12 | GPIO53 / J1-35 | LA2 |
| D3 | GPIO2 / J1-21 | GPIO54 / J1-32 | LA3 |
| D4 | GPIO3 / J1-19 | GPIO26 / J1-31 | LA4, reuses marker CH0 pin |
| D5 | GPIO4 / J1-18 | GPIO27 / J1-38 | LA5, reuses marker CH1 pin |
| D6 | GPIO5 / J1-16 | GPIO32 / J1-26 | LA6, reuses SWO/marker CH2-era pin |
| D7 | GPIO6 / J1-15 | GPIO33 / J1-29 | LA7, reuses T_NRST/marker CH3-era pin |
| D8 | GPIO7 / J1-3 | GPIO37 / J1-8 | LA8, reuses SWCLK/U0TXD pin |
| D9 | GPIO8 / J1-5 | GPIO38 / J1-10 | LA9, reuses SWDIO/U0RXD pin |
| D10 | GPIO24 / J1-27 | GPIO48 / J1-33 | LA10, reuses previous trigger pin |

Ground: connect at least one J1 GND between the board and any external pattern/LA wiring reference. For short board-local Dupont loopback, the same board ground is already common, but an external LA still needs GND.

## Optional hardware-rework maximum

If the board is reworked per Espressif notes:

- GPIO0/GPIO1: enabled by moving `R61` and `R59` to `R199` and `R197`
- GPIO45: enabled by moving `R231` to `R100`

Then J1 has 28 usable GPIOs, so the theoretical external loopback maximum becomes 13 data channels plus one clock pair.

Add:

| Signal | TX GPIO / J1 pin | RX GPIO / J1 pin | Notes |
| --- | --- | --- | --- |
| D11 | GPIO25 / J1-28 | GPIO45 / J1-40 | Requires GPIO45 rework |
| D12 | GPIO1 / J1-22 | GPIO0 / J1-23 | Requires GPIO0/GPIO1 rework |

## Debug-friendly 8-channel profile

For the current firmware path, 8-bit raw-memory capture is the cleanest profile because the existing raw formats are `8x8` and `16x4`. This keeps marker pins free:

| Signal | TX GPIO / J1 pin | RX GPIO / J1 pin | Notes |
| --- | --- | --- | --- |
| CLK | GPIO23 / J1-7 | GPIO36 / J1-24 | RX external clock |
| D0 | GPIO20 / J1-13 | GPIO46 / J1-36 | LA0 |
| D1 | GPIO21 / J1-11 | GPIO47 / J1-37 | LA1 |
| D2 | GPIO22 / J1-12 | GPIO53 / J1-35 | LA2 |
| D3 | GPIO2 / J1-21 | GPIO54 / J1-32 | LA3 |
| D4 | GPIO3 / J1-19 | GPIO37 / J1-8 | LA4 |
| D5 | GPIO4 / J1-18 | GPIO38 / J1-10 | LA5 |
| D6 | GPIO5 / J1-16 | GPIO24 / J1-27 | LA6 |
| D7 | GPIO6 / J1-15 | GPIO25 / J1-28 | LA7 |

Markers remain available:

- CH0 marker: GPIO26 / J1-31
- CH1 marker: GPIO27 / J1-38
- CH2 marker: GPIO32 / J1-26
- CH3 marker: GPIO33 / J1-29
- trigger/window: GPIO48 / J1-33

## Firmware notes

- Keep the product/formal LA pin profile unchanged in source.
- Add bench-only compile-time profiles:
  - `HBPROBE_LA_PIN_PROFILE_PRODUCT_16CH`
  - `HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_8CH_DEBUG`
  - `HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_11CH_MAX`
  - optional `HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_13CH_REWORK`
- The `11CH_MAX` and `13CH_REWORK` profiles consume pins currently used for markers and DAPLink signals; they are not product profiles.
- For immediate backend testing, start with `8CH_DEBUG` because it maps to the existing `8x8` raw-memory layout and preserves marker timing visibility.
