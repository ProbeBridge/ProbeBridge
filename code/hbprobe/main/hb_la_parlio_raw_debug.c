#include "hb_la_internal.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/parlio_rx.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "hb_la_parlio_dbg";

#define HB_LA_PARLIO_RAW_DEBUG_MAX_SAMPLES 16384U
#define HB_LA_PARLIO_RAW_DEBUG_DEFAULT_SAMPLES 4096U
#define HB_LA_PARLIO_RAW_DEBUG_BYTES_PER_SAMPLE 2U

static const gpio_num_t s_debug_data_gpios[HB_LA_CHANNEL_COUNT] = {
    GPIO_NUM_39, GPIO_NUM_40, GPIO_NUM_41, GPIO_NUM_42,
    GPIO_NUM_43, GPIO_NUM_44, GPIO_NUM_45, GPIO_NUM_46,
    GPIO_NUM_47, GPIO_NUM_48, GPIO_NUM_49, GPIO_NUM_50,
    GPIO_NUM_52, GPIO_NUM_53, GPIO_NUM_54, GPIO_NUM_11,
};

static parlio_rx_unit_handle_t s_rx_unit;
static parlio_rx_delimiter_handle_t s_rx_delimiter;
static uint8_t *s_payload;
static uint32_t s_sample_count = HB_LA_PARLIO_RAW_DEBUG_DEFAULT_SAMPLES;
static uint32_t s_sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
static uint32_t s_rx_clk_gpio = HB_LA_DEFAULT_RX_CLK_IN_GPIO;
static uint32_t s_sample_edge = HB_LA_RX_SAMPLE_EDGE_NEG;
static volatile bool s_active;
static volatile bool s_done;
static volatile uint32_t s_captured_bytes;
static volatile uint32_t s_overflow;
static volatile uint32_t s_last_error;

static uint32_t hb_la_parlio_raw_debug_buffer_bytes(void)
{
    return s_sample_count * HB_LA_PARLIO_RAW_DEBUG_BYTES_PER_SAMPLE;
}

static uint32_t hb_la_parlio_raw_debug_sync_len(uint32_t len)
{
    return (len + HB_LA_CACHE_LINE_BYTES - 1U) &
           ~(HB_LA_CACHE_LINE_BYTES - 1U);
}

static void hb_la_parlio_raw_debug_msync_c2m_invalidate(void *ptr, uint32_t len)
{
    if (ptr == NULL || len == 0U) {
        return;
    }
    (void)esp_cache_msync(ptr, hb_la_parlio_raw_debug_sync_len(len),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                          ESP_CACHE_MSYNC_FLAG_INVALIDATE);
}

static void hb_la_parlio_raw_debug_msync_m2c(void *ptr, uint32_t len)
{
    if (ptr == NULL || len == 0U) {
        return;
    }
    const uintptr_t start = (uintptr_t)ptr & ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    const uintptr_t end = ((uintptr_t)ptr + len + HB_LA_CACHE_LINE_BYTES - 1U) &
                          ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    (void)esp_cache_msync((void *)start, (uint32_t)(end - start),
                          ESP_CACHE_MSYNC_FLAG_DIR_M2C);
}

static bool IRAM_ATTR hb_la_parlio_raw_debug_done_cb(
    parlio_rx_unit_handle_t rx_unit,
    const parlio_rx_event_data_t *edata,
    void *user_data)
{
    (void)rx_unit;
    (void)user_data;
    if (edata == NULL || edata->recv_bytes == 0U) {
        s_overflow++;
        s_captured_bytes = 0U;
    } else {
        s_captured_bytes = (uint32_t)edata->recv_bytes;
    }
    s_done = true;
    s_active = false;
    return false;
}

void hb_la_parlio_raw_debug_stop(void)
{
    s_active = false;
    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter,
                                                  false);
        (void)parlio_rx_unit_wait_all_done(s_rx_unit, 10);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    if (s_rx_delimiter != NULL) {
        (void)parlio_del_rx_delimiter(s_rx_delimiter);
        s_rx_delimiter = NULL;
    }
    if (s_rx_unit != NULL) {
        (void)parlio_del_rx_unit(s_rx_unit);
        s_rx_unit = NULL;
    }
}

esp_err_t hb_la_parlio_raw_debug_config(uint32_t selector, uint32_t value)
{
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (selector) {
    case 1:
        if (value < 16U || value > HB_LA_PARLIO_RAW_DEBUG_MAX_SAMPLES) {
            return ESP_ERR_INVALID_ARG;
        }
        s_sample_count = value;
        return ESP_OK;
    case 2:
        if (value > 54U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_rx_clk_gpio = value;
        return ESP_OK;
    case 3:
        if (value != HB_LA_RX_SAMPLE_EDGE_NEG &&
            value != HB_LA_RX_SAMPLE_EDGE_POS) {
            return ESP_ERR_INVALID_ARG;
        }
        s_sample_edge = value;
        return ESP_OK;
    case 4:
        return value == HB_LA_CHANNEL_COUNT ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

esp_err_t hb_la_parlio_raw_debug_start(uint32_t sample_rate_hz)
{
    hb_la_parlio_raw_debug_stop();
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    s_sample_rate_hz = sample_rate_hz;
    s_done = false;
    s_captured_bytes = 0U;
    s_overflow = 0U;
    s_last_error = ESP_OK;

    const uint32_t buffer_bytes = hb_la_parlio_raw_debug_buffer_bytes();
    if (s_payload == NULL) {
        s_payload = heap_caps_aligned_alloc(
            HB_LA_CACHE_LINE_BYTES,
            HB_LA_PARLIO_RAW_DEBUG_MAX_SAMPLES *
                HB_LA_PARLIO_RAW_DEBUG_BYTES_PER_SAMPLE,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
        if (s_payload == NULL) {
            s_last_error = (uint32_t)ESP_ERR_NO_MEM;
            return ESP_ERR_NO_MEM;
        }
    }
    memset(s_payload, 0, buffer_bytes);
    hb_la_parlio_raw_debug_msync_c2m_invalidate(s_payload, buffer_bytes);

    parlio_rx_unit_config_t rx_cfg = {
        .trans_queue_depth = 1,
        .max_recv_size = hb_la_parlio_raw_debug_sync_len(buffer_bytes),
        .dma_burst_size = 64,
        .data_width = HB_LA_CHANNEL_COUNT,
        .clk_src = PARLIO_CLK_SRC_EXTERNAL,
        .ext_clk_freq_hz = sample_rate_hz,
        .exp_clk_freq_hz = sample_rate_hz,
        .clk_in_gpio_num = (gpio_num_t)s_rx_clk_gpio,
        .clk_out_gpio_num = GPIO_NUM_NC,
        .valid_gpio_num = GPIO_NUM_NC,
        .flags = {
            .free_clk = 0,
            .clk_gate_en = false,
        },
    };
    for (uint32_t i = 0; i < PARLIO_RX_UNIT_MAX_DATA_WIDTH; i++) {
        rx_cfg.data_gpio_nums[i] = GPIO_NUM_NC;
    }
    for (uint32_t i = 0; i < HB_LA_CHANNEL_COUNT; i++) {
        rx_cfg.data_gpio_nums[i] = s_debug_data_gpios[i];
    }

    esp_err_t ret = parlio_new_rx_unit(&rx_cfg, &s_rx_unit);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "new raw debug RX unit failed");

    parlio_rx_soft_delimiter_config_t delimiter_cfg = {
        .sample_edge = s_sample_edge == HB_LA_RX_SAMPLE_EDGE_NEG ?
            PARLIO_SAMPLE_EDGE_NEG : PARLIO_SAMPLE_EDGE_POS,
        .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .eof_data_len = buffer_bytes,
        .timeout_ticks = 0,
    };
    ret = parlio_new_rx_soft_delimiter(&delimiter_cfg, &s_rx_delimiter);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "new raw debug delimiter failed");

    parlio_rx_event_callbacks_t callbacks = {
        .on_receive_done = hb_la_parlio_raw_debug_done_cb,
    };
    ret = parlio_rx_unit_register_event_callbacks(s_rx_unit, &callbacks, NULL);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "register raw debug callback failed");

    ret = parlio_rx_unit_enable(s_rx_unit, true);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "enable raw debug RX unit failed");
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "start raw debug delimiter failed");

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = false,
        .flags.indirect_mount = false,
    };
    s_active = true;
    ret = parlio_rx_unit_receive(s_rx_unit, s_payload, buffer_bytes, &recv_cfg);
    if (ret != ESP_OK) {
        s_active = false;
        goto err;
    }
    ESP_LOGI(TAG, "PARLIO raw debug started rate=%" PRIu32
             " samples=%" PRIu32 " bytes=%" PRIu32 " clk_gpio=%" PRIu32
             " edge=%s",
             sample_rate_hz, s_sample_count, buffer_bytes, s_rx_clk_gpio,
             s_sample_edge == HB_LA_RX_SAMPLE_EDGE_NEG ? "neg" : "pos");
    return ESP_OK;

err:
    s_last_error = (uint32_t)ret;
    hb_la_parlio_raw_debug_stop();
    return ret;
}

void hb_la_parlio_raw_debug_get_info(hbprobe_la_parlio_raw_debug_info_t *info)
{
    if (info == NULL) {
        return;
    }
    memset(info, 0, sizeof(*info));
    const uint32_t captured_bytes = s_captured_bytes;
    info->magic = HBPROBE_LA_PARLIO_RAW_DEBUG_MAGIC;
    info->version = HB_LA_VERSION;
    info->state = s_active ? 1U : 0U;
    info->sample_rate_hz = s_sample_rate_hz;
    info->requested_samples = s_sample_count;
    info->captured_bytes = captured_bytes;
    info->captured_samples =
        captured_bytes / HB_LA_PARLIO_RAW_DEBUG_BYTES_PER_SAMPLE;
    info->done = s_done ? 1U : 0U;
    info->overflow = s_overflow;
    info->last_error = s_last_error;
    info->rx_clk_gpio = s_rx_clk_gpio;
    info->sample_edge = s_sample_edge;
    info->data_width = HB_LA_CHANNEL_COUNT;
    info->buffer_bytes = hb_la_parlio_raw_debug_buffer_bytes();
}

uint32_t hb_la_parlio_raw_debug_read(uint32_t offset, uint8_t *dst,
                                     uint32_t len)
{
    const uint32_t captured_bytes = s_captured_bytes;
    if (dst == NULL || len == 0U || s_payload == NULL ||
        offset >= captured_bytes) {
        return 0U;
    }
    uint32_t read_len = captured_bytes - offset;
    if (read_len > len) {
        read_len = len;
    }
    hb_la_parlio_raw_debug_msync_m2c(s_payload + offset, read_len);
    memcpy(dst, s_payload + offset, read_len);
    return read_len;
}
