#include "hbprobe_dap.h"

#include <string.h>

#include "DAP_config.h"
#include "DAP.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_rom_sys.h"

static const char *s_unique_id = "0001A0000000";
static const char *s_version = "0.2.0";

const char *info_get_unique_id(void)
{
    return s_unique_id;
}

const char *info_get_version(void)
{
    return s_version;
}

void hbprobe_dap_port_setup(void)
{
    gpio_reset_pin(PIN_SWCLK_GPIO);
    gpio_reset_pin(PIN_SWDIO_GPIO);
    gpio_reset_pin(PIN_nRESET_GPIO);

    const gpio_config_t swclk_config = {
        .pin_bit_mask = BIT64(PIN_SWCLK_GPIO),
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&swclk_config);
    gpio_set_drive_capability(PIN_SWCLK_GPIO, GPIO_DRIVE_CAP_3);

    const gpio_config_t swdio_config = {
        .pin_bit_mask = BIT64(PIN_SWDIO_GPIO),
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&swdio_config);
    gpio_set_drive_capability(PIN_SWDIO_GPIO, GPIO_DRIVE_CAP_3);

    gpio_set_level(PIN_nRESET_GPIO, 1);
    const gpio_config_t nreset_config = {
        .pin_bit_mask = BIT64(PIN_nRESET_GPIO),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&nreset_config);
    gpio_set_drive_capability(PIN_nRESET_GPIO, GPIO_DRIVE_CAP_1);

    gpio_set_level(PIN_SWCLK_GPIO, 1);
    gpio_set_level(PIN_SWDIO_GPIO, 1);
    gpio_set_level(PIN_nRESET_GPIO, 1);
}

uint8_t hbprobe_dap_reset_target(void)
{
    gpio_set_level(PIN_nRESET_GPIO, 0);
    esp_rom_delay_us(10000);
    gpio_set_level(PIN_nRESET_GPIO, 1);
    esp_rom_delay_us(50000);
    return 1;
}

void hbprobe_dap_init(void)
{
    hbprobe_dap_port_setup();
    DAP_Setup();
}

size_t hbprobe_dap_process_packet(const uint8_t *request, size_t request_len,
                                  uint8_t *response, size_t response_capacity)
{
    if (request_len == 0 || response_capacity == 0) {
        return 0;
    }

    uint32_t counts = DAP_ProcessCommand(request, response);
    size_t response_len = counts & 0xFFFFU;
    if (response_len > response_capacity) {
        response[0] = 0xFFU;
        return 1;
    }
    return response_len;
}
