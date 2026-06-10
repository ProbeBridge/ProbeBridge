# HB Probe P4 Basic Protocol Support Matrix

Date: 2026-06-09

This matrix is based on HBView/DSView decoder directories under `code/HBView/libsigrokdecode4DSL/decoders` and the current HB Probe P4 basic capture assumptions:

```text
Baseline: 16ch @ 40MHz via PARLIO + RLE
Experimental: 8ch @ 80MHz via GP-SPI octal RX + RLE
USB budget: 36 MB/s steady, 40 MB/s limit
Policy: lossless-or-fail
```

`Tested` means a scenario generator exists in `code/la_compress_alg/test_vectors.py` and the compressed data was decompressed and compared bit-exact against the original bitplanes.

## P4 Basic Can Sample

| Decoder/protocol | Support | Tested scenario | Notes |
| --- | --- | --- | --- |
| `0-i2c`, `1-i2c`, `i2cdemux`, `i2cfilter`, `edid`, `eeprom24xx`, `ds1307`, `rtc8564`, `lm75`, `mlx90614`, `tca6408a`, `pca9571`, `ltc26x7` | Yes | `i2c_400k_sensor_poll`, `uart_i2c_mix` | I2C and I2C-derived device decoders are strongly covered. |
| `0-spi`, `1-spi`, `spiflash`, `spi_tpm`, `microwire`, `eeprom93xx`, `ad5626`, `ad79x0`, `ade77xx`, `adf435x`, `adns5020`, `adxl345`, `atsha204a`, `enc28j60`, `max7219`, `mrf24j40`, `nrf24l01`, `nrf905`, `pan1321`, `rgb_led_spi`, `st25r39xx_spi`, `st7735`, `st7789`, `tlc5620`, `x2444m`, `cc1101`, `a7105`, `rfm12` | Yes | `spi_flash_read_10m`, `spi_display_20m_dense`, `spi_bursty` | SPI is supported. Dense display/flash bursts are the main compression stress. |
| `qspi`, `smart qspi` | Conditional | `qspi_flash_read_20m` | 16ch@40 works in current test; 8ch@80 overflows in dense QSPI test. Do not guarantee continuous high-entropy QSPI stream. |
| `0-uart`, `1-uart`, `amulet_ascii`, `midi`, `dmx512`, `lin`, `modbus`, `sbus_futaba`, `swim`, `avr_pdi`, `avr_isp`, `mcs48`, `c2` | Yes | `uart_115k_console`, `uart_1m_dense`, `lin_19k2_body_bus` | UART-family protocols compress very well. |
| `can`, `can-fd` | Yes with transceiver | `can_500k_automotive`, `can_fd_2m_bursty` | Requires CAN/CAN-FD physical transceiver. Digital RX output is easy to sample. |
| `onewire_link`, `onewire_network`, `ds2408`, `ds243x`, `ds28ea00` | Yes | `onewire_temp_sensor` | Requires pull-up/front-end protection. |
| `am230x` | Yes | `dht22_environment_sensor` | DHT/AM230x is low speed and highly compressible. |
| `ir_nec`, `ir_rc5`, `ir_rc6`, `ir_sirc`, `ir_irmp`, `ook`, `ook_oregon`, `ook_vis`, `morse`, `em4100`, `em4305`, `t55xx`, `rgb_led_ws281x` | Yes with receiver/front-end | `ir_nec_remote`, `ws2812_led_strip` | LA samples receiver digital output, not RF/IR analog carrier directly unless front-end demodulates. WS281x is direct digital capture. |
| `i2s`, `tdm_audio`, `ac97`, `spdif`, `aud` | Yes/conditional | `i2s_48k_stereo_audio`, `tdm_audio_8ch_48k` | Typical audio clocks are OK. High-rate multi-channel continuous random audio should be tested per product claim. |
| `swd`, `jtag`, `jtag_ejtag`, `jtag_stm32`, `cjtag`, `cjtag-oscan0`, `arm_itm`, `arm_tpiu` | Yes/conditional | `swd_4m_debug`, `jtag_boundary_scan` | SWD/JTAG debug rates are covered. High-speed trace needs channel/rate validation. |
| `pwm`, `counter`, `timing`, `jitter`, `graycode`, `quadrature_encoder` equivalent, `stepper_motor`, `seven_segment`, `numbers_and_state`, `signature`, `guess_bitrate`, `rc_encode` | Yes | `pwm_gpio_control`, `pwm_clock_mix`, `parallel_counter_8bit`, `quadrature_encoder` | Timing/state decoders are well suited to RLE. |
| `parallel`, `lpc`, `z80`, `maple_bus`, `nes_gamepad`, `nunchuk`, `wiegand`, `xy2-100`, `caliper`, `ssi32`, `sda2506`, `sle44xx`, `pjon`, `pjdl`, `pjon`, `cfp`, `pca9571` | Conditional | `parallel_async_bus_8bit`, `parallel_counter_8bit` | Supported if channel count and signal rate fit 16ch@40 or 8ch@80. High-entropy data phases are the risk. |
| `sdcard_spi` | Yes | `spi_flash_read_10m` | SPI mode SD is similar to SPI flash. |
| `sdcard_sd` | Conditional | `sdio_4bit_bursty` | 4-bit SDIO burst is supported at moderate activity; 8ch@80 is borderline in stress test. |
| `usb_power_delivery`, `ufcs`, `sdq` | Yes with front-end | `usb_pd_bmc_messages` | Low-speed BMC/SDQ style links are highly compressible. |
| DP AUX 1Mbps Manchester | Yes with AUX front-end | `dp_aux_1m_manchester` | AUX low-speed sideband capture is supported after differential/electrical front-end digitalizes the signal. |
| MIPI D-PHY LP/escape states | Conditional with D-PHY LP front-end | `mipi_dsi_lp_escape` | LP-11/LP-01/LP-00 and escape-mode low-speed activity are capturable. This does not imply DSI HS lane capture. |
| `usb_packet`, `usb_request`, `usb_signalling` | Conditional | `usb_fs_control_transfer` | USB FS is possible with proper front-end and decoding margin. USB HS is not covered. |
| `mdio` | Yes | `mdio_2m5_phy_access` | Low-speed management bus, strongly covered. |
| `cec`, `dali`, `dcf77`, `iec`, `miller`, `wiegand`, `ook`, `qi`, `pxx1`, `lfast` low-speed modes | Conditional | Low-speed representative IR/OOK/PWM patterns | Need protocol-specific timing vector before final claim; basic capture should work if digitalized and within rate. |
| `common`, `example` | N/A | N/A | Library/example directories, not capture protocols. |

## P4 Basic Should Not Promise

| Decoder/protocol | Reason | Possible alternative |
| --- | --- | --- |
| `mipi_dsi`, `dsi` HS lane traffic | High-speed differential/lane protocol; P4 GPIO/PARLIO is not suitable. LP/escape is separately supported as conditional low-speed capture. | Dedicated D-PHY analyzer/front-end for HS. |
| `mipi_rffe` | Electrical/timing margins and bidirectional bus constraints need a proper RF front-end; not a generic LA promise. | Treat as external-front-end conditional only after validation. |
| `flexray` | 10 Mbps differential automotive bus with strict physical layer; 40MHz gives limited margin and requires transceiver. | Conditional only with transceiver and measured decoder margin. |
| `eth_an` | Ethernet/RMII/MII/RGMII traffic can exceed channel/rate limits; 100M/RGMII is out of scope. | Dedicated Ethernet analyzer or PHY-side management only. |
| `hdcp` | HDMI/TMDS high-speed data is out of P4 basic scope. EDID/DDC I2C remains supported. | DDC only via I2C; no TMDS capture. |
| `arm_etmv3` high-speed trace | Parallel trace can need many channels and high clocks beyond 16ch@40/8ch@80. | Conditional only for low-speed/narrow trace. |
| `fsi`, `lfast` high-speed modes, `sipi` | High-speed serial/automotive links need protocol-specific PHY and validation. | External front-end or higher-end FPGA capture path. |
| Continuous high-entropy `qspi`, `sdcard_sd`, parallel memory/display bus | Compression can fall below USB budget even though sampling may work. | Buffer mode, lower rate, fewer channels, or high-end FPGA/USB FIFO design. |
| USB HS, MIPI CSI/DSI, DDR, LVDS/SerDes | Exceeds P4 basic electrical and timing model. | Not a basic-version feature. |

## Tested Compression Summary

Baseline `16ch @ 40MHz PARLIO + RLE`:

| Scenario | Result |
| --- | --- |
| Common UART/I2C/CAN/LIN/1-Wire/DHT/IR/PWM/SWD/MDIO | Stable; compressed stream usually below `1 MB/s` to a few MB/s. |
| SPI flash/display/JTAG/I2S/TDM/mixed MCU | Stable; about `3.8~11 MB/s` for many cases. |
| SDIO 4-bit burst | Stable; `4.33x`, about `18.5 MB/s`. |
| Dense QSPI flash read | Stable in 16ch@40 test; `3.20x`, about `25.0 MB/s`. |
| DP AUX 1Mbps Manchester | Stable; `26.84x`, about `3.0 MB/s`. |
| MIPI D-PHY LP/escape | Stable; `52.23x`, about `1.5 MB/s`. |
| High-entropy random bus | Not supported for stream; `1.00x`, about `80 MB/s`, must fail/overflow. |

Experimental `8ch @ 80MHz GP-SPI octal RX + RLE`:

| Scenario | Result |
| --- | --- |
| UART/I2C/CAN/LIN/1-Wire/DHT/IR/PWM/SWD/MDIO | Stable. |
| SPI flash/display/JTAG/I2S/TDM/mixed MCU | Stable. |
| SDIO 4-bit burst | Borderline; `2.17x`, about `36.9 MB/s`. |
| Dense QSPI flash read | Overflow; `1.60x`, about `50.0 MB/s`. |
| DP AUX 1Mbps Manchester | Stable; `50.01x`, about `1.6 MB/s`. |
| MIPI D-PHY LP/escape | Stable; `23.01x`, about `3.5 MB/s`. |
| High-entropy random bus | Overflow; about `80 MB/s`. |

## Product Wording

Recommended:

```text
HB Probe P4 basic supports common low/medium-speed logic analyzer protocol captures through 16ch@40MHz PARLIO + RLE.
8ch@80MHz GP-SPI octal RX is an experimental high-resolution mode pending no-gap RX validation.
High-density multi-bit random data buses are lossless-or-fail and are not guaranteed for continuous stream.
```

## Appendix: Decoder Directory Classification

These are the HBView decoder directory names found locally and their P4 basic capture classification.

### Supported Or Conditionally Supported

```text
0-i2c, 1-i2c, i2cdemux, i2cfilter, edid, eeprom24xx, ds1307, rtc8564,
lm75, mlx90614, tca6408a, pca9571, ltc26x7,

0-spi, 1-spi, spiflash, spi_tpm, sdcard_spi, microwire, eeprom93xx,
ad5626, ad79x0, ade77xx, adf435x, adns5020, adxl345, atsha204a,
enc28j60, max7219, mrf24j40, nrf24l01, nrf905, pan1321, rgb_led_spi,
st25r39xx_spi, st7735, st7789, tlc5620, x2444m, cc1101, a7105, rfm12,
ltc242x, mxc6225xu,

qspi, smart qspi, sdcard_sd,

0-uart, 1-uart, amulet_ascii, midi, dmx512, lin, modbus, sbus_futaba,
swim, avr_pdi, avr_isp, mcs48, c2, maple_bus, nes_gamepad, nunchuk,
wiegand, xy2-100, caliper, ssi32, sda2506, sle44xx,

can, can-fd, sae_j1850_vpw,

onewire_link, onewire_network, ds2408, ds243x, ds28ea00, am230x,

ir_irmp, ir_nec, ir_rc5, ir_rc6, ir_sirc, ook, ook_oregon, ook_vis,
morse, em4100, em4305, t55xx, pxx1, qi, rgb_led_ws281x,

i2s, tdm_audio, ac97, spdif, aud,

swd, jtag, jtag_ejtag, jtag_stm32, cjtag, cjtag-oscan0, arm_itm,
arm_tpiu,

pwm, counter, timing, jitter, graycode, stepper_motor, seven_segment,
numbers_and_state, signature, guess_bitrate, rc_encode,

parallel, lpc, z80, gpib, ieee488, iec, cec, dali, dcf77, miller,
pjon, pjdl, cfp, xfp, mrf24j40, pca9571, pjon,

usb_power_delivery, ufcs, sdq, usb_packet, usb_request, usb_signalling,
DP AUX low-speed sideband, MIPI D-PHY LP/escape, mdio, ps2
```

### Not Promised For P4 Basic

```text
dsi HS lane traffic, mipi_dsi HS lane traffic, mipi_rffe, flexray, eth_an, hdcp, fsi, lfast, sipi,
arm_etmv3 high-speed trace modes
```

### Decoder/Library/Example Or Requires Case-Specific Review

```text
common, example, a protocol-specific sensor decoder not listed above should be
mapped to its physical bus first: I2C/SPI/UART/1-Wire/IR/OOK/parallel/etc.
If the physical bus is within 16ch@40MHz or 8ch@80MHz and the front-end produces
digital levels, the capture side is normally supported.
```
