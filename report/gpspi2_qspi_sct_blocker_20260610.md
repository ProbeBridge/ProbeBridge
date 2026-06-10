# GP-SPI2 QSPI 80MHz 2-Segment SCT Blocker

Date: 2026-06-10

## Scope

Attempted the requested minimal `GP-SPI2` `80MHz` segmented boundary test on the existing ESP32-P4 ESP-IDF project, while keeping the current single-transaction QSPI RX test intact.

## Current verified baseline

- `SPI2_HOST`
- QSPI RX single transaction
- `80MHz`
- `32764 bytes`
- `spi_device_polling_transmit() == ESP_OK`
- `actual_clock_khz == 80000`
- User already verified externally that single-transaction `SCLK` is continuous

## What was checked

1. IDF private master SCT API:
   - `esp_private/spi_master_internal.h`
   - `spi_bus_multi_trans_mode_enable()`
   - `spi_device_queue_multi_trans()`
   - `spi_device_get_multi_trans_result()`
2. Driver implementation:
   - `components/esp_driver_spi/src/gpspi/spi_master.c`
3. HAL / LL support:
   - `components/esp_hal_gpspi/include/hal/spi_hal.h`
   - `components/esp_hal_gpspi/esp32p4/include/hal/spi_ll.h`
4. P4 register definitions:
   - `components/soc/esp32p4/register/hw_ver1/soc/spi_struct.h`

## Finding

ESP32-P4 register definitions include segmented-transfer related fields, including:

- `usr_conf_nxt`
- `usr_conf`
- `dma_seg_magic_value`
- `dma_seg_trans_done_int`
- `seg_magic_err_int_raw`

However, the current ESP-IDF `esp32p4` target does **not** define:

- `SOC_SPI_SCT_SUPPORTED`
- `SOC_SPI_SCT_SUPPORTED_PERIPH(...)`

in `components/soc/esp32p4/include/soc/soc_caps.h`.

Because of that:

- `spi_multi_transaction_t` is not exposed from `esp_private/spi_master_internal.h`
- `spi_bus_multi_trans_mode_enable()` is not declared for `esp32p4`
- `spi_device_queue_multi_trans()` is not declared for `esp32p4`
- the master SCT code path in `spi_master.c` is compiled out for this target

## Practical consequence

There is no clean helper-based path in the current local IDF to run the requested `2-segment` master SCT test on `ESP32-P4`.

The remaining path is direct register-level implementation. To do that safely, the missing pieces still need to be pinned down from TRM / LL details:

1. Master RX BM descriptor format for P4 segmented transfer
2. CONF buffer chain layout actually expected by GPSPI2 on P4
3. Required raw register sequence to:
   - clear RX EOF behavior as required for seg mode
   - enable `SPI_USR_CONF`
   - program CONF buffer + RX DMA chain
   - start exactly one `SPI_USR`
   - wait on `SPI_DMA_SEG_TRANS_DONE_INT`
4. Correct clear/status field mapping for `SEG_MAGIC_ERR`

## Outcome

- No code change was kept for segmented transfer.
- `main.c` was restored to the working single-transaction `80MHz` test.
- Project rebuild succeeded after restore.

## Recommendation

Next step should be a separate register-level implementation pass, based directly on TRM 43.5.9.5 plus P4 LL/register validation. The current IDF driver layer is not sufficient for this test on `esp32p4`.
