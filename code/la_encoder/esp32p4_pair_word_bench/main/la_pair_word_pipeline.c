#include "la_pair_word_pipeline.h"

#include <string.h>

#include "driver/dedic_gpio.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/dedic_gpio_cpu_ll.h"

#define LA_PAIR_WORD_WORKER0_ENCODE_GPIO 0
#define LA_PAIR_WORD_WORKER0_DMA_GPIO 1
#define LA_PAIR_WORD_WORKER1_ENCODE_GPIO 2
#define LA_PAIR_WORD_WORKER1_DMA_GPIO 3

typedef struct {
    const la_pair_word_pipeline_config_t *config;
    la_pair_word_pipeline_result_t *result;
    QueueHandle_t ready_q;
    SemaphoreHandle_t done_sem;
    volatile esp_err_t status;
} pipeline_ctx_t;

typedef struct {
    uint32_t pair;
} ready_pair_t;

typedef struct {
    dedic_gpio_bundle_handle_t bundle;
    uint32_t encode_mask;
    uint32_t dma_mask;
} pipeline_marker_t;

typedef struct {
    const la_pair_word_pipeline_config_t *config;
    la_pair_word_pipeline_result_t *result;
    SemaphoreHandle_t start_sem;
    SemaphoreHandle_t done_sem;
    uint32_t worker;
    uint32_t core;
    uint8_t *encoded;
    uint32_t encoded_capacity;
    volatile esp_err_t status;
} full_block_worker_ctx_t;

static inline void IRAM_ATTR put_u16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
}

static inline void IRAM_ATTR put_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
    dst[2] = (uint8_t)(value >> 16U);
    dst[3] = (uint8_t)(value >> 24U);
}

static inline void IRAM_ATTR put_u64(uint8_t *dst, uint64_t value)
{
    put_u32(dst, (uint32_t)value);
    put_u32(dst + 4U, (uint32_t)(value >> 32U));
}

static esp_err_t pipeline_marker_init(int encode_gpio,
                                      int dma_gpio,
                                      pipeline_marker_t *marker)
{
    const gpio_num_t encode_gpio_num = (gpio_num_t)encode_gpio;
    const bool has_dma_gpio = dma_gpio >= 0;
    const gpio_num_t dma_gpio_num = (gpio_num_t)dma_gpio;
    const uint64_t pin_bit_mask =
        BIT64(encode_gpio_num) |
        (has_dma_gpio ? BIT64(dma_gpio_num) : 0ULL);
    const gpio_config_t marker_gpio_config = {
        .pin_bit_mask = pin_bit_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const int gpio_array[] = {
        encode_gpio,
        dma_gpio,
    };
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = gpio_array,
        .array_size = has_dma_gpio ? 2 : 1,
        .flags = {
            .out_en = 1,
        },
    };
    uint32_t out_mask = 0U;

    memset(marker, 0, sizeof(*marker));
    ESP_ERROR_CHECK(gpio_reset_pin(encode_gpio_num));
    if (has_dma_gpio) {
        ESP_ERROR_CHECK(gpio_reset_pin(dma_gpio_num));
    }
    ESP_ERROR_CHECK(gpio_config(&marker_gpio_config));
    ESP_ERROR_CHECK(gpio_set_drive_capability(encode_gpio_num,
                                              GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_level(encode_gpio_num, 0));
    if (has_dma_gpio) {
        ESP_ERROR_CHECK(gpio_set_drive_capability(dma_gpio_num,
                                                  GPIO_DRIVE_CAP_3));
        ESP_ERROR_CHECK(gpio_set_level(dma_gpio_num, 0));
    }

    esp_err_t ret = dedic_gpio_new_bundle(&config, &marker->bundle);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = dedic_gpio_get_out_mask(marker->bundle, &out_mask);
    if (ret != ESP_OK || (out_mask & 0x1U) == 0U ||
        (has_dma_gpio && (out_mask & 0x2U) == 0U)) {
        (void)dedic_gpio_del_bundle(marker->bundle);
        marker->bundle = NULL;
        marker->encode_mask = 0U;
        marker->dma_mask = 0U;
        return ret == ESP_OK ? ESP_ERR_INVALID_STATE : ret;
    }
    marker->encode_mask = out_mask & 0x1U;
    marker->dma_mask = has_dma_gpio ? (out_mask & 0x2U) : 0U;
    dedic_gpio_cpu_ll_enable_output(marker->encode_mask | marker->dma_mask);
    dedic_gpio_cpu_ll_write_mask(marker->encode_mask | marker->dma_mask, 0U);
    return ESP_OK;
}

static inline void IRAM_ATTR pipeline_encode_marker_set(
    const pipeline_marker_t *marker)
{
    if (marker->encode_mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(marker->encode_mask,
                                     marker->encode_mask);
    }
}

static inline void IRAM_ATTR pipeline_encode_marker_clear(
    const pipeline_marker_t *marker)
{
    if (marker->encode_mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(marker->encode_mask, 0U);
    }
}

static void pipeline_marker_release(pipeline_marker_t *marker)
{
    if ((marker->encode_mask | marker->dma_mask) != 0U) {
        dedic_gpio_cpu_ll_write_mask(marker->encode_mask | marker->dma_mask,
                                     0U);
    }
    if (marker->bundle != NULL) {
        (void)dedic_gpio_del_bundle(marker->bundle);
        marker->bundle = NULL;
        marker->encode_mask = 0U;
        marker->dma_mask = 0U;
    }
}

static int pipeline_worker_encode_gpio(uint32_t worker)
{
    return worker == 0U ? LA_PAIR_WORD_WORKER0_ENCODE_GPIO :
                          LA_PAIR_WORD_WORKER1_ENCODE_GPIO;
}

static int pipeline_worker_dma_gpio(uint32_t worker)
{
    return worker == 0U ? LA_PAIR_WORD_WORKER0_DMA_GPIO :
                          LA_PAIR_WORD_WORKER1_DMA_GPIO;
}

uint64_t IRAM_ATTR la_pair_word_load_strided_from_repack(const uint8_t *p)
{
    return (uint64_t)p[0U] |
           ((uint64_t)p[8U] << 8U) |
           ((uint64_t)p[16U] << 16U) |
           ((uint64_t)p[24U] << 24U) |
           ((uint64_t)p[32U] << 32U) |
           ((uint64_t)p[40U] << 40U) |
           ((uint64_t)p[48U] << 48U) |
           ((uint64_t)p[56U] << 56U);
}

uint64_t IRAM_ATTR la_pair_word_load_contiguous(const uint8_t *p)
{
    return (uint64_t)p[0U] |
           ((uint64_t)p[1U] << 8U) |
           ((uint64_t)p[2U] << 16U) |
           ((uint64_t)p[3U] << 24U) |
           ((uint64_t)p[4U] << 32U) |
           ((uint64_t)p[5U] << 40U) |
           ((uint64_t)p[6U] << 48U) |
           ((uint64_t)p[7U] << 56U);
}

static inline uint32_t transpose_target(uint32_t index,
                                        uint32_t group_count,
                                        uint32_t pair_count)
{
    const uint32_t group = index / pair_count;
    const uint32_t pair = index - group * pair_count;
    return pair * group_count + group;
}

void IRAM_ATTR la_pair_word_reorder_inplace(uint8_t *raw_repack,
                                            const la_pair_word_shape_t *shape)
{
    const uint32_t total = shape->group_count * shape->pair_count;

    for (uint32_t start = 0; start < total; start++) {
        uint32_t next = transpose_target(start, shape->group_count,
                                         shape->pair_count);
        if (next == start) {
            continue;
        }

        bool is_cycle_min = true;
        while (next != start) {
            if (next < start) {
                is_cycle_min = false;
                break;
            }
            next = transpose_target(next, shape->group_count,
                                    shape->pair_count);
        }
        if (!is_cycle_min) {
            continue;
        }

        uint8_t tmp = raw_repack[start];
        uint32_t current = start;
        for (;;) {
            next = transpose_target(current, shape->group_count,
                                    shape->pair_count);
            if (next == start) {
                raw_repack[start] = tmp;
                break;
            }
            const uint8_t next_value = raw_repack[next];
            raw_repack[next] = tmp;
            tmp = next_value;
            current = next;
        }
    }
}

static inline void signal_written_pair_byte(pipeline_ctx_t *ctx,
                                            uint32_t *pair_counts,
                                            uint32_t index)
{
    const uint32_t pair = index / ctx->config->shape.group_count;
    pair_counts[pair]++;
    if (pair_counts[pair] == ctx->config->shape.group_count) {
        ready_pair_t ready = {.pair = pair};
        if (xQueueSend(ctx->ready_q, &ready, portMAX_DELAY) != pdTRUE) {
            ctx->status = ESP_FAIL;
        }
    }
}

static void IRAM_ATTR la_pair_word_reorder_inplace_signal_ready(
    pipeline_ctx_t *ctx)
{
    uint32_t pair_counts[LA_PAIR_COUNT_16CH] = {0};
    const la_pair_word_shape_t *shape = &ctx->config->shape;
    uint8_t *raw_repack = ctx->config->raw_repack_inplace;
    const uint32_t total = shape->group_count * shape->pair_count;

    for (uint32_t start = 0; start < total; start++) {
        uint32_t next = transpose_target(start, shape->group_count,
                                         shape->pair_count);
        if (next == start) {
            signal_written_pair_byte(ctx, pair_counts, start);
            continue;
        }

        bool is_cycle_min = true;
        while (next != start) {
            if (next < start) {
                is_cycle_min = false;
                break;
            }
            next = transpose_target(next, shape->group_count,
                                    shape->pair_count);
        }
        if (!is_cycle_min) {
            continue;
        }

        uint8_t tmp = raw_repack[start];
        uint32_t current = start;
        for (;;) {
            next = transpose_target(current, shape->group_count,
                                    shape->pair_count);
            if (next == start) {
                raw_repack[start] = tmp;
                signal_written_pair_byte(ctx, pair_counts, start);
                break;
            }
            const uint8_t next_value = raw_repack[next];
            raw_repack[next] = tmp;
            signal_written_pair_byte(ctx, pair_counts, next);
            tmp = next_value;
            current = next;
        }
    }
}

bool IRAM_ATTR la_pair_word_encode_token_mixed_contiguous(
    const uint8_t *pair_major_words,
    uint32_t word_count,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    la_pair_word_encode_stats_t *stats)
{
    uint32_t offset = 0U;
    uint32_t word = 0U;
    la_pair_word_encode_stats_t local = {0};

    if (encoded_len == NULL || pair_major_words == NULL || dst == NULL ||
        word_count == 0U) {
        return false;
    }

    while (word < word_count) {
        const uint8_t *current_p = pair_major_words + word * LA_PAIR_WORD_BYTES;
        const uint64_t current = la_pair_word_load_contiguous(current_p);
        uint32_t run = 1U;

        while (word + run < word_count &&
               run < LA_PAIR_WORD_TOKEN_LEN_MASK) {
            const uint8_t *next_p =
                pair_major_words + (word + run) * LA_PAIR_WORD_BYTES;
            if (la_pair_word_load_contiguous(next_p) != current) {
                break;
            }
            run++;
        }

        if (run >= 2U) {
            if (offset + 10U > capacity) {
                return false;
            }
            put_u16(dst + offset, (uint16_t)(LA_PAIR_WORD_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u64(dst + offset, current);
            offset += LA_PAIR_WORD_BYTES;
            local.token_count++;
            local.run_token_count++;
            local.run_word_count += run;
            word += run;
            continue;
        }

        const uint32_t header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        local.token_count++;
        local.raw_token_count++;

        while (word < word_count && raw_len < LA_PAIR_WORD_TOKEN_LEN_MASK) {
            if (word + 1U < word_count) {
                const uint64_t a = la_pair_word_load_contiguous(
                    pair_major_words + word * LA_PAIR_WORD_BYTES);
                const uint64_t b = la_pair_word_load_contiguous(
                    pair_major_words + (word + 1U) * LA_PAIR_WORD_BYTES);
                if (a == b) {
                    break;
                }
            }
            if (offset + LA_PAIR_WORD_BYTES > capacity) {
                return false;
            }
            put_u64(dst + offset,
                    la_pair_word_load_contiguous(
                        pair_major_words + word * LA_PAIR_WORD_BYTES));
            offset += LA_PAIR_WORD_BYTES;
            raw_len++;
            word++;
        }
        put_u16(dst + header, (uint16_t)raw_len);
        local.raw_word_count += raw_len;
    }

    *encoded_len = offset;
    if (stats != NULL) {
        *stats = local;
    }
    return offset != 0U;
}

static bool IRAM_ATTR encode_pair_token_mixed_strided(
    const uint8_t *raw_repack,
    uint32_t pair,
    uint32_t word_count,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    la_pair_word_encode_stats_t *stats)
{
    uint32_t offset = 0U;
    uint32_t word = 0U;
    const uint8_t *base = raw_repack + pair;
    la_pair_word_encode_stats_t local = {0};

    if (encoded_len == NULL || raw_repack == NULL || dst == NULL ||
        word_count == 0U) {
        return false;
    }

    while (word < word_count) {
        const uint64_t current =
            la_pair_word_load_strided_from_repack(base + word * 64U);
        uint32_t run = 1U;

        while (word + run < word_count &&
               run < LA_PAIR_WORD_TOKEN_LEN_MASK) {
            const uint64_t next = la_pair_word_load_strided_from_repack(
                base + (word + run) * 64U);
            if (next != current) {
                break;
            }
            run++;
        }

        if (run >= 2U) {
            if (offset + 10U > capacity) {
                return false;
            }
            put_u16(dst + offset, (uint16_t)(LA_PAIR_WORD_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u64(dst + offset, current);
            offset += LA_PAIR_WORD_BYTES;
            local.token_count++;
            local.run_token_count++;
            local.run_word_count += run;
            word += run;
            continue;
        }

        const uint32_t header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        local.token_count++;
        local.raw_token_count++;

        while (word < word_count && raw_len < LA_PAIR_WORD_TOKEN_LEN_MASK) {
            const uint64_t value =
                la_pair_word_load_strided_from_repack(base + word * 64U);
            if (word + 1U < word_count) {
                const uint64_t next = la_pair_word_load_strided_from_repack(
                    base + (word + 1U) * 64U);
                if (next == value) {
                    break;
                }
            }
            if (offset + LA_PAIR_WORD_BYTES > capacity) {
                return false;
            }
            put_u64(dst + offset, value);
            offset += LA_PAIR_WORD_BYTES;
            raw_len++;
            word++;
        }
        put_u16(dst + header, (uint16_t)raw_len);
        local.raw_word_count += raw_len;
    }

    *encoded_len = offset;
    if (stats != NULL) {
        *stats = local;
    }
    return offset != 0U;
}

static void reorder_task_main(void *arg)
{
    pipeline_ctx_t *ctx = (pipeline_ctx_t *)arg;
    pipeline_marker_t marker = {0};
    (void)pipeline_marker_init(LA_PAIR_WORD_WORKER0_ENCODE_GPIO, -1, &marker);
    const int64_t start = esp_timer_get_time();
    pipeline_encode_marker_set(&marker);
    la_pair_word_reorder_inplace_signal_ready(ctx);
    pipeline_encode_marker_clear(&marker);
    ctx->result->reorder_us = (uint64_t)(esp_timer_get_time() - start);
    ready_pair_t done = {.pair = UINT32_MAX};
    (void)xQueueSend(ctx->ready_q, &done, portMAX_DELAY);
    pipeline_marker_release(&marker);
    vTaskDelete(NULL);
}

static void encoder_task_main(void *arg)
{
    pipeline_ctx_t *ctx = (pipeline_ctx_t *)arg;
    pipeline_marker_t marker = {0};
    uint32_t offset = 0U;
    ready_pair_t ready;
    bool marker_active = false;

    (void)pipeline_marker_init(LA_PAIR_WORD_WORKER1_ENCODE_GPIO, -1, &marker);

    const int64_t start = esp_timer_get_time();
    while (xQueueReceive(ctx->ready_q, &ready, portMAX_DELAY) == pdTRUE) {
        if (ready.pair == UINT32_MAX) {
            break;
        }
        if (!marker_active) {
            pipeline_encode_marker_set(&marker);
            marker_active = true;
        }
        uint32_t encoded_len = 0U;
        la_pair_word_encode_stats_t stats = {0};
        const uint8_t *pair_words =
            ctx->config->raw_repack_inplace +
            ready.pair * ctx->config->shape.group_count;
        if (!la_pair_word_encode_token_mixed_contiguous(
                pair_words, ctx->config->shape.word_count,
                ctx->config->encoded + offset,
                ctx->config->encoded_capacity - offset,
                &encoded_len, &stats)) {
            ctx->status = ESP_ERR_INVALID_SIZE;
            break;
        }

        offset += encoded_len;
        ctx->result->pair_mask |= (1UL << ready.pair);
        ctx->result->stats.token_count += stats.token_count;
        ctx->result->stats.raw_token_count += stats.raw_token_count;
        ctx->result->stats.run_token_count += stats.run_token_count;
        ctx->result->stats.raw_word_count += stats.raw_word_count;
        ctx->result->stats.run_word_count += stats.run_word_count;
    }
    pipeline_encode_marker_clear(&marker);
    ctx->result->encoded_len = offset;
    ctx->result->encode_us = (uint64_t)(esp_timer_get_time() - start);
    xSemaphoreGive(ctx->done_sem);
    pipeline_marker_release(&marker);
    vTaskDelete(NULL);
}

esp_err_t la_pair_word_pipeline_run_dual_core(
    const la_pair_word_pipeline_config_t *config,
    la_pair_word_pipeline_result_t *result)
{
    if (config == NULL || result == NULL ||
        config->raw_repack_inplace == NULL || config->encoded == NULL ||
        config->shape.pair_count == 0U || config->shape.group_count == 0U ||
        config->shape.word_count == 0U ||
        config->shape.pair_count > LA_PAIR_COUNT_16CH) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));

    pipeline_ctx_t ctx = {
        .config = config,
        .result = result,
        .status = ESP_OK,
    };
    ctx.ready_q = xQueueCreate(config->shape.pair_count + 1U,
                               sizeof(ready_pair_t));
    ctx.done_sem = xSemaphoreCreateBinary();
    if (ctx.ready_q == NULL || ctx.done_sem == NULL) {
        if (ctx.ready_q != NULL) {
            vQueueDelete(ctx.ready_q);
        }
        if (ctx.done_sem != NULL) {
            vSemaphoreDelete(ctx.done_sem);
        }
        return ESP_ERR_NO_MEM;
    }

    const int64_t start = esp_timer_get_time();
    BaseType_t ok = xTaskCreatePinnedToCore(
        reorder_task_main, "la_pw_reorder", config->loader_stack_words,
        &ctx, config->loader_priority, NULL, config->loader_core);
    if (ok != pdPASS) {
        vSemaphoreDelete(ctx.done_sem);
        vQueueDelete(ctx.ready_q);
        return ESP_ERR_NO_MEM;
    }

    ok = xTaskCreatePinnedToCore(
        encoder_task_main, "la_pw_encode", config->encoder_stack_words,
        &ctx, config->encoder_priority, NULL, config->encoder_core);
    if (ok != pdPASS) {
        vSemaphoreDelete(ctx.done_sem);
        vQueueDelete(ctx.ready_q);
        return ESP_ERR_NO_MEM;
    }

    if (xSemaphoreTake(ctx.done_sem, portMAX_DELAY) != pdTRUE) {
        ctx.status = ESP_FAIL;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);

    vSemaphoreDelete(ctx.done_sem);
    vQueueDelete(ctx.ready_q);
    return ctx.status;
}

esp_err_t la_pair_word_pipeline_run_strided_encode(
    const la_pair_word_pipeline_config_t *config,
    la_pair_word_pipeline_result_t *result)
{
    if (config == NULL || result == NULL ||
        config->raw_repack_inplace == NULL || config->encoded == NULL ||
        config->shape.pair_count == 0U || config->shape.word_count == 0U ||
        config->shape.pair_count > LA_PAIR_COUNT_16CH) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    pipeline_marker_t marker = {0};
    (void)pipeline_marker_init(LA_PAIR_WORD_WORKER0_ENCODE_GPIO, -1, &marker);

    uint32_t offset = 0U;
    const int64_t start = esp_timer_get_time();
    pipeline_encode_marker_set(&marker);
    for (uint32_t pair = 0; pair < config->shape.pair_count; pair++) {
        uint32_t encoded_len = 0U;
        la_pair_word_encode_stats_t stats = {0};
        if (!encode_pair_token_mixed_strided(
                config->raw_repack_inplace, pair, config->shape.word_count,
                config->encoded + offset,
                config->encoded_capacity - offset,
                &encoded_len, &stats)) {
            pipeline_encode_marker_clear(&marker);
            pipeline_marker_release(&marker);
            return ESP_ERR_INVALID_SIZE;
        }
        offset += encoded_len;
        result->pair_mask |= (1UL << pair);
        result->stats.token_count += stats.token_count;
        result->stats.raw_token_count += stats.raw_token_count;
        result->stats.run_token_count += stats.run_token_count;
        result->stats.raw_word_count += stats.raw_word_count;
        result->stats.run_word_count += stats.run_word_count;
    }
    pipeline_encode_marker_clear(&marker);
    result->encode_us = (uint64_t)(esp_timer_get_time() - start);
    result->total_us = result->encode_us;
    result->encoded_len = offset;
    pipeline_marker_release(&marker);
    return ESP_OK;
}

static esp_err_t run_full_block_strided_encode(
    const la_pair_word_pipeline_config_t *config,
    uint8_t *encoded,
    uint32_t encoded_capacity,
    la_pair_word_pipeline_result_t *result,
    uint32_t marker_worker)
{
    memset(result, 0, sizeof(*result));
    pipeline_marker_t marker = {0};
    (void)pipeline_marker_init(pipeline_worker_encode_gpio(marker_worker),
                               pipeline_worker_dma_gpio(marker_worker),
                               &marker);

    uint32_t offset = 0U;
    const int64_t start = esp_timer_get_time();
    pipeline_encode_marker_set(&marker);
    for (uint32_t pair = 0; pair < config->shape.pair_count; pair++) {
        uint32_t encoded_len = 0U;
        la_pair_word_encode_stats_t stats = {0};
        if (!encode_pair_token_mixed_strided(
                config->raw_repack_inplace, pair, config->shape.word_count,
                encoded + offset, encoded_capacity - offset,
                &encoded_len, &stats)) {
            pipeline_encode_marker_clear(&marker);
            pipeline_marker_release(&marker);
            return ESP_ERR_INVALID_SIZE;
        }
        offset += encoded_len;
        result->pair_mask |= (1UL << pair);
        result->stats.token_count += stats.token_count;
        result->stats.raw_token_count += stats.raw_token_count;
        result->stats.run_token_count += stats.run_token_count;
        result->stats.raw_word_count += stats.raw_word_count;
        result->stats.run_word_count += stats.run_word_count;
    }
    pipeline_encode_marker_clear(&marker);
    result->encode_us = (uint64_t)(esp_timer_get_time() - start);
    result->total_us = result->encode_us;
    result->encoded_len = offset;
    pipeline_marker_release(&marker);
    return ESP_OK;
}

static void full_block_worker_main(void *arg)
{
    full_block_worker_ctx_t *ctx = (full_block_worker_ctx_t *)arg;
    if (xSemaphoreTake(ctx->start_sem, portMAX_DELAY) != pdTRUE) {
        ctx->status = ESP_FAIL;
        xSemaphoreGive(ctx->done_sem);
        vTaskDelete(NULL);
    }

    ctx->status = run_full_block_strided_encode(
        ctx->config, ctx->encoded, ctx->encoded_capacity,
        ctx->result, ctx->worker);
    xSemaphoreGive(ctx->done_sem);
    vTaskDelete(NULL);
}

esp_err_t la_pair_word_pipeline_run_two_full_blocks(
    const la_pair_word_pipeline_config_t *config,
    la_pair_word_pipeline_result_t results[2])
{
    if (config == NULL || results == NULL ||
        config->raw_repack_inplace == NULL || config->encoded == NULL ||
        config->shape.pair_count == 0U || config->shape.word_count == 0U ||
        config->shape.pair_count > LA_PAIR_COUNT_16CH ||
        config->encoded_capacity < 2U) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t per_worker_capacity = config->encoded_capacity / 2U;
    if (per_worker_capacity == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(results, 0, sizeof(results[0]) * 2U);
    SemaphoreHandle_t start_sem = xSemaphoreCreateCounting(2, 0);
    SemaphoreHandle_t done_sem = xSemaphoreCreateCounting(2, 0);
    if (start_sem == NULL || done_sem == NULL) {
        if (start_sem != NULL) {
            vSemaphoreDelete(start_sem);
        }
        if (done_sem != NULL) {
            vSemaphoreDelete(done_sem);
        }
        return ESP_ERR_NO_MEM;
    }

    full_block_worker_ctx_t ctx[2] = {
        {
            .config = config,
            .result = &results[0],
            .start_sem = start_sem,
            .done_sem = done_sem,
            .worker = 0,
            .core = config->loader_core,
            .encoded = config->encoded,
            .encoded_capacity = per_worker_capacity,
            .status = ESP_OK,
        },
        {
            .config = config,
            .result = &results[1],
            .start_sem = start_sem,
            .done_sem = done_sem,
            .worker = 1,
            .core = config->encoder_core,
            .encoded = config->encoded + per_worker_capacity,
            .encoded_capacity = per_worker_capacity,
            .status = ESP_OK,
        },
    };

    BaseType_t ok0 = xTaskCreatePinnedToCore(
        full_block_worker_main, "la_blk0", config->loader_stack_words,
        &ctx[0], config->loader_priority, NULL, ctx[0].core);
    BaseType_t ok1 = xTaskCreatePinnedToCore(
        full_block_worker_main, "la_blk1", config->encoder_stack_words,
        &ctx[1], config->encoder_priority, NULL, ctx[1].core);
    if (ok0 != pdPASS || ok1 != pdPASS) {
        vSemaphoreDelete(done_sem);
        vSemaphoreDelete(start_sem);
        return ESP_ERR_NO_MEM;
    }

    const int64_t start = esp_timer_get_time();
    xSemaphoreGive(start_sem);
    xSemaphoreGive(start_sem);
    if (xSemaphoreTake(done_sem, portMAX_DELAY) != pdTRUE ||
        xSemaphoreTake(done_sem, portMAX_DELAY) != pdTRUE) {
        vSemaphoreDelete(done_sem);
        vSemaphoreDelete(start_sem);
        return ESP_FAIL;
    }
    const uint64_t total_us = (uint64_t)(esp_timer_get_time() - start);
    results[0].total_us = total_us;
    results[1].total_us = total_us;

    vSemaphoreDelete(done_sem);
    vSemaphoreDelete(start_sem);
    return ctx[0].status != ESP_OK ? ctx[0].status : ctx[1].status;
}
