/*
 * SPDX-License-Identifier: CC0-1.0
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DSI_FPGA_SPI_DEFAULT_CLOCK_HZ 5000000U
#define DSI_FPGA_SPI_MAX_RAW_BYTES    64U

esp_err_t esp32p4_dsi_fpga_spi_init(uint32_t clock_hz);
void esp32p4_dsi_fpga_spi_print_status(void);
esp_err_t esp32p4_dsi_fpga_spi_raw(const uint8_t *tx, uint8_t *rx,
                                   size_t length);
esp_err_t esp32p4_dsi_fpga_spi_read8(uint8_t address, uint8_t *value);
esp_err_t esp32p4_dsi_fpga_spi_write8(uint8_t address, uint8_t value);
esp_err_t esp32p4_dsi_fpga_spi_burst_read(uint8_t length, uint8_t *data);

#ifdef __cplusplus
}
#endif
