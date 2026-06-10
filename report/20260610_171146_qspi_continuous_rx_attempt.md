# ESP32-P4 QSPI Continuous RX Attempt

Date: 2026-06-10

## Goal

Attempt GP-SPI2 QSPI continuous/infinite RX with SCK at 80 MHz and no gap.

Pins used by the test firmware:

- CS: GPIO28
- SCLK: GPIO32
- IO0: GPIO30
- IO1: GPIO31
- IO2: GPIO29
- IO3: GPIO33
- MARKER: GPIO48

GPIO48 power domain is configured to 3.3 V through ESP_LDO_VO4.

## Implemented Firmware

`code/hbprobe/main/main.c` is now a minimal QSPI RX test firmware:

- Initializes GP-SPI2 (`SPI2_HOST`) with ESP-IDF `spi_master` driver.
- Uses half-duplex QIO RX.
- Runs one verified baseline transaction:
  - mode: `single_80mhz`
  - requested clock: 80 MHz
  - RX bytes: 32764 bytes (`SPI_MS_DATA_BITLEN` hardware max rounded to 4 bytes)
  - MARKER GPIO48 is high only during the transaction.
- Attempts an SCT branch only if `SOC_SPI_SCT_SUPPORTED` is enabled by IDF.

## Build / Flash Result

Build: pass.

Flash to COM23: pass.

Serial boot/runtime confirmation:

```text
board power: ESP_LDO_VO4 configured to 3.3V for VDDPST_5/GPIO48 domain
boot ok
qspi summary: host=1 req_clock_hz=80000000 buffer_bytes=32764 segment_bytes=32764 sct_segments=128 total_sct_bytes=4193792 route=GPIO_matrix
mode=single_80mhz actual_clock_khz=80000 segment_bytes=32764 total_bytes=32764 start
mode=single_80mhz result=ESP_OK duration_us=939 bytes=32764 actual_clock_khz=80000
mode=sct128_80mhz result=ESP_ERR_NOT_SUPPORTED reason=SOC_SPI_SCT_SUPPORTED_is_0
```

## SCT Investigation

I tried to force-enable ESP-IDF's official GP-SPI master SCT path for ESP32-P4 with project-wide compile definitions:

- `SOC_SPI_SCT_SUPPORTED=1`
- `SOC_SPI_SCT_REG_NUM=14`
- `SOC_SPI_SCT_BUFFER_NUM_MAX=(1+SOC_SPI_SCT_REG_NUM)`
- `SOC_SPI_SCT_CONF_BITLEN_MAX=0x3FFFA`
- `SOC_SPI_SCT_SUPPORTED_PERIPH(PERIPH_NUM)=((PERIPH_NUM)==1)`

That failed during build in `esp_hal_gpspi` because ESP32-P4's `spi_ll.h` does not provide the LL helpers used by the generic SCT HAL:

- `spi_ll_conf_state_enable`
- `spi_ll_set_magic_number`
- `SPI_LL_SCT_MAGIC_NUMBER`
- `spi_ll_set_conf_phase_bits_len`
- `spi_ll_init_conf_buffer`
- `spi_ll_format_line_mode_conf_buff`
- `spi_ll_format_*_phase_conf_buffer`

Conclusion: the current ESP-IDF v6.0.1 tree does not merely hide an otherwise complete P4 SCT implementation behind a SOC cap. The P4 LL formatter/state-control layer is missing.

## Current Status

The board is flashed with the buildable QSPI 80 MHz single-transaction baseline. This gives a known-good SCK-continuity reference window, but it is not infinite continuous RX.

True no-gap infinite RX is not completed in this attempt because the official ESP-IDF SCT driver path is unavailable for ESP32-P4 and cannot be enabled safely by macros alone.

## Recommended Next Step

If QSPI must be used for LA capture, the next engineering step is a P4-specific low-level implementation:

1. Derive the missing SCT config-buffer format from TRM 43.5.9.5 and the P4 `spi_struct.h` register layout.
2. Configure GP-SPI2 registers directly for QIO RX.
3. Build TX DMA descriptors carrying CONF buffers and RX GDMA descriptors as a ring.
4. Start one `SPI_USR` operation and validate SCK/CS continuity at segment boundaries.

This is no longer a small driver-level test; it is a custom SPI/GDMA backend. PARLIO remains the cleaner path for sustained no-gap 16-bit LA sampling on ESP32-P4.
