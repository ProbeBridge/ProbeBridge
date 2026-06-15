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
    g_hbprobe_dedicated_io_enabled = 0U;
    s_dedicated_out_mask = 0;
    s_dedicated_in_mask = 0;
    s_dedicated_core_id = -1;
    s_dedicated_init_err = ESP_ERR_INVALID_STATE;
}

esp_err_t hbprobe_dedicated_io_init(void)
{
    if (s_dedicated_ready) {
        const int current_core = esp_cpu_get_core_id();
        if (s_dedicated_core_id == current_core) {
            return ESP_OK;
        }
        s_dedicated_init_err = ESP_ERR_INVALID_STATE;
        ESP_LOGW(TAG, "dedicated GPIO bundle belongs to core %d, current core is %d",
                 s_dedicated_core_id, current_core);
        return s_dedicated_init_err;
    }

    const int gpio_array[] = {
        PIN_SWCLK_GPIO,
        PIN_SWDIO_GPIO,
        PIN_nRESET_GPIO,
        -1,
    };
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = gpio_array,
        .array_size = 3,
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
    if ((s_dedicated_out_mask & (HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK | HBPROBE_DEDIC_NRESET_MASK)) !=
        (HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK | HBPROBE_DEDIC_NRESET_MASK)) {
        s_dedicated_init_err = ESP_ERR_INVALID_STATE;
        ESP_LOGW(TAG, "unexpected dedicated GPIO channel mask out=0x%08" PRIx32 " in=0x%08" PRIx32,
                 s_dedicated_out_mask, s_dedicated_in_mask);
        return s_dedicated_init_err;
    }

    hbprobe_dedicated_write_mask(HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK | HBPROBE_DEDIC_NRESET_MASK,
                                 HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK | HBPROBE_DEDIC_NRESET_MASK);
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK | HBPROBE_DEDIC_NRESET_MASK);

    s_dedicated_ready = true;
    s_dedicated_enabled = true;
    g_hbprobe_dedicated_io_enabled = 1U;
    s_dedicated_core_id = esp_cpu_get_core_id();
    s_dedicated_init_err = ESP_OK;
    ESP_LOGI(TAG, "dedicated GPIO ready core=%d out=0x%08" PRIx32 " in=0x%08" PRIx32,
             s_dedicated_core_id, s_dedicated_out_mask, s_dedicated_in_mask);
    return ESP_OK;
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
