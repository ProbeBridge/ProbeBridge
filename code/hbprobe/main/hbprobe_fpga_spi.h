#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "esp_err.h"
#include "hbprobe_usb.h"
#include "tusb.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t hbprobe_fpga_spi_config(uint32_t clock_hz, uint32_t mode);
esp_err_t hbprobe_fpga_spi_gpio_test(uint32_t cycles, uint32_t delay_us);
esp_err_t hbprobe_fpga_spi_gpio_set(uint32_t levels);
esp_err_t hbprobe_fpga_spi_transfer(const uint8_t *tx, size_t tx_len,
                                    uint8_t *rx, size_t rx_len);
void hbprobe_fpga_spi_get_status(hbprobe_fpga_spi_status_t *status);
bool hbprobe_fpga_spi_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                      tusb_control_request_t const *request);

#ifdef __cplusplus
}
#endif
