#include "hbprobe_dedicated_io.h"

#include <inttypes.h>

#include "DAP_config.h"
#include "driver/dedic_gpio.h"
#include "esp_check.h"
#include "esp_cpu.h"
#include "esp_ipc.h"
#include "esp_log.h"

static const char *TAG = "hbprobe_dedic";

static dedic_gpio_bundle_handle_t s_dedicated_bundle;
static bool s_dedicated_ready;
static bool s_dedicated_enabled;
static bool s_dedicated_jtag;
static uint32_t s_dedicated_out_mask;
static uint32_t s_dedicated_in_mask;
static int s_dedicated_core_id = -1;
static esp_err_t s_dedicated_init_err = ESP_ERR_INVALID_STATE;
volatile uint32_t g_hbprobe_dedicated_io_enabled;

static void hbprobe_dedicated_io_release_local(void *arg)
{
    (void)arg;

    if (s_dedicated_bundle != NULL) {
        esp_err_t ret = dedic_gpio_del_bundle(s_dedicated_bundle);
        if (ret != ESP_OK) {
            s_dedicated_init_err = ret;
            ESP_LOGW(TAG, "dedicated GPIO bundle release failed on core %d: %s",
                     esp_cpu_get_core_id(), esp_err_to_name(ret));
            return;
        }
        s_dedicated_bundle = NULL;
    }

    s_dedicated_ready = false;
    s_dedicated_enabled = false;
    s_dedicated_jtag = false;
    g_hbprobe_dedicated_io_enabled = 0U;
    s_dedicated_out_mask = 0;
    s_dedicated_in_mask = 0;
    s_dedicated_core_id = -1;
    s_dedicated_init_err = ESP_ERR_INVALID_STATE;
}

static esp_err_t hbprobe_dedicated_io_init_mode(bool jtag)
{
    if (s_dedicated_ready) {
        const int current_core = esp_cpu_get_core_id();
        if (s_dedicated_core_id == current_core && s_dedicated_jtag == jtag) {
            return ESP_OK;
        }
        s_dedicated_init_err = ESP_ERR_INVALID_STATE;
        ESP_LOGW(TAG, "dedicated GPIO bundle mismatch owner=%d current=%d jtag=%u requested=%u",
                 s_dedicated_core_id, current_core, s_dedicated_jtag ? 1U : 0U, jtag ? 1U : 0U);
        return s_dedicated_init_err;
    }

    const int swd_gpio_array[] = {
        PIN_SWCLK_GPIO,
        PIN_SWDIO_GPIO,
        -1,
    };
    const int jtag_gpio_array[] = {
        PIN_JTAG_TCK_GPIO,
        PIN_JTAG_TMS_GPIO,
        PIN_JTAG_TDI_GPIO,
        PIN_JTAG_TDO_GPIO,
    };
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = jtag ? jtag_gpio_array : swd_gpio_array,
        .array_size = jtag ? 4 : 2,
        .flags = {
            .in_en = 1,
            .out_en = 1,
        },
    };

    s_dedicated_init_err = dedic_gpio_new_bundle(&config, &s_dedicated_bundle);
    if (s_dedicated_init_err != ESP_OK) {
        ESP_LOGW(TAG, "dedicated GPIO bundle init failed: %s", esp_err_to_name(s_dedicated_init_err));
        return s_dedicated_init_err;
    }

    ESP_ERROR_CHECK(dedic_gpio_get_out_mask(s_dedicated_bundle, &s_dedicated_out_mask));
    ESP_ERROR_CHECK(dedic_gpio_get_in_mask(s_dedicated_bundle, &s_dedicated_in_mask));
    const uint32_t expected_mask = jtag ?
        (HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK |
         HBPROBE_DEDIC_JTAG_TDI_MASK | HBPROBE_DEDIC_JTAG_TDO_MASK) :
        (HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK);
    if ((s_dedicated_out_mask & expected_mask) != expected_mask ||
        (s_dedicated_in_mask & expected_mask) != expected_mask) {
        s_dedicated_init_err = ESP_ERR_INVALID_STATE;
        ESP_LOGW(TAG, "unexpected dedicated GPIO channel mask out=0x%08" PRIx32 " in=0x%08" PRIx32,
                 s_dedicated_out_mask, s_dedicated_in_mask);
        return s_dedicated_init_err;
    }

    hbprobe_dedicated_write_mask(HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK,
                                 HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK);
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK);

    s_dedicated_ready = true;
    s_dedicated_enabled = true;
    s_dedicated_jtag = jtag;
    g_hbprobe_dedicated_io_enabled = 1U;
    s_dedicated_core_id = esp_cpu_get_core_id();
    s_dedicated_init_err = ESP_OK;
    ESP_LOGI(TAG, "dedicated GPIO ready core=%d jtag=%u out=0x%08" PRIx32 " in=0x%08" PRIx32,
             s_dedicated_core_id, jtag ? 1U : 0U, s_dedicated_out_mask, s_dedicated_in_mask);
    return ESP_OK;
}

esp_err_t hbprobe_dedicated_io_init(void)
{
    return hbprobe_dedicated_io_init_mode(false);
}

esp_err_t hbprobe_dedicated_io_init_jtag(void)
{
    return hbprobe_dedicated_io_init_mode(true);
}

void hbprobe_dedicated_io_release(void)
{
    if (s_dedicated_bundle != NULL && s_dedicated_core_id >= 0 &&
        s_dedicated_core_id != esp_cpu_get_core_id()) {
        esp_err_t ret = esp_ipc_call_blocking((uint32_t)s_dedicated_core_id,
                                              hbprobe_dedicated_io_release_local,
                                              NULL);
        if (ret != ESP_OK) {
            s_dedicated_init_err = ret;
            ESP_LOGW(TAG, "dedicated GPIO cross-core release failed owner=%d current=%d: %s",
                     s_dedicated_core_id, esp_cpu_get_core_id(), esp_err_to_name(ret));
        }
        return;
    }

    hbprobe_dedicated_io_release_local(NULL);
}

bool hbprobe_dedicated_io_ready(void)
{
    return s_dedicated_ready;
}

void hbprobe_dedicated_io_set_enabled(bool enabled)
{
    s_dedicated_enabled = enabled && s_dedicated_ready;
    g_hbprobe_dedicated_io_enabled = s_dedicated_enabled ? 1U : 0U;
}

bool hbprobe_dedicated_io_enabled(void)
{
    return g_hbprobe_dedicated_io_enabled != 0U;
}

int hbprobe_dedicated_io_core_id(void)
{
    return s_dedicated_core_id;
}

uint32_t hbprobe_dedicated_io_out_mask(void)
{
    return s_dedicated_out_mask;
}

uint32_t hbprobe_dedicated_io_in_mask(void)
{
    return s_dedicated_in_mask;
}

esp_err_t hbprobe_dedicated_io_init_error(void)
{
    return s_dedicated_init_err;
}
