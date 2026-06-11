#include "hbprobe_dap.h"

#include <inttypes.h>
#include <string.h>

#include "DAP_config.h"
#include "DAP.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_private/gpio.h"
#include "esp_rom_sys.h"
#include "soc/gpio_sig_map.h"
#include "soc/spi_periph.h"

static const char *TAG = "hbprobe_dap";
static const char *s_unique_id = "0001A0000000";
static const char *s_version = "0.2.0";
static spi_device_handle_t s_swd_spi;
static bool s_swd_spi_enabled;
static uint32_t s_swd_spi_clock_hz;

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

static inline void IRAM_ATTR hbprobe_dap_output_signal(gpio_num_t gpio, uint32_t signal_idx)
{
    GPIO.func_out_sel_cfg[gpio].out_sel = signal_idx;
    GPIO.func_out_sel_cfg[gpio].out_inv_sel = 0;
    GPIO.func_out_sel_cfg[gpio].oen_sel = 1;
    GPIO.func_out_sel_cfg[gpio].oen_inv_sel = 0;
}

static void IRAM_ATTR hbprobe_dap_restore_swd_gpio(uint32_t swdio_level)
{
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
    hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SIG_GPIO_OUT_IDX);
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
    if (swdio_level) {
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else {
        GPIO.out_w1tc.val = PIN_SWDIO_MASK;
    }
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;
}

static void IRAM_ATTR hbprobe_dap_connect_swd_spi(void)
{
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, spi_periph_signal[SPI3_HOST].spiclk_out);
    hbprobe_dap_output_signal(PIN_SWDIO_GPIO, spi_periph_signal[SPI3_HOST].spid_out);
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
}

static esp_err_t hbprobe_swd_spi_init(uint32_t clock_hz)
{
    if (s_swd_spi != NULL && s_swd_spi_clock_hz == clock_hz) {
        return ESP_OK;
    }
    if (s_swd_spi != NULL) {
        ESP_RETURN_ON_ERROR(spi_bus_remove_device(s_swd_spi), TAG, "SPI3 device remove failed");
        s_swd_spi = NULL;
    }

    const spi_bus_config_t bus_cfg = {
        .mosi_io_num = PIN_SWDIO_GPIO,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SWCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = 64,
        .flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_SCLK | SPICOMMON_BUSFLAG_MOSI,
    };
    esp_err_t err = spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_DISABLED);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "SPI3 bus init failed: %s", esp_err_to_name(err));
        hbprobe_dap_restore_swd_gpio(1);
        return err;
    }

    const spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = (int)clock_hz,
        .mode = 3,
        .spics_io_num = -1,
        .queue_size = 1,
        .flags = SPI_DEVICE_TXBIT_LSBFIRST,
    };
    err = spi_bus_add_device(SPI3_HOST, &dev_cfg, &s_swd_spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI3 SWD device add failed: %s", esp_err_to_name(err));
        hbprobe_dap_restore_swd_gpio(1);
        return err;
    }
    s_swd_spi_clock_hz = clock_hz;
    hbprobe_dap_restore_swd_gpio(1);
    ESP_LOGI(TAG, "SWD SPI3 sequence accelerator ready at %" PRIu32 " Hz", clock_hz);
    return ESP_OK;
}

void hbprobe_swd_spi_accel_set(bool enabled, uint32_t clock_khz)
{
    if (enabled) {
        if (clock_khz == 0) {
            clock_khz = 1000;
        }
        if (clock_khz > 80000) {
            clock_khz = 80000;
        }
        if (clock_khz < 100) {
            clock_khz = 100;
        }
        if (hbprobe_swd_spi_init(clock_khz * 1000U) == ESP_OK) {
            s_swd_spi_enabled = true;
        }
    } else {
        s_swd_spi_enabled = false;
        hbprobe_dap_restore_swd_gpio(1);
    }
    ESP_LOGI(TAG, "SWD SPI3 sequence accelerator %s at %" PRIu32 " Hz",
             s_swd_spi_enabled ? "enabled" : "disabled", s_swd_spi_clock_hz);
}

bool hbprobe_swd_spi_sequence_out(uint32_t count, const uint8_t *data)
{
    if (!s_swd_spi_enabled || s_swd_spi == NULL || data == NULL || count == 0) {
        return false;
    }

    const uint32_t bytes = (count + 7U) / 8U;
    if (bytes > 64U) {
        return false;
    }

    const uint32_t last_bit_index = count - 1U;
    const uint32_t last_level = (data[last_bit_index / 8U] >> (last_bit_index & 7U)) & 1U;
    spi_transaction_t trans = {
        .length = count,
        .tx_buffer = data,
    };
    hbprobe_dap_connect_swd_spi();
    esp_err_t err = spi_device_polling_transmit(s_swd_spi, &trans);
    hbprobe_dap_restore_swd_gpio(last_level);
    return err == ESP_OK;
}

bool hbprobe_swd_spi_request_out(uint32_t request)
{
    uint8_t parity = (uint8_t)((request ^ (request >> 1) ^ (request >> 2) ^ (request >> 3)) & 1U);
    uint8_t packet = (uint8_t)(0x81U | ((request & 0x0FU) << 1) | ((uint32_t)parity << 5));
    return hbprobe_swd_spi_sequence_out(8, &packet);
}

bool hbprobe_swd_spi_write_data_out(uint32_t data)
{
    uint8_t packet[5] = {
        (uint8_t)data,
        (uint8_t)(data >> 8),
        (uint8_t)(data >> 16),
        (uint8_t)(data >> 24),
        (uint8_t)(__builtin_parity(data) & 1U),
    };
    return hbprobe_swd_spi_sequence_out(33, packet);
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
