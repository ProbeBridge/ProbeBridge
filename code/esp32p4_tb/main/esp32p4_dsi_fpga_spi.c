/*
 * SPDX-License-Identifier: CC0-1.0
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_rom_sys.h"

#include "esp32p4_dsi_fpga_spi.h"

#define DSI_FPGA_SPI_HOST      SPI3_HOST
#define DSI_FPGA_SPI_CS_GPIO   GPIO_NUM_48
#define DSI_FPGA_SPI_SCK_GPIO  GPIO_NUM_47
#define DSI_FPGA_SPI_MOSI_GPIO GPIO_NUM_46
#define DSI_FPGA_SPI_MISO_GPIO GPIO_NUM_36
#define DSI_FPGA_SPI_IRQ_GPIO  GPIO_NUM_33
#define DSI_FPGA_SPI_MAX_HZ    5000000U

static spi_device_handle_t s_spi;
static bool s_bus_initialized;
static uint32_t s_clock_hz = DSI_FPGA_SPI_DEFAULT_CLOCK_HZ;
static esp_err_t s_last_error;
static uint32_t s_transfer_count;

static void dsi_fpga_spi_deinit(void)
{
    if (s_spi != NULL) {
        (void)spi_bus_remove_device(s_spi);
        s_spi = NULL;
    }
    if (s_bus_initialized) {
        (void)spi_bus_free(DSI_FPGA_SPI_HOST);
        s_bus_initialized = false;
    }
}

esp_err_t esp32p4_dsi_fpga_spi_init(uint32_t clock_hz)
{
    if (clock_hz == 0U) {
        clock_hz = DSI_FPGA_SPI_DEFAULT_CLOCK_HZ;
    }
    if (clock_hz > DSI_FPGA_SPI_MAX_HZ) {
        s_last_error = ESP_ERR_INVALID_ARG;
        return s_last_error;
    }
    if (s_spi != NULL && s_clock_hz == clock_hz) {
        return ESP_OK;
    }

    dsi_fpga_spi_deinit();

    const gpio_config_t cs_config = {
        .pin_bit_mask = 1ULL << DSI_FPGA_SPI_CS_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&cs_config);
    if (ret != ESP_OK) {
        s_last_error = ret;
        return ret;
    }
    (void)gpio_set_level(DSI_FPGA_SPI_CS_GPIO, 1);

    const gpio_config_t irq_config = {
        .pin_bit_mask = 1ULL << DSI_FPGA_SPI_IRQ_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ret = gpio_config(&irq_config);
    if (ret != ESP_OK) {
        s_last_error = ret;
        return ret;
    }

    spi_bus_config_t bus_config;
    memset(&bus_config, 0, sizeof(bus_config));
    for (size_t i = 0;
         i < sizeof(bus_config.iocfg) / sizeof(bus_config.iocfg[0]); i++) {
        bus_config.iocfg[i] = GPIO_NUM_NC;
    }
    bus_config.data0_io_num = DSI_FPGA_SPI_MOSI_GPIO;
    bus_config.data1_io_num = DSI_FPGA_SPI_MISO_GPIO;
    bus_config.sclk_io_num = DSI_FPGA_SPI_SCK_GPIO;
    bus_config.max_transfer_sz = DSI_FPGA_SPI_MAX_RAW_BYTES;
    bus_config.flags = SPICOMMON_BUSFLAG_MASTER;

    ret = spi_bus_initialize(DSI_FPGA_SPI_HOST, &bus_config,
                             SPI_DMA_DISABLED);
    if (ret != ESP_OK) {
        s_last_error = ret;
        return ret;
    }
    s_bus_initialized = true;

    const spi_device_interface_config_t device_config = {
        .mode = 0,
        .clock_speed_hz = (int)clock_hz,
        .spics_io_num = GPIO_NUM_NC,
        .queue_size = 1,
        .flags = SPI_DEVICE_NO_DUMMY,
    };
    ret = spi_bus_add_device(DSI_FPGA_SPI_HOST, &device_config, &s_spi);
    if (ret != ESP_OK) {
        dsi_fpga_spi_deinit();
        s_last_error = ret;
        return ret;
    }

    s_clock_hz = clock_hz;
    s_last_error = ESP_OK;
    return ESP_OK;
}

void esp32p4_dsi_fpga_spi_print_status(void)
{
    printf("fpga_spi ready=%u host=SPI3 mode=0 clock_hz=%" PRIu32
           " max_hz=%u dma=off"
           " cs=%d sck=%d mosi=%d miso=%d irq=%d irq_level=%d"
           " transfers=%" PRIu32 " last_error=0x%08" PRIx32 "\n",
           s_spi != NULL, s_clock_hz, (unsigned)DSI_FPGA_SPI_MAX_HZ,
           DSI_FPGA_SPI_CS_GPIO,
           DSI_FPGA_SPI_SCK_GPIO, DSI_FPGA_SPI_MOSI_GPIO,
           DSI_FPGA_SPI_MISO_GPIO, DSI_FPGA_SPI_IRQ_GPIO,
           gpio_get_level(DSI_FPGA_SPI_IRQ_GPIO), s_transfer_count,
           (uint32_t)s_last_error);
}

esp_err_t esp32p4_dsi_fpga_spi_raw(const uint8_t *tx, uint8_t *rx,
                                   size_t length)
{
    if (tx == NULL || rx == NULL || length == 0U ||
        length > DSI_FPGA_SPI_MAX_RAW_BYTES) {
        s_last_error = ESP_ERR_INVALID_ARG;
        return s_last_error;
    }

    esp_err_t ret = esp32p4_dsi_fpga_spi_init(s_clock_hz);
    if (ret != ESP_OK) {
        return ret;
    }

    spi_transaction_t transaction = {
        .length = length * 8U,
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    (void)gpio_set_level(DSI_FPGA_SPI_CS_GPIO, 0);
    esp_rom_delay_us(1);
    ret = spi_device_polling_transmit(s_spi, &transaction);
    esp_rom_delay_us(1);
    (void)gpio_set_level(DSI_FPGA_SPI_CS_GPIO, 1);

    s_last_error = ret;
    if (ret == ESP_OK) {
        s_transfer_count++;
    }
    return ret;
}

esp_err_t esp32p4_dsi_fpga_spi_read8(uint8_t address, uint8_t *value)
{
    if (value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t tx[6] = {0x03, 0x00, 0x00, 0x00, address, 0x00};
    uint8_t rx[sizeof(tx)] = {0};
    esp_err_t ret = esp32p4_dsi_fpga_spi_raw(tx, rx, sizeof(tx));
    if (ret == ESP_OK) {
        *value = rx[5];
    }
    return ret;
}

esp_err_t esp32p4_dsi_fpga_spi_write8(uint8_t address, uint8_t value)
{
    uint8_t tx[6] = {0x02, 0x00, 0x00, 0x00, address, value};
    uint8_t rx[sizeof(tx)] = {0};
    return esp32p4_dsi_fpga_spi_raw(tx, rx, sizeof(tx));
}

esp_err_t esp32p4_dsi_fpga_spi_burst_read(uint8_t length, uint8_t *data)
{
    if (data == NULL || length == 0U ||
        length > DSI_FPGA_SPI_MAX_RAW_BYTES - 5U) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t tx[DSI_FPGA_SPI_MAX_RAW_BYTES] = {0};
    uint8_t rx[DSI_FPGA_SPI_MAX_RAW_BYTES] = {0};
    tx[0] = 0x0B;
    tx[4] = length;
    esp_err_t ret = esp32p4_dsi_fpga_spi_raw(tx, rx, (size_t)length + 5U);
    if (ret == ESP_OK) {
        memcpy(data, rx + 5, length);
    }
    return ret;
}
