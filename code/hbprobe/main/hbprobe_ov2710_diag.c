#include "hbprobe_ov2710_diag.h"

#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define HBPROBE_OV2710_RESET_GPIO GPIO_NUM_0
#define HBPROBE_OV2710_SDA_GPIO GPIO_NUM_7
#define HBPROBE_OV2710_SCL_GPIO GPIO_NUM_8
#define HBPROBE_OV2710_I2C_PORT I2C_NUM_0
#define HBPROBE_OV2710_I2C_ADDRESS 0x36
#define HBPROBE_OV2710_I2C_HZ 100000

static const char *TAG = "hbprobe_ov2710";

static esp_err_t hbprobe_ov2710_read_reg(i2c_master_dev_handle_t dev,
                                         uint16_t reg, uint8_t *value)
{
    const uint8_t address[2] = {
        (uint8_t)(reg >> 8),
        (uint8_t)reg,
    };
    return i2c_master_transmit_receive(dev, address, sizeof(address), value, 1, 100);
}

esp_err_t hbprobe_ov2710_probe_startup(void)
{
    // RESETB may be in a lower-voltage sensor domain. Drive only low and use
    // the module's pull-up when releasing reset.
    ESP_RETURN_ON_ERROR(gpio_set_level(HBPROBE_OV2710_RESET_GPIO, 0), TAG,
                        "preset RESETB low failed");
    const gpio_config_t reset_config = {
        .pin_bit_mask = BIT64(HBPROBE_OV2710_RESET_GPIO),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&reset_config), TAG, "configure RESETB failed");

    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(gpio_set_level(HBPROBE_OV2710_RESET_GPIO, 1), TAG,
                        "release RESETB failed");
    vTaskDelay(pdMS_TO_TICKS(25));

    ESP_LOGI(TAG, "RESETB released: io0=%d scl8=%d sda7=%d",
             gpio_get_level(HBPROBE_OV2710_RESET_GPIO),
             gpio_get_level(HBPROBE_OV2710_SCL_GPIO),
             gpio_get_level(HBPROBE_OV2710_SDA_GPIO));

    const i2c_master_bus_config_t bus_config = {
        .i2c_port = HBPROBE_OV2710_I2C_PORT,
        .sda_io_num = HBPROBE_OV2710_SDA_GPIO,
        .scl_io_num = HBPROBE_OV2710_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,
    };
    i2c_master_bus_handle_t bus = NULL;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &bus), TAG,
                        "create SCCB bus failed");

    esp_err_t ret = i2c_master_probe(bus, HBPROBE_OV2710_I2C_ADDRESS, 100);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SCCB address 0x%02x did not ACK: %s",
                 HBPROBE_OV2710_I2C_ADDRESS, esp_err_to_name(ret));
        (void)i2c_del_master_bus(bus);
        return ret;
    }

    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = HBPROBE_OV2710_I2C_ADDRESS,
        .scl_speed_hz = HBPROBE_OV2710_I2C_HZ,
    };
    i2c_master_dev_handle_t dev = NULL;
    ret = i2c_master_bus_add_device(bus, &device_config, &dev);
    if (ret != ESP_OK) {
        (void)i2c_del_master_bus(bus);
        return ret;
    }

    uint8_t pid_h = 0;
    uint8_t pid_l = 0;
    uint8_t revision = 0;
    ret = hbprobe_ov2710_read_reg(dev, 0x300A, &pid_h);
    if (ret == ESP_OK) {
        ret = hbprobe_ov2710_read_reg(dev, 0x300B, &pid_l);
    }
    if (ret == ESP_OK) {
        ret = hbprobe_ov2710_read_reg(dev, 0x3025, &revision);
    }

    if (ret == ESP_OK) {
        const uint16_t product_id = ((uint16_t)pid_h << 8) | pid_l;
        ESP_LOGI(TAG, "SCCB ACK at 0x36: PID=0x%04x revision=0x%02x",
                 product_id, revision);
        if (product_id != 0x2710) {
            ESP_LOGE(TAG, "unexpected sensor PID 0x%04x", product_id);
            ret = ESP_ERR_NOT_FOUND;
        }
    } else {
        ESP_LOGE(TAG, "PID read failed: %s", esp_err_to_name(ret));
    }

    (void)i2c_master_bus_rm_device(dev);
    (void)i2c_del_master_bus(bus);
    return ret;
}
