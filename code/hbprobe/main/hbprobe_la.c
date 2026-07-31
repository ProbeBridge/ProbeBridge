#include "hbprobe_la.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_check.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hb_la_internal.h"
#include "hb_la_pinmap.h"
#include "tusb.h"

static const char *TAG = "hbprobe_la";

static hb_la_config_t s_la_config = {
    .sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ,
    .requested_active_channels = HB_LA_CHANNEL_COUNT,
    .active_channels = HB_LA_CHANNEL_COUNT,
    .psram_bytes = HB_LA_PRLE_DEFAULT_PSRAM_BYTES,
    .direct_payload_bytes = 0U,
    .target_bytes = 0ULL,
    .requested_pair_raw_mask = 0U,
    .raw_pair_mask = 0U,
    .requested_enabled_mask = HB_LA_DEFAULT_CHANNEL_MASK,
    .requested_raw_mask = 0U,
    .rx_clock_mode = HB_LA_DEFAULT_RX_CLOCK_MODE,
    .rx_clk_gpio = HB_LA_DEFAULT_RX_CLK_IN_GPIO,
    .rx_sample_edge = HB_LA_RX_SAMPLE_EDGE_POS,
    .physical_config_valid = false,
    .force_group_raw = false,
    .profile_enabled = false,
};
static bool s_initialized;
static bool s_active;
static bool s_input_only_active;
static bool s_usb_open;
static uint32_t s_last_error;
static uint32_t s_start_result;
static int64_t s_start_us;
static TaskHandle_t s_stop_task;
static uint8_t s_read_bounce[4096];
static TaskHandle_t s_synthetic_task;
static uint8_t *s_synthetic_raw;
static uint32_t s_synthetic_mode;
static uint32_t s_synthetic_raw_mode = UINT32_MAX;
static bool s_synthetic_active;
static hb_la_input_stats_t s_synthetic_stats;
static uint32_t s_submit_debug_blocks = 3U;
static uint32_t s_submit_debug_bytes_per_block = 4096U;

enum {
    HBPROBE_LA_SYNTH_ALL_RAW_DIRECT = 0U,
    HBPROBE_LA_SYNTH_MIXED_RAW_RLE = 1U,
    HBPROBE_LA_SYNTH_RLE_ABORT_TO_RAW = 2U,
    HBPROBE_LA_SYNTH_CHECKER_BY_PAIR = 3U,
    HBPROBE_LA_SYNTH_BOUNDARY_MIX = 4U,
    HBPROBE_LA_SYNTH_MAX = HBPROBE_LA_SYNTH_BOUNDARY_MIX,
};

void hb_la_put_u16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

void hb_la_put_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

void hb_la_put_u64(uint8_t *dst, uint64_t value)
{
    hb_la_put_u32(dst, (uint32_t)value);
    hb_la_put_u32(dst + 4, (uint32_t)(value >> 32));
}

uint32_t hb_la_cache_sync_len(uint32_t len)
{
    return (len + HB_LA_CACHE_LINE_BYTES - 1U) &
           ~(HB_LA_CACHE_LINE_BYTES - 1U);
}

uint32_t hb_la_rate_u32(uint64_t bytes, uint64_t elapsed_us)
{
    if (elapsed_us == 0ULL) {
        return 0U;
    }
    uint64_t rate = (bytes * 1000000ULL) / elapsed_us;
    return rate > UINT32_MAX ? UINT32_MAX : (uint32_t)rate;
}

static uint32_t hbprobe_la_mask_for_active(uint32_t active)
{
    if (active >= HB_LA_CHANNEL_COUNT) {
        return HB_LA_DEFAULT_CHANNEL_MASK;
    }
    return active == 0U ? 0U : ((1UL << active) - 1UL);
}

static uint32_t hbprobe_la_pair_mask_to_physical_mask(uint32_t pair_mask,
                                                       uint32_t enabled_mask)
{
    uint32_t physical_mask = 0U;
    for (uint32_t pair = 0; pair < HB_LA_PAIR_COUNT; pair++) {
        if ((pair_mask & (1UL << pair)) == 0U) {
            continue;
        }
        const uint32_t even = pair * 2U;
        physical_mask |= 1UL << even;
        if (even + 1U < HB_LA_CHANNEL_COUNT) {
            physical_mask |= 1UL << (even + 1U);
        }
    }
    return physical_mask & enabled_mask & HB_LA_DEFAULT_CHANNEL_MASK;
}

static void hbprobe_la_channel_map_clear(hb_la_config_t *config)
{
    config->map_error = 0U;
    config->resolved_enabled_mask = 0U;
    config->resolved_raw_mask = 0U;
    config->valid_logical_mask = 0U;
    config->padding_logical_mask = 0U;
    config->active_channels = 0U;
    config->raw_pair_mask = 0U;
    memset(config->logical_to_physical, 0xFF,
           sizeof(config->logical_to_physical));
    memset(config->physical_to_logical, 0xFF,
           sizeof(config->physical_to_logical));
}

static bool hbprobe_la_channel_map_append(hb_la_config_t *config,
                                          uint8_t physical,
                                          uint32_t *logical_index,
                                          uint32_t *valid_mask,
                                          uint32_t *padding_mask)
{
    if (*logical_index >= HB_LA_CHANNEL_COUNT) {
        return false;
    }
    const uint32_t lane = *logical_index;
    config->logical_to_physical[lane] = physical;
    if (physical < HB_LA_CHANNEL_COUNT) {
        config->physical_to_logical[physical] = (uint8_t)lane;
        *valid_mask |= 1UL << lane;
    } else {
        *padding_mask |= 1UL << lane;
    }
    *logical_index = lane + 1U;
    return true;
}

static bool hbprobe_la_first_mask_channel(uint32_t mask, uint32_t *channel)
{
    for (uint32_t ch = 0; ch < HB_LA_CHANNEL_COUNT; ch++) {
        if ((mask & (1UL << ch)) != 0U) {
            *channel = ch;
            return true;
        }
    }
    return false;
}

static uint32_t hbprobe_la_pair_prefix_mask(uint32_t pairs)
{
    if (pairs >= HB_LA_PAIR_COUNT) {
        return (1UL << HB_LA_PAIR_COUNT) - 1UL;
    }
    return pairs == 0U ? 0U : ((1UL << pairs) - 1UL);
}

static esp_err_t hbprobe_la_resolve_channel_map(hb_la_config_t *config)
{
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    hbprobe_la_channel_map_clear(config);
    config->map_version++;

    uint32_t active = config->requested_active_channels;
    if (active == 0U) {
        active = HB_LA_CHANNEL_COUNT;
    }
    if (active < 2U || active > HB_LA_CHANNEL_COUNT) {
        config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t enabled = config->requested_enabled_mask & HB_LA_DEFAULT_CHANNEL_MASK;
    uint32_t raw = config->requested_raw_mask & enabled;
    if (!config->physical_config_valid) {
        enabled = hbprobe_la_mask_for_active(active);
        raw = hbprobe_la_pair_mask_to_physical_mask(
            config->requested_pair_raw_mask, enabled);
        config->requested_enabled_mask = enabled;
        config->requested_raw_mask = raw;
    }
    if (enabled == 0U) {
        config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t mix = enabled & ~raw;
    const uint32_t real_count = (uint32_t)__builtin_popcount(enabled);
    uint32_t valid = 0U;
    uint32_t padding = 0U;
    uint32_t logical = 0U;

    for (uint32_t ch = 0; ch < HB_LA_CHANNEL_COUNT; ch++) {
        if ((raw & (1UL << ch)) == 0U) {
            continue;
        }
        if (!hbprobe_la_channel_map_append(config, (uint8_t)ch, &logical,
                                           &valid, &padding)) {
            config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }

    if ((logical & 1U) != 0U) {
        uint32_t stolen_mix_ch = 0U;
        if (real_count >= HB_LA_CHANNEL_COUNT &&
            hbprobe_la_first_mask_channel(mix, &stolen_mix_ch)) {
            mix &= ~(1UL << stolen_mix_ch);
            raw |= 1UL << stolen_mix_ch;
            if (!hbprobe_la_channel_map_append(config, (uint8_t)stolen_mix_ch,
                                               &logical, &valid, &padding)) {
                config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
                return ESP_ERR_INVALID_ARG;
            }
        } else if (!hbprobe_la_channel_map_append(config, 0xFFU, &logical,
                                                  &valid, &padding)) {
            config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }
    const uint32_t raw_pairs = logical / 2U;

    for (uint32_t ch = 0; ch < HB_LA_CHANNEL_COUNT; ch++) {
        if ((mix & (1UL << ch)) == 0U) {
            continue;
        }
        if (!hbprobe_la_channel_map_append(config, (uint8_t)ch, &logical,
                                           &valid, &padding)) {
            config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }

    while (logical < 2U || (logical & 1U) != 0U) {
        if (!hbprobe_la_channel_map_append(config, 0xFFU, &logical,
                                           &valid, &padding)) {
            config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (logical > HB_LA_CHANNEL_COUNT) {
        config->map_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    config->resolved_enabled_mask = enabled;
    config->resolved_raw_mask = raw & enabled;
    config->valid_logical_mask = valid;
    config->padding_logical_mask = padding;
    config->active_channels = logical;
    config->raw_pair_mask = hbprobe_la_pair_prefix_mask(raw_pairs);
    if (config->physical_config_valid) {
        config->requested_pair_raw_mask = config->raw_pair_mask;
    }
    config->map_error = 0U;
    return ESP_OK;
}

static esp_err_t hbprobe_la_apply_config(void)
{
    ESP_RETURN_ON_ERROR(hbprobe_la_resolve_channel_map(&s_la_config), TAG,
                        "resolve LA channel map failed");
    return hb_la_encoder_config(&s_la_config);
}

static void hbprobe_la_get_channel_map(hbprobe_la_prle_channel_map_t *map)
{
    if (map == NULL) {
        return;
    }
    const hb_la_config_t *src = &s_la_config;
    memset(map, 0, sizeof(*map));
    map->magic = HB_LA_PRLE_CHANNEL_MAP_MAGIC;
    map->version = HB_LA_VERSION;
    map->size = sizeof(*map);
    map->map_version = src->map_version;
    map->flags = src->physical_config_valid ? 1U : 0U;
    map->error = src->map_error;
    map->requested_enabled_mask = src->requested_enabled_mask;
    map->requested_raw_mask = src->requested_raw_mask;
    map->resolved_enabled_mask = src->resolved_enabled_mask;
    map->resolved_raw_mask = src->resolved_raw_mask;
    map->valid_logical_mask = src->valid_logical_mask;
    map->padding_logical_mask = src->padding_logical_mask;
    map->active_channels = src->active_channels;
    map->raw_pair_mask = src->raw_pair_mask;
    memcpy(map->logical_to_physical, src->logical_to_physical,
           sizeof(map->logical_to_physical));
    memcpy(map->physical_to_logical, src->physical_to_logical,
           sizeof(map->physical_to_logical));
}

static esp_err_t hbprobe_la_stop(void);
static void hbprobe_la_wait_old_stop_task(void);

static uint64_t hbprobe_la_mix64(uint32_t seed)
{
    uint64_t x = (uint64_t)seed + 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static void hbprobe_la_set_pair_word(uint8_t *dst, uint32_t word,
                                     uint32_t pair, uint64_t value)
{
    const uint32_t base_group = word * 8U;
    for (uint32_t byte = 0; byte < 8U; byte++) {
        dst[(base_group + byte) * HB_LA_PAIR_COUNT + pair] =
            (uint8_t)(value >> (byte * 8U));
    }
}

static uint64_t hbprobe_la_pair_pattern(uint32_t pair, uint32_t state)
{
    const uint64_t salt = 0x1111111111111111ULL * (uint64_t)(pair + 1U);
    return (state & 1U) != 0U ?
        (0xA55AA55AA55AA55AULL ^ salt) :
        (0x3CC33CC33CC33CC3ULL ^ salt);
}

static void hbprobe_la_fill_synthetic_raw(uint8_t *dst, uint32_t len)
{
    memset(dst, 0, len);
    const uint32_t group_count = len / HB_LA_PAIR_COUNT;
    const uint32_t word_count = group_count / 8U;

    if (s_synthetic_mode == HBPROBE_LA_SYNTH_ALL_RAW_DIRECT) {
        uint32_t x = 0x6D2B79F5U;
        for (uint32_t i = 0; i < len; i++) {
            x = x * 1664525U + 1013904223U;
            dst[i] = (uint8_t)(x >> 24);
        }
        return;
    }

    for (uint32_t word = 0; word < word_count; word++) {
        for (uint32_t pair = 0; pair < HB_LA_PAIR_COUNT; pair++) {
            uint64_t value = 0ULL;
            switch (s_synthetic_mode) {
            case HBPROBE_LA_SYNTH_MIXED_RAW_RLE:
                if ((pair & 1U) == 0U) {
                    value = hbprobe_la_mix64(word * 17U + pair * 257U);
                } else {
                    value = 0x0101010101010101ULL * (uint64_t)(pair + 1U);
                }
                break;
            case HBPROBE_LA_SYNTH_RLE_ABORT_TO_RAW:
                value = hbprobe_la_pair_pattern(
                    pair, word < 64U ? (word / 4U) : word);
                break;
            case HBPROBE_LA_SYNTH_CHECKER_BY_PAIR:
                value = hbprobe_la_pair_pattern(pair, word / 2U);
                break;
            case HBPROBE_LA_SYNTH_BOUNDARY_MIX:
                if (pair < 4U) {
                    value = hbprobe_la_mix64(word * 31U + pair * 4099U);
                } else {
                    value = 0x1010101010101010ULL * (uint64_t)(pair + 1U);
                }
                break;
            default:
                value = hbprobe_la_mix64(word * 17U + pair);
                break;
            }
            hbprobe_la_set_pair_word(dst, word, pair, value);
        }
    }
}

static void hbprobe_la_get_input_stats(hb_la_input_stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    if (s_synthetic_active || s_synthetic_stats.direct_completed_blocks != 0U) {
        *stats = s_synthetic_stats;
    } else {
        hb_la_input_get_stats(stats);
    }
}

static void hbprobe_la_synthetic_task_fn(void *arg)
{
    (void)arg;
    const int64_t start_us = esp_timer_get_time();
    uint32_t sequence = 0U;
    uint64_t produced = 0ULL;
    const uint64_t target = s_la_config.target_bytes;

    const uint32_t max_pending = HB_LA_PRLE_WORKER_COUNT * 4U;
    while (s_active && !hb_la_encoder_stop_requested() &&
           (target == 0ULL || produced < target)) {
        while (s_active && !hb_la_encoder_stop_requested()) {
            uint32_t completed = hb_la_encoder_completed_blocks();
            uint32_t pending = sequence > completed ? sequence - completed : 0U;
            if (pending < max_pending &&
                hb_la_encoder_psram_free_blocks() > HB_LA_PRLE_WORKER_COUNT + 2U) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1));
        }
        if (!s_active || hb_la_encoder_stop_requested()) {
            break;
        }
        hb_la_raw_work_item_t item = {
            .idx = sequence % HB_LA_RAW_BLOCK_COUNT,
            .sequence = sequence,
            .data = s_synthetic_raw,
            .len = HB_LA_RAW_BLOCK_BYTES,
        };
        if (!hb_la_encoder_submit_block(&item, 100U)) {
            if (hb_la_encoder_stop_requested() || !s_active) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        sequence++;
        produced += HB_LA_RAW_BLOCK_BYTES;
        uint32_t completed = hb_la_encoder_completed_blocks();
        uint32_t pending = sequence > completed ? sequence - completed : 0U;
        if (pending > s_synthetic_stats.raw_queue_high_watermark) {
            s_synthetic_stats.raw_queue_high_watermark = pending;
        }
        s_synthetic_stats.bytes_observed = produced;
        s_synthetic_stats.partial_callback_count = sequence;
        s_synthetic_stats.partial_min_bytes = HB_LA_RAW_BLOCK_BYTES;
        s_synthetic_stats.partial_max_bytes = HB_LA_RAW_BLOCK_BYTES;
        s_synthetic_stats.partial_total_bytes = produced;
        s_synthetic_stats.direct_completed_blocks = sequence;
        s_synthetic_stats.direct_payload_bytes = HB_LA_RAW_BLOCK_BYTES * HB_LA_RAW_BLOCK_COUNT;
        s_synthetic_stats.direct_block_count = HB_LA_RAW_BLOCK_COUNT;
    }

    hb_la_encoder_stop(1000U);
    int64_t elapsed = esp_timer_get_time() - start_us;
    if (elapsed > 0) {
        hb_la_encoder_note_capture_done((uint64_t)elapsed);
    }
    s_active = false;
    s_synthetic_active = false;
    s_synthetic_stats.stop_requested = true;
    s_synthetic_task = NULL;
    vTaskDelete(NULL);
}

static esp_err_t hbprobe_la_synthetic_start(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (s_active) {
        ESP_RETURN_ON_ERROR(hbprobe_la_stop(), TAG, "stop active LA session failed");
    }
    hbprobe_la_wait_old_stop_task();

    s_la_config.sample_rate_hz = sample_rate_hz;
    s_last_error = ESP_OK;
    s_start_result = ESP_OK;
    memset(&s_synthetic_stats, 0, sizeof(s_synthetic_stats));

    esp_err_t ret = hbprobe_la_apply_config();
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }
    ret = hb_la_encoder_start(&s_la_config);
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }
    if (s_synthetic_raw == NULL) {
        s_synthetic_raw = heap_caps_aligned_alloc(HB_LA_CACHE_LINE_BYTES,
                                                  HB_LA_RAW_BLOCK_BYTES,
                                                  MALLOC_CAP_INTERNAL |
                                                  MALLOC_CAP_DMA |
                                                  MALLOC_CAP_8BIT);
        if (s_synthetic_raw == NULL) {
            hb_la_encoder_stop(1000U);
            s_last_error = (uint32_t)ESP_ERR_NO_MEM;
            s_start_result = (uint32_t)ESP_ERR_NO_MEM;
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_synthetic_raw_mode != s_synthetic_mode) {
        hbprobe_la_fill_synthetic_raw(s_synthetic_raw, HB_LA_RAW_BLOCK_BYTES);
        (void)esp_cache_msync(s_synthetic_raw,
                              hb_la_cache_sync_len(HB_LA_RAW_BLOCK_BYTES),
                              ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                              ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        s_synthetic_raw_mode = s_synthetic_mode;
    }

    s_start_us = esp_timer_get_time();
    s_active = true;
    s_synthetic_active = true;
    BaseType_t task_ok = xTaskCreatePinnedToCore(
        hbprobe_la_synthetic_task_fn, "la_synth", 4096, NULL,
        HB_LA_PRLE_STOP_TASK_PRIORITY - 1U, &s_synthetic_task, 0);
    if (task_ok != pdPASS) {
        s_active = false;
        s_synthetic_active = false;
        hb_la_encoder_stop(1000U);
        s_last_error = (uint32_t)ESP_ERR_NO_MEM;
        s_start_result = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "LA synthetic PRLE bench started mode=%" PRIu32
             " rate=%" PRIu32 " raw_block_bytes=%u psram=%" PRIu32,
             s_synthetic_mode, sample_rate_hz, HB_LA_RAW_BLOCK_BYTES,
             s_la_config.psram_bytes);
    return ESP_OK;
}

static void hbprobe_la_stop_task(void *arg)
{
    (void)arg;
    while (s_active) {
        if (hb_la_input_stop_requested() || hb_la_encoder_stop_requested()) {
            (void)hbprobe_la_stop();
            break;
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
    }
    hb_la_input_set_stop_notify_task(NULL);
    s_stop_task = NULL;
    vTaskDelete(NULL);
}

static void hbprobe_la_wait_old_stop_task(void)
{
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    for (uint32_t i = 0; s_stop_task != NULL && s_stop_task != self && i < 100U; i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

static esp_err_t hbprobe_la_start(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (s_active) {
        ESP_RETURN_ON_ERROR(hbprobe_la_stop(), TAG, "stop active LA session failed");
    }
    hbprobe_la_wait_old_stop_task();

    s_la_config.sample_rate_hz = sample_rate_hz;
    s_last_error = ESP_OK;
    s_start_result = ESP_OK;
    s_synthetic_active = false;
    memset(&s_synthetic_stats, 0, sizeof(s_synthetic_stats));

    esp_err_t ret = hbprobe_la_apply_config();
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }
    ret = hb_la_encoder_start(&s_la_config);
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }

    s_start_us = esp_timer_get_time();
    s_active = true;
    ret = hb_la_input_start(&s_la_config);
    if (ret != ESP_OK) {
        s_active = false;
        hb_la_input_stop();
        hb_la_encoder_stop(1000U);
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }

    BaseType_t task_ok = xTaskCreatePinnedToCore(
        hbprobe_la_stop_task, "la_stop", 4096, NULL,
        HB_LA_PRLE_STOP_TASK_PRIORITY, &s_stop_task, 0);
    if (task_ok != pdPASS) {
        (void)hbprobe_la_stop();
        s_last_error = (uint32_t)ESP_ERR_NO_MEM;
        s_start_result = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }
    hb_la_input_set_stop_notify_task(s_stop_task);
    ESP_LOGI(TAG, "LA product path started rate=%" PRIu32
             " raw_blocks=%u raw_block_bytes=%u direct_payload=%" PRIu32
             " psram=%" PRIu32,
             sample_rate_hz, HB_LA_RAW_BLOCK_COUNT, HB_LA_RAW_BLOCK_BYTES,
             s_la_config.direct_payload_bytes, s_la_config.psram_bytes);
    return ESP_OK;
}

static esp_err_t hbprobe_la_stop(void)
{
    if (!s_active) {
        hb_la_input_stop();
        return ESP_OK;
    }

    s_active = false;
    hb_la_input_set_stop_notify_task(NULL);
    if (!s_synthetic_active) {
        hb_la_input_stop();
    }
    if (!s_input_only_active) {
        hb_la_encoder_stop(1000U);
    }
    s_synthetic_active = false;
    if (!s_input_only_active && s_start_us != 0) {
        int64_t elapsed = esp_timer_get_time() - s_start_us;
        if (elapsed > 0) {
            hb_la_encoder_note_capture_done((uint64_t)elapsed);
        }
    }
    s_input_only_active = false;
    ESP_LOGI(TAG, "LA product path stopped");
    return ESP_OK;
}

static esp_err_t hbprobe_la_debug_capture_start(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (s_active) {
        ESP_RETURN_ON_ERROR(hbprobe_la_stop(), TAG, "stop active LA session failed");
    }
    hbprobe_la_wait_old_stop_task();

    s_la_config.sample_rate_hz = sample_rate_hz;
    s_last_error = ESP_OK;
    s_start_result = ESP_OK;

    esp_err_t ret = hbprobe_la_apply_config();
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }

    s_input_only_active = true;
    s_start_us = esp_timer_get_time();
    s_active = true;
    ret = hb_la_input_debug_start(&s_la_config, HB_LA_RAW_BLOCK_BYTES);
    if (ret != ESP_OK) {
        s_active = false;
        s_input_only_active = false;
        hb_la_input_stop();
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }

    BaseType_t task_ok = xTaskCreatePinnedToCore(
        hbprobe_la_stop_task, "la_dbg_stop", 4096, NULL,
        HB_LA_PRLE_STOP_TASK_PRIORITY, &s_stop_task, 0);
    if (task_ok != pdPASS) {
        (void)hbprobe_la_stop();
        s_last_error = (uint32_t)ESP_ERR_NO_MEM;
        s_start_result = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }
    hb_la_input_set_stop_notify_task(s_stop_task);
    ESP_LOGI(TAG, "LA input-only debug capture started rate=%" PRIu32
             " bytes=%u", sample_rate_hz, HB_LA_RAW_BLOCK_BYTES);
    return ESP_OK;
}

static esp_err_t hbprobe_la_submit_debug_config(uint32_t selector,
                                                uint32_t value)
{
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (selector) {
    case 1:
        if (value == 0U || value > HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS) {
            return ESP_ERR_INVALID_ARG;
        }
        s_submit_debug_blocks = value;
        return ESP_OK;
    case 2:
        if (value == 0U || value > HB_LA_RAW_BLOCK_BYTES ||
            (value & 7U) != 0U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_submit_debug_bytes_per_block = value;
        return ESP_OK;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

static esp_err_t hbprobe_la_submit_debug_start(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (s_active) {
        ESP_RETURN_ON_ERROR(hbprobe_la_stop(), TAG, "stop active LA session failed");
    }
    hbprobe_la_wait_old_stop_task();

    s_la_config.sample_rate_hz = sample_rate_hz;
    s_last_error = ESP_OK;
    s_start_result = ESP_OK;

    esp_err_t ret = hbprobe_la_apply_config();
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }

    s_input_only_active = true;
    s_start_us = esp_timer_get_time();
    s_active = true;
    ret = hb_la_input_submit_debug_start(&s_la_config, s_submit_debug_blocks,
                                         s_submit_debug_bytes_per_block);
    if (ret != ESP_OK) {
        s_active = false;
        s_input_only_active = false;
        hb_la_input_stop();
        s_last_error = (uint32_t)ret;
        s_start_result = (uint32_t)ret;
        return ret;
    }

    BaseType_t task_ok = xTaskCreatePinnedToCore(
        hbprobe_la_stop_task, "la_subdbg_stop", 4096, NULL,
        HB_LA_PRLE_STOP_TASK_PRIORITY, &s_stop_task, 0);
    if (task_ok != pdPASS) {
        (void)hbprobe_la_stop();
        s_last_error = (uint32_t)ESP_ERR_NO_MEM;
        s_start_result = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }
    hb_la_input_set_stop_notify_task(s_stop_task);
    ESP_LOGI(TAG, "LA submit-debug capture started rate=%" PRIu32
             " blocks=%" PRIu32 " bytes_per_block=%" PRIu32,
             sample_rate_hz, s_submit_debug_blocks,
             s_submit_debug_bytes_per_block);
    return ESP_OK;
}

static esp_err_t hbprobe_la_prle_config(uint32_t selector, uint32_t value)
{
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }

    switch (selector) {
    case 1:
        if (value < 2U || value > HB_LA_CHANNEL_COUNT) {
            return ESP_ERR_INVALID_ARG;
        }
        s_la_config.requested_active_channels = value;
        if (!s_la_config.physical_config_valid) {
            s_la_config.requested_enabled_mask = hbprobe_la_mask_for_active(value);
        }
        return hbprobe_la_apply_config();
    case 2:
        if (value == 0U) {
            value = HB_LA_PRLE_DEFAULT_PSRAM_BYTES;
        }
        value = hb_la_cache_sync_len(value);
        if (value < HB_LA_PRLE_PSRAM_BLOCK_BYTES) {
            return ESP_ERR_INVALID_ARG;
        }
        s_la_config.psram_bytes = value;
        return hbprobe_la_apply_config();
    case 3:
        s_la_config.target_bytes = (uint64_t)(value & ~(HB_LA_CACHE_LINE_BYTES - 1U));
        return hbprobe_la_apply_config();
    case 4:
        return value == HB_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK ?
            ESP_OK : ESP_ERR_NOT_SUPPORTED;
    case 5:
        if (value != 0U) {
            if ((value % HB_LA_RAW_BLOCK_BYTES) != 0U) {
                return ESP_ERR_NOT_SUPPORTED;
            }
            const uint32_t blocks = value / HB_LA_RAW_BLOCK_BYTES;
            if (blocks < HB_LA_RAW_BLOCK_MIN_COUNT ||
                blocks > HB_LA_RAW_BLOCK_COUNT) {
                return ESP_ERR_NOT_SUPPORTED;
            }
        }
        s_la_config.direct_payload_bytes = value;
        return hbprobe_la_apply_config();
    case 6:
    case 7:
        return value == 0U ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
    case 8:
        s_la_config.force_group_raw = value != 0U;
        return hbprobe_la_apply_config();
    case 9:
        s_la_config.physical_config_valid = false;
        s_la_config.requested_pair_raw_mask =
            value & ((1UL << HB_LA_PAIR_COUNT) - 1UL);
        return hbprobe_la_apply_config();
    case 10:
        s_la_config.physical_config_valid = true;
        s_la_config.requested_enabled_mask =
            value & HB_LA_DEFAULT_CHANNEL_MASK;
        return hbprobe_la_apply_config();
    case 11:
        s_la_config.physical_config_valid = true;
        s_la_config.requested_raw_mask =
            value & HB_LA_DEFAULT_CHANNEL_MASK;
        return hbprobe_la_apply_config();
    case 12:
        if (value > HBPROBE_LA_SYNTH_MAX) {
            return ESP_ERR_INVALID_ARG;
        }
        s_synthetic_mode = value;
        return ESP_OK;
    case 13:
        s_la_config.profile_enabled = value != 0U;
        return ESP_OK;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

static esp_err_t hbprobe_la_set_clock(uint32_t mode, uint32_t gpio,
                                      uint32_t sample_edge)
{
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (mode == HB_LA_RX_CLOCK_INTERNAL) {
#if HB_LA_PINMAP_WINDOWS
        return ESP_ERR_NOT_SUPPORTED;
#else
        s_la_config.rx_clock_mode = HB_LA_RX_CLOCK_INTERNAL;
        s_la_config.rx_clk_gpio = HB_LA_DEFAULT_RX_CLK_IN_GPIO;
        s_la_config.rx_sample_edge = HB_LA_RX_SAMPLE_EDGE_POS;
        return ESP_OK;
#endif
    }
    if (mode != HB_LA_RX_CLOCK_EXTERNAL ||
        gpio > 54U ||
        (sample_edge != HB_LA_RX_SAMPLE_EDGE_NEG &&
         sample_edge != HB_LA_RX_SAMPLE_EDGE_POS)) {
        return ESP_ERR_INVALID_ARG;
    }
    s_la_config.rx_clock_mode = HB_LA_RX_CLOCK_EXTERNAL;
    s_la_config.rx_clk_gpio = gpio;
    s_la_config.rx_sample_edge = sample_edge;
    return ESP_OK;
}

static void hbprobe_la_get_status(hbprobe_la_status_t *status)
{
    hb_la_input_stats_t input = { 0 };
    hbprobe_la_prle_bench_info_t info = { 0 };
    hbprobe_la_get_input_stats(&input);
    hb_la_encoder_get_info(&info, &input);

    memset(status, 0, sizeof(*status));
    status->magic = HBPROBE_LA_STATUS_MAGIC;
    status->version = HB_LA_VERSION;
    status->state = s_active ? 1U : 0U;
    status->sample_rate_hz = s_la_config.sample_rate_hz;
    status->channel_mask = s_la_config.valid_logical_mask;
    status->raw_block_size = HB_LA_RAW_BLOCK_BYTES;
    status->comp_block_size = HB_LA_PRLE_PSRAM_BLOCK_BYTES;
    status->comp_block_count = info.psram_block_count;
    status->raw_bytes = info.bytes_observed;
    status->compressed_bytes = info.bytes_written;
    status->frames = info.frame_count;
    status->rx_overflow = info.raw_overflow;
    status->comp_overflow = info.encode_overflow;
    status->active = s_active ? 1U : 0U;
    status->usb_open = s_usb_open ? 1U : 0U;
    status->last_error = s_last_error ? s_last_error : info.last_error;
    status->la_start_result = s_start_result;
    status->psram_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    status->psram_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    status->internal_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    status->internal_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    status->partial_callback_count = input.partial_callback_count;
    status->partial_min_bytes = input.partial_min_bytes;
    status->partial_avg_bytes = input.partial_callback_count ?
        (uint32_t)(input.partial_total_bytes / input.partial_callback_count) : 0U;
    status->partial_max_bytes = input.partial_max_bytes;
    status->raw_bytes_per_sec = info.observed_bytes_per_sec;
    status->partial_bytes_per_sec = info.observed_bytes_per_sec;
    status->raw_ring_high_watermark = input.raw_queue_high_watermark;
    status->encode_avg_us = info.encode_avg_us;
    status->encode_max_us = info.encode_max_us;
    status->compression_ratio_x1000 = info.compression_ratio_x1000;
    status->capture_elapsed_us = info.capture_elapsed_us;
    status->bench_mode = HB_LA_PRLE_BENCH_MODE_PARLIO_RLE_PSRAM;
    status->raw_mem_direct_mode = HB_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK;
    status->word_rle_frame_count = info.rle_frame_count;
    status->word_rle_last_rle_mask = info.last_rle_mask;
    status->word_rle_last_raw_mask = info.last_raw_mask;
}

esp_err_t hbprobe_la_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(hb_la_encoder_init(), TAG, "init LA encoder failed");
    ESP_RETURN_ON_ERROR(hb_la_input_init(), TAG, "init LA input failed");
    ESP_RETURN_ON_ERROR(hbprobe_la_apply_config(), TAG,
                        "config LA product path failed");
#if HB_LA_PINMAP_WINDOWS
    hb_la_prepare_rx_pins(HB_LA_CHANNEL_COUNT, HB_LA_RX_CLK_IN_GPIO);
#endif
    s_initialized = true;
    return ESP_OK;
}

bool hbprobe_la_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *request)
{
    if (stage != CONTROL_STAGE_SETUP ||
        request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) {
        return false;
    }

    switch (request->bRequest) {
    case HBPROBE_REQ_LA_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_start(sample_rate_hz);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_PRLE_BENCH_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_synthetic_start(sample_rate_hz);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_STOP:
    case HBPROBE_REQ_LA_PRLE_BENCH_STOP:
        (void)hbprobe_la_stop();
        return tud_control_status(rhport, request);
    case HBPROBE_REQ_LA_RESET:
        (void)hbprobe_la_stop();
        hb_la_parlio_raw_debug_stop();
        hb_la_bs_verify_stop();
        hb_la_bss_standalone_debug_stop();
        hb_la_input_release();
        hb_la_encoder_release_capture();
        heap_caps_free(s_synthetic_raw);
        s_synthetic_raw = NULL;
        s_synthetic_raw_mode = UINT32_MAX;
        s_synthetic_active = false;
        memset(&s_synthetic_stats, 0, sizeof(s_synthetic_stats));
        return tud_control_status(rhport, request);
    case HBPROBE_REQ_LA_STATUS: {
        static hbprobe_la_status_t status;
        hbprobe_la_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_debug_capture_start(sample_rate_hz);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_CLEAR:
        if (s_active) {
            (void)hbprobe_la_stop();
        }
        return tud_control_status(rhport, request);
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_INFO: {
        static hbprobe_la_debug_capture_info_t info;
        hb_la_input_get_debug_capture_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_READ: {
        if (s_active) {
            return false;
        }
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_read_bounce)) {
            length = sizeof(s_read_bounce);
        }
        length = hb_la_input_read_debug_capture(offset, s_read_bounce, length);
        return tud_control_xfer(rhport, request, s_read_bounce, (uint16_t)length);
    }
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hbprobe_la_submit_debug_config(selector, value);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_submit_debug_start(sample_rate_hz);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_CLEAR:
        if (s_active) {
            (void)hbprobe_la_stop();
        }
        return tud_control_status(rhport, request);
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_INFO: {
        static hbprobe_la_submit_debug_info_t info;
        hb_la_input_get_submit_debug_info(&info);
        info.last_error = s_last_error;
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_READ: {
        if (s_active) {
            return false;
        }
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_read_bounce)) {
            length = sizeof(s_read_bounce);
        }
        length = hb_la_input_read_submit_debug_capture(offset, s_read_bounce,
                                                       length);
        return tud_control_xfer(rhport, request, s_read_bounce,
                                (uint16_t)length);
    }
    case HBPROBE_REQ_LA_PRLE_BENCH_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hbprobe_la_prle_config(selector, value);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_RAW_MEM_SET_CLOCK: {
        uint32_t mode = request->wValue & 0x3U;
        uint32_t sample_edge = (request->wValue >> 2) & 0x1U;
        uint32_t gpio = request->wIndex;
        esp_err_t ret = hbprobe_la_set_clock(mode, gpio, sample_edge);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hb_la_parlio_raw_debug_config(selector, value);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_START: {
        if (s_active) {
            (void)hbprobe_la_stop();
        }
        hb_la_bs_verify_stop();
        hb_la_bss_standalone_debug_stop();
        hb_la_input_release();
        hb_la_encoder_release_capture();
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) |
                                  request->wIndex;
        esp_err_t ret = hb_la_parlio_raw_debug_start(sample_rate_hz);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_INFO: {
        static hbprobe_la_parlio_raw_debug_info_t info;
        hb_la_parlio_raw_debug_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_READ: {
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_read_bounce)) {
            length = sizeof(s_read_bounce);
        }
        length = hb_la_parlio_raw_debug_read(offset, s_read_bounce, length);
        return tud_control_xfer(rhport, request, s_read_bounce, (uint16_t)length);
    }
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_CLEAR:
        hb_la_parlio_raw_debug_stop();
        return tud_control_status(rhport, request);
    case HBPROBE_REQ_LA_BS_VERIFY_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hb_la_bs_verify_config(selector, value);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_BS_VERIFY_START: {
        if (s_active) {
            (void)hbprobe_la_stop();
        }
        hb_la_parlio_raw_debug_stop();
        hb_la_bss_standalone_debug_stop();
        hb_la_input_release();
        hb_la_encoder_release_capture();
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) |
                                  request->wIndex;
        esp_err_t ret = hb_la_bs_verify_start(sample_rate_hz);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_BS_VERIFY_INFO: {
        static hbprobe_la_bs_verify_info_t info;
        hb_la_bs_verify_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }
    case HBPROBE_REQ_LA_BS_VERIFY_READ: {
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_read_bounce)) {
            length = sizeof(s_read_bounce);
        }
        length = hb_la_bs_verify_read(offset, s_read_bounce, length);
        return tud_control_xfer(rhport, request, s_read_bounce, (uint16_t)length);
    }
    case HBPROBE_REQ_LA_BS_VERIFY_CLEAR:
        hb_la_bs_verify_stop();
        return tud_control_status(rhport, request);
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hb_la_bss_standalone_debug_config(selector, value);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_START: {
        if (s_active) {
            (void)hbprobe_la_stop();
        }
        hb_la_parlio_raw_debug_stop();
        hb_la_bs_verify_stop();
        hb_la_input_release();
        hb_la_encoder_release_capture();
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) |
                                  request->wIndex;
        esp_err_t ret = hb_la_bss_standalone_debug_start(sample_rate_hz);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_INFO: {
        static hbprobe_la_bs_standalone_debug_info_t info;
        hb_la_bss_standalone_debug_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_READ: {
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_read_bounce)) {
            length = sizeof(s_read_bounce);
        }
        length = hb_la_bss_standalone_debug_read(offset, s_read_bounce,
                                                 length);
        return tud_control_xfer(rhport, request, s_read_bounce,
                                (uint16_t)length);
    }
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_CLEAR:
        hb_la_bss_standalone_debug_stop();
        return tud_control_status(rhport, request);
    case HBPROBE_REQ_LA_PRLE_BENCH_STATUS: {
        static hbprobe_la_prle_bench_info_t info;
        hb_la_input_stats_t input = { 0 };
        hbprobe_la_get_input_stats(&input);
        hb_la_encoder_get_info(&info, &input);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }
    case HBPROBE_REQ_LA_PRLE_CHANNEL_MAP: {
        static hbprobe_la_prle_channel_map_t map;
        hbprobe_la_get_channel_map(&map);
        return tud_control_xfer(rhport, request, &map, sizeof(map));
    }
    case HBPROBE_REQ_LA_PRLE_BENCH_READ: {
        if (s_active) {
            return false;
        }
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_read_bounce)) {
            length = sizeof(s_read_bounce);
        }
        length = hb_la_encoder_read_psram(offset, s_read_bounce, length);
        return tud_control_xfer(rhport, request, s_read_bounce, (uint16_t)length);
    }
    case HBPROBE_REQ_LA_PRLE_STREAM_START: {
        uint32_t ep_count = request->wValue & 0x0003U;
        esp_err_t ret = hb_la_encoder_usb_stream_start(ep_count);
        s_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_PRLE_STREAM_STOP:
        hb_la_encoder_usb_stream_stop();
        return tud_control_status(rhport, request);
    default:
        return false;
    }
}

void hbprobe_la_set_usb_open(bool open)
{
    s_usb_open = open;
}

void hbprobe_la_usb_reset(void)
{
    hb_la_encoder_usb_stream_reset();
}

bool hbprobe_la_usb_in_complete(uint8_t ep_addr, uint32_t xferred_bytes)
{
    return hb_la_encoder_usb_in_complete(ep_addr, xferred_bytes);
}

bool hbprobe_la_usb_out_complete(uint8_t ep_addr, uint32_t xferred_bytes)
{
    (void)xferred_bytes;
    return ep_addr == HBPROBE_LA_EP_OUT;
}
