#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "hbprobe_usb.h"
#include "tusb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HBPROBE_FPGA_SPI_CS_GPIO GPIO_NUM_48
#define HBPROBE_FPGA_SPI_SCK_GPIO GPIO_NUM_47
#define HBPROBE_FPGA_SPI_DQ0_GPIO GPIO_NUM_46
#define HBPROBE_FPGA_SPI_DQ1_GPIO GPIO_NUM_36
#define HBPROBE_FPGA_SPI_DQ2_GPIO GPIO_NUM_49
#define HBPROBE_FPGA_SPI_DQ3_GPIO GPIO_NUM_50
#define HBPROBE_FPGA_SPI_MOSI_GPIO HBPROBE_FPGA_SPI_DQ0_GPIO
#define HBPROBE_FPGA_SPI_MISO_GPIO HBPROBE_FPGA_SPI_DQ1_GPIO
#define HBPROBE_FPGA_SPI_IRQ_GPIO GPIO_NUM_33

esp_err_t hbprobe_fpga_spi_config(uint32_t clock_hz, uint32_t mode);
esp_err_t hbprobe_fpga_spi_release(void);
esp_err_t hbprobe_fpga_spi_gpio_test(uint32_t cycles, uint32_t delay_us);
esp_err_t hbprobe_fpga_spi_gpio_set(uint32_t levels);
esp_err_t hbprobe_fpga_spi_transfer(const uint8_t *tx, size_t tx_len,
                                    uint8_t *rx, size_t rx_len);
esp_err_t hbprobe_fpga_spi_transfer_flags(const uint8_t *tx, size_t tx_len,
                                          uint8_t *rx, size_t rx_len,
                                          uint32_t flags);
esp_err_t hbprobe_fpga_spi_reg_read8(uint8_t addr, uint8_t *value);
esp_err_t hbprobe_fpga_spi_reg_write8(uint8_t addr, uint8_t value);
void hbprobe_fpga_spi_get_status(hbprobe_fpga_spi_status_t *status);
bool hbprobe_fpga_spi_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                      tusb_control_request_t const *request);

#ifdef __cplusplus
}
#endif
