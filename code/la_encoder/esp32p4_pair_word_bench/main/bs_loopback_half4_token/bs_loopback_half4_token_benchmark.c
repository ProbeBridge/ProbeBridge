#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "driver/bitscrambler.h"
#include "driver/bitscrambler_loopback.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_private/esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/bitscrambler_peri_select.h"
#include "la_pair_word_pipeline.h"

BITSCRAMBLER_PROGRAM(bs_program_half0_16ch_4s_half4,
                     "bs_half0_16ch_4s_half4");
BITSCRAMBLER_PROGRAM(bs_program_half1_16ch_4s_half4,
                     "bs_half1_16ch_4s_half4");

#define BENCH_HALF4_HALF_COUNT 2U
#define BENCH_HALF4_PAIR_PER_HALF 4U
#define BENCH_HALF4_INPUT_GUARD_BYTES 8U
#define BENCH_HALF4_INPUT_BYTES \
    (BENCH_DMA_BLOCK_BYTES + BENCH_HALF4_INPUT_GUARD_BYTES)
#define BENCH_HALF4_VALID_BYTES (BENCH_GROUP_COUNT * BENCH_HALF4_PAIR_PER_HALF)
#define BENCH_HALF4_SLACK_BYTES BENCH_CACHE_LINE_SIZE
#define BENCH_HALF4_STRIDE_BYTES \
    (BENCH_HALF4_VALID_BYTES + BENCH_HALF4_SLACK_BYTES)
#define BENCH_HALF4_BLOCK_BYTES \
    (BENCH_HALF4_HALF_COUNT * BENCH_HALF4_STRIDE_BYTES)
#define BENCH_HALF4_WORD_BYTES \
    (BENCH_WORD_GROUPS * BENCH_HALF4_PAIR_PER_HALF)

typedef struct {
    uint32_t buf;
    uint32_t block;
    uint32_t frame;
} half4_queue_item_t;

typedef struct {
    bitscrambler_handle_t bs;
    uint8_t *sample_major_blocks;
    uint32_t input_block_count;
    uint8_t *buffers[2];
    QueueHandle_t free_q;
    QueueHandle_t ready_q;
    SemaphoreHandle_t start_sem;
    SemaphoreHandle_t done_sem;
    const bench_pipeline_markers_t *markers;
    uint64_t program_us;
    uint64_t run_us;
    uint32_t frames;
    uint32_t last_buf;
    uint32_t last_block;
    size_t last_bytes_written[2];
    volatile esp_err_t status;
} half4_producer_ctx_t;

typedef struct {
    QueueHandle_t free_q;
    QueueHandle_t ready_q;
    SemaphoreHandle_t start_sem;
    SemaphoreHandle_t done_sem;
    uint8_t *buffers[2];
    uint8_t *stage;
    uint32_t stage_capacity;
    const bench_pipeline_markers_t *markers;
    uint64_t encode_us;
    uint64_t bytes_written;
    uint32_t frames;
    uint32_t last_block;
    uint32_t last_encoded_len;
    la_pair_word_encode_stats_t stats;
    volatile esp_err_t status;
} half4_token_consumer_ctx_t;

static uint32_t xorshift32_local(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static inline void IRAM_ATTR put_u16_le(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
}

static inline void IRAM_ATTR put_u32_le(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
    dst[2] = (uint8_t)(value >> 16U);
    dst[3] = (uint8_t)(value >> 24U);
}

static inline void IRAM_ATTR put_u64_le(uint8_t *dst, uint64_t value)
{
    put_u32_le(dst, (uint32_t)value);
    put_u32_le(dst + 4U, (uint32_t)(value >> 32U));
}

static inline uint16_t IRAM_ATTR rd_u16_le(const uint8_t *src)
{
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8U);
}

static void fill_sample_major_counter16(uint8_t *dst, uint32_t sample_base)
{
    for (uint32_t sample = 0; sample < BENCH_SAMPLE_COUNT; sample++) {
        put_u16_le(dst + sample * 2U, (uint16_t)(sample_base + sample));
    }
}

static void fill_sample_major_random16(uint8_t *dst, uint32_t seed)
{
    uint32_t state = seed != 0U ? seed : 1U;
    for (uint32_t sample = 0; sample < BENCH_SAMPLE_COUNT; sample++) {
        put_u16_le(dst + sample * 2U,
                   (uint16_t)xorshift32_local(&state));
    }
}

static uint8_t pack_pair_byte_from_samples(const uint16_t sample_words[4],
                                           uint32_t pair)
{
    const uint32_t ch0 = pair * 2U;
    const uint32_t ch1 = ch0 + 1U;
    uint8_t value = 0U;

    for (uint32_t sample = 0; sample < 4U; sample++) {
        value |= (uint8_t)(((sample_words[sample] >> ch0) & 1U) << sample);
        value |= (uint8_t)(((sample_words[sample] >> ch1) & 1U)
                           << (4U + sample));
    }
    return value;
}

static void fill_half4_expected_from_sample_major(uint8_t *dst,
                                                  const uint8_t *sample)
{
    memset(dst, 0xCD, BENCH_HALF4_BLOCK_BYTES);
    for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
        uint16_t sample_words[4];
        for (uint32_t s = 0; s < 4U; s++) {
            const uint32_t sample_index = group * 4U + s;
            sample_words[s] = rd_u16_le(sample + sample_index * 2U);
        }

        uint8_t *half0 = dst + group * BENCH_HALF4_PAIR_PER_HALF;
        uint8_t *half1 = dst + BENCH_HALF4_STRIDE_BYTES +
                         group * BENCH_HALF4_PAIR_PER_HALF;
        for (uint32_t pair = 0; pair < BENCH_HALF4_PAIR_PER_HALF; pair++) {
            half0[pair] = pack_pair_byte_from_samples(sample_words, pair);
            half1[pair] =
                pack_pair_byte_from_samples(sample_words,
                                            pair + BENCH_HALF4_PAIR_PER_HALF);
        }
    }
}

static bool verify_half4_valid_bytes(const uint8_t *actual,
                                     const uint8_t *expected,
                                     uint32_t *bad_half,
                                     uint32_t *bad_group,
                                     uint32_t *bad_lane,
                                     uint8_t *bad_actual,
                                     uint8_t *bad_expected)
{
    for (uint32_t half = 0; half < BENCH_HALF4_HALF_COUNT; half++) {
        const uint8_t *actual_half =
            actual + half * BENCH_HALF4_STRIDE_BYTES;
        const uint8_t *expected_half =
            expected + half * BENCH_HALF4_STRIDE_BYTES;
        for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
            for (uint32_t lane = 0; lane < BENCH_HALF4_PAIR_PER_HALF; lane++) {
                const uint32_t offset =
                    group * BENCH_HALF4_PAIR_PER_HALF + lane;
                if (actual_half[offset] != expected_half[offset]) {
                    *bad_half = half;
                    *bad_group = group;
                    *bad_lane = lane;
                    *bad_actual = actual_half[offset];
                    *bad_expected = expected_half[offset];
                    return false;
                }
            }
        }
    }
    return true;
}

static inline uint64_t IRAM_ATTR load_half4_pair_word(const uint8_t *half4,
                                                      uint32_t pair,
                                                      uint32_t word)
{
    const uint32_t half = pair / BENCH_HALF4_PAIR_PER_HALF;
    const uint32_t lane = pair - half * BENCH_HALF4_PAIR_PER_HALF;
    const uint8_t *p = half4 + half * BENCH_HALF4_STRIDE_BYTES +
                       word * BENCH_HALF4_WORD_BYTES + lane;

    return (uint64_t)p[0U] |
           ((uint64_t)p[4U] << 8U) |
           ((uint64_t)p[8U] << 16U) |
           ((uint64_t)p[12U] << 24U) |
           ((uint64_t)p[16U] << 32U) |
           ((uint64_t)p[20U] << 40U) |
           ((uint64_t)p[24U] << 48U) |
           ((uint64_t)p[28U] << 56U);
}

static inline uint64_t IRAM_ATTR BENCH_ALWAYS_INLINE
load_half4_pair_word_ptr(const uint8_t *p)
{
    return (uint64_t)p[0U] |
           ((uint64_t)p[4U] << 8U) |
           ((uint64_t)p[8U] << 16U) |
           ((uint64_t)p[12U] << 24U) |
           ((uint64_t)p[16U] << 32U) |
           ((uint64_t)p[20U] << 40U) |
           ((uint64_t)p[24U] << 48U) |
           ((uint64_t)p[28U] << 56U);
}

static inline void add_token_stats(la_pair_word_encode_stats_t *dst,
                                   const la_pair_word_encode_stats_t *src)
{
    dst->token_count += src->token_count;
    dst->raw_token_count += src->raw_token_count;
    dst->run_token_count += src->run_token_count;
    dst->raw_word_count += src->raw_word_count;
    dst->run_word_count += src->run_word_count;
}

static bool IRAM_ATTR encode_half4_pair_token_mixed(
    const uint8_t *__restrict half4,
    uint32_t pair,
    uint8_t *__restrict dst,
    uint32_t capacity,
    uint32_t *offset,
    la_pair_word_encode_stats_t *stats)
{
    uint32_t word = 0U;
    const uint32_t half = pair / BENCH_HALF4_PAIR_PER_HALF;
    const uint32_t lane = pair - half * BENCH_HALF4_PAIR_PER_HALF;
    const uint8_t *pair_base =
        half4 + half * BENCH_HALF4_STRIDE_BYTES + lane;
    la_pair_word_encode_stats_t local = {0};

    while (word < BENCH_WORD_COUNT) {
        const uint8_t *word_p = pair_base + word * BENCH_HALF4_WORD_BYTES;
        uint64_t current = load_half4_pair_word_ptr(word_p);
        uint32_t run = 1U;
        uint64_t lookahead = 0U;
        bool have_lookahead = false;

        const uint8_t *run_p = word_p + BENCH_HALF4_WORD_BYTES;
        while (word + run < BENCH_WORD_COUNT &&
               run < LA_PAIR_WORD_TOKEN_LEN_MASK) {
            const uint64_t next = load_half4_pair_word_ptr(run_p);
            if (next != current) {
                lookahead = next;
                have_lookahead = true;
                break;
            }
            run++;
            run_p += BENCH_HALF4_WORD_BYTES;
        }

        if (run >= 2U) {
            if (*offset + 10U > capacity) {
                return false;
            }
            put_u16_le(dst + *offset,
                       (uint16_t)(LA_PAIR_WORD_TOKEN_RUN_FLAG | run));
            *offset += 2U;
            put_u64_le(dst + *offset, current);
            *offset += LA_PAIR_WORD_BYTES;
            local.token_count++;
            local.run_token_count++;
            local.run_word_count += run;
            word += run;
            continue;
        }

        const uint32_t header = *offset;
        uint32_t raw_len = 0U;
        if (*offset + 2U > capacity) {
            return false;
        }
        *offset += 2U;
        local.token_count++;
        local.raw_token_count++;

        while (word < BENCH_WORD_COUNT &&
               raw_len < LA_PAIR_WORD_TOKEN_LEN_MASK) {
            const uint64_t value = current;
            uint64_t next = 0U;
            bool has_next = false;
            if (word + 1U < BENCH_WORD_COUNT) {
                if (have_lookahead) {
                    next = lookahead;
                    have_lookahead = false;
                } else {
                    next = load_half4_pair_word_ptr(
                        word_p + BENCH_HALF4_WORD_BYTES);
                }
                has_next = true;
                if (next == value) {
                    break;
                }
            }
            if (*offset + LA_PAIR_WORD_BYTES > capacity) {
                return false;
            }
            put_u64_le(dst + *offset, value);
            *offset += LA_PAIR_WORD_BYTES;
            raw_len++;
            word++;
            if (has_next) {
                current = next;
                word_p += BENCH_HALF4_WORD_BYTES;
            }
        }
        put_u16_le(dst + header, (uint16_t)raw_len);
        local.raw_word_count += raw_len;
    }

    add_token_stats(stats, &local);
    return true;
}

static bool IRAM_ATTR encode_half4_token_block(
    const uint8_t *__restrict half4,
    uint8_t *__restrict dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    la_pair_word_encode_stats_t *stats)
{
    uint32_t offset = 0U;
    la_pair_word_encode_stats_t local = {0};

    if (half4 == NULL || dst == NULL || encoded_len == NULL) {
        return false;
    }

    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        if (!encode_half4_pair_token_mixed(half4, pair, dst, capacity,
                                           &offset, &local)) {
            return false;
        }
    }

    *encoded_len = offset;
    if (stats != NULL) {
        *stats = local;
    }
    return offset != 0U;
}

static bool verify_token_stream_against_half4(const uint8_t *encoded,
                                              uint32_t encoded_len,
                                              const uint8_t *expected_half4)
{
    uint32_t offset = 0U;

    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        uint32_t word = 0U;

        while (word < BENCH_WORD_COUNT) {
            if (offset + 2U > encoded_len) {
                printf("token_verify_truncated_header pair=%" PRIu32
                       " word=%" PRIu32 " offset=%" PRIu32
                       " len=%" PRIu32 "\n",
                       pair, word, offset, encoded_len);
                return false;
            }
            const uint16_t header = rd_u16_le(encoded + offset);
            offset += 2U;

            const bool is_run =
                (header & LA_PAIR_WORD_TOKEN_RUN_FLAG) != 0U;
            const uint32_t count = header & LA_PAIR_WORD_TOKEN_LEN_MASK;
            if (count == 0U || word + count > BENCH_WORD_COUNT) {
                printf("token_verify_bad_count pair=%" PRIu32
                       " word=%" PRIu32 " count=%" PRIu32
                       " run=%u\n",
                       pair, word, count, is_run ? 1U : 0U);
                return false;
            }

            if (is_run) {
                if (offset + LA_PAIR_WORD_BYTES > encoded_len) {
                    printf("token_verify_truncated_run pair=%" PRIu32
                           " word=%" PRIu32 " offset=%" PRIu32
                           " len=%" PRIu32 "\n",
                           pair, word, offset, encoded_len);
                    return false;
                }
                const uint64_t value =
                    la_pair_word_load_contiguous(encoded + offset);
                offset += LA_PAIR_WORD_BYTES;
                for (uint32_t i = 0; i < count; i++) {
                    const uint64_t expected =
                        load_half4_pair_word(expected_half4, pair, word + i);
                    if (value != expected) {
                        printf("token_verify_run_mismatch pair=%" PRIu32
                               " word=%" PRIu32
                               " actual=0x%016" PRIx64
                               " expected=0x%016" PRIx64 "\n",
                               pair, word + i, value, expected);
                        return false;
                    }
                }
                word += count;
                continue;
            }

            for (uint32_t i = 0; i < count; i++) {
                if (offset + LA_PAIR_WORD_BYTES > encoded_len) {
                    printf("token_verify_truncated_raw pair=%" PRIu32
                           " word=%" PRIu32 " offset=%" PRIu32
                           " len=%" PRIu32 "\n",
                           pair, word + i, offset, encoded_len);
                    return false;
                }
                const uint64_t value =
                    la_pair_word_load_contiguous(encoded + offset);
                offset += LA_PAIR_WORD_BYTES;
                const uint64_t expected =
                    load_half4_pair_word(expected_half4, pair, word + i);
                if (value != expected) {
                    printf("token_verify_raw_mismatch pair=%" PRIu32
                           " word=%" PRIu32 " actual=0x%016" PRIx64
                           " expected=0x%016" PRIx64 "\n",
                           pair, word + i, value, expected);
                    return false;
                }
            }
            word += count;
        }
    }

    if (offset != encoded_len) {
        printf("token_verify_trailing_bytes offset=%" PRIu32
               " len=%" PRIu32 "\n",
               offset, encoded_len);
        return false;
    }
    return true;
}

static esp_err_t run_half4_repack_block(bitscrambler_handle_t bs,
                                        const uint8_t *input,
                                        uint8_t *half4,
                                        uint64_t *program_us,
                                        uint64_t *run_us,
                                        size_t bytes_written[2])
{
    const uint8_t *programs[2] = {
        bs_program_half0_16ch_4s_half4,
        bs_program_half1_16ch_4s_half4,
    };

    for (uint32_t half = 0; half < BENCH_HALF4_HALF_COUNT; half++) {
        uint8_t *out = half4 + half * BENCH_HALF4_STRIDE_BYTES;
        int64_t start = esp_timer_get_time();
        esp_err_t ret = bitscrambler_load_program(bs, programs[half]);
        *program_us += (uint64_t)(esp_timer_get_time() - start);
        if (ret != ESP_OK) {
            return ret;
        }

        start = esp_timer_get_time();
        ret = bitscrambler_loopback_run(bs, (void *)input,
                                        BENCH_HALF4_INPUT_BYTES, out,
                                        BENCH_HALF4_STRIDE_BYTES,
                                        &bytes_written[half]);
        *run_us += (uint64_t)(esp_timer_get_time() - start);
        if (ret != ESP_OK) {
            return ret;
        }
        if (bytes_written[half] < BENCH_HALF4_VALID_BYTES) {
            return ESP_ERR_INVALID_SIZE;
        }
    }
    return ESP_OK;
}

static esp_err_t run_half4_token_encode_only_1s(
    uint8_t *half4_blocks,
    uint32_t block_count,
    uint8_t *stage,
    uint32_t stage_capacity,
    bench_result_t *result,
    la_pair_word_encode_stats_t *stats,
    uint32_t *last_encoded_len)
{
    memset(result, 0, sizeof(*result));
    memset(stats, 0, sizeof(*stats));
    result->name = "half4_token_encode_only";
    *last_encoded_len = 0U;

    (void)esp_task_wdt_stop();
    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block = frame % block_count;
        const uint8_t *half4 = half4_blocks + block * BENCH_HALF4_BLOCK_BYTES;
        uint32_t encoded_len = 0U;
        la_pair_word_encode_stats_t frame_stats = {0};

        if (!encode_half4_token_block(half4, stage, stage_capacity,
                                      &encoded_len, &frame_stats)) {
            (void)esp_task_wdt_restart();
            return ESP_ERR_INVALID_SIZE;
        }

        add_token_stats(stats, &frame_stats);
        result->frames++;
        result->loads += BENCH_PAIR_COUNT * BENCH_WORD_COUNT;
        result->bytes_written += encoded_len;
        *last_encoded_len = encoded_len;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->encode_us = result->total_us;
    result->checksum = checksum32(stage, *last_encoded_len);
    s_sink ^= result->checksum;
    (void)esp_task_wdt_restart();
    return ESP_OK;
}

static void half4_producer_task(void *arg)
{
    half4_producer_ctx_t *ctx = (half4_producer_ctx_t *)arg;

    if (xSemaphoreTake(ctx->start_sem, portMAX_DELAY) != pdTRUE) {
        ctx->status = ESP_FAIL;
        xSemaphoreGive(ctx->done_sem);
        vTaskDelete(NULL);
        return;
    }

    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        uint32_t buf = 0U;
        if (xQueueReceive(ctx->free_q, &buf, portMAX_DELAY) != pdTRUE) {
            ctx->status = ESP_FAIL;
            break;
        }

        const uint32_t block = frame % ctx->input_block_count;
        const uint8_t *input =
            ctx->sample_major_blocks + block * BENCH_HALF4_INPUT_BYTES;
        bench_pipeline_marker_set(ctx->markers != NULL ?
                                  ctx->markers->ppa_mask : 0U);
        esp_err_t ret =
            run_half4_repack_block(ctx->bs, input, ctx->buffers[buf],
                                   &ctx->program_us, &ctx->run_us,
                                   ctx->last_bytes_written);
        bench_pipeline_marker_clear(ctx->markers != NULL ?
                                    ctx->markers->ppa_mask : 0U);
        if (ret != ESP_OK) {
            ctx->status = ret;
            break;
        }

        ctx->last_buf = buf;
        ctx->last_block = block;
        ctx->frames++;
        const half4_queue_item_t item = {
            .buf = buf,
            .block = block,
            .frame = frame,
        };
        if (xQueueSend(ctx->ready_q, &item, portMAX_DELAY) != pdTRUE) {
            ctx->status = ESP_FAIL;
            break;
        }
    }

    const half4_queue_item_t done = {
        .buf = UINT32_MAX,
        .block = 0U,
        .frame = 0U,
    };
    (void)xQueueSend(ctx->ready_q, &done, portMAX_DELAY);
    xSemaphoreGive(ctx->done_sem);
    vTaskDelete(NULL);
}

static void half4_token_consumer_task(void *arg)
{
    half4_token_consumer_ctx_t *ctx = (half4_token_consumer_ctx_t *)arg;

    if (xSemaphoreTake(ctx->start_sem, portMAX_DELAY) != pdTRUE) {
        ctx->status = ESP_FAIL;
        xSemaphoreGive(ctx->done_sem);
        vTaskDelete(NULL);
        return;
    }

    for (;;) {
        half4_queue_item_t item;
        if (xQueueReceive(ctx->ready_q, &item, portMAX_DELAY) != pdTRUE) {
            ctx->status = ESP_FAIL;
            break;
        }
        if (item.buf == UINT32_MAX) {
            break;
        }

        uint32_t encoded_len = 0U;
        la_pair_word_encode_stats_t frame_stats = {0};
        const int64_t start = esp_timer_get_time();
        bench_pipeline_marker_set(ctx->markers != NULL ?
                                  ctx->markers->encode_mask : 0U);
        const bool encoded =
            encode_half4_token_block(ctx->buffers[item.buf], ctx->stage,
                                     ctx->stage_capacity, &encoded_len,
                                     &frame_stats);
        bench_pipeline_marker_clear(ctx->markers != NULL ?
                                    ctx->markers->encode_mask : 0U);
        ctx->encode_us += (uint64_t)(esp_timer_get_time() - start);
        if (!encoded) {
            ctx->status = ESP_ERR_INVALID_SIZE;
            break;
        }

        add_token_stats(&ctx->stats, &frame_stats);
        ctx->bytes_written += encoded_len;
        ctx->last_block = item.block;
        ctx->last_encoded_len = encoded_len;
        ctx->frames++;
        if (xQueueSend(ctx->free_q, &item.buf, portMAX_DELAY) != pdTRUE) {
            ctx->status = ESP_FAIL;
            break;
        }
    }

    xSemaphoreGive(ctx->done_sem);
    vTaskDelete(NULL);
}

static esp_err_t run_half4_token_pipeline_1s(bitscrambler_handle_t bs,
                                             uint8_t *sample_major_blocks,
                                             uint8_t *expected_blocks,
                                             uint32_t input_block_count,
                                             uint8_t *buf0,
                                             uint8_t *buf1,
                                             uint8_t *stage,
                                             uint32_t stage_capacity,
                                             bench_result_t *result,
                                             la_pair_word_encode_stats_t *stats,
                                             uint32_t *last_encoded_len)
{
    memset(result, 0, sizeof(*result));
    memset(stats, 0, sizeof(*stats));
    result->name = "half4_repack_token_pipeline";
    *last_encoded_len = 0U;

    QueueHandle_t free_q = xQueueCreate(2, sizeof(uint32_t));
    QueueHandle_t ready_q = xQueueCreate(2, sizeof(half4_queue_item_t));
    SemaphoreHandle_t start_sem = xSemaphoreCreateCounting(2, 0);
    SemaphoreHandle_t done_sem = xSemaphoreCreateCounting(2, 0);
    if (free_q == NULL || ready_q == NULL || start_sem == NULL ||
        done_sem == NULL) {
        if (done_sem != NULL) {
            vSemaphoreDelete(done_sem);
        }
        if (start_sem != NULL) {
            vSemaphoreDelete(start_sem);
        }
        if (ready_q != NULL) {
            vQueueDelete(ready_q);
        }
        if (free_q != NULL) {
            vQueueDelete(free_q);
        }
        return ESP_ERR_NO_MEM;
    }

    uint32_t b0 = 0U;
    uint32_t b1 = 1U;
    (void)xQueueSend(free_q, &b0, 0);
    (void)xQueueSend(free_q, &b1, 0);

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("half4_token_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    } else {
        printf("half4_token_markers bs_gpio=%d bs_mask=0x%08" PRIx32
               " cache_gpio=%d cache_mask=0x%08" PRIx32
               " encode_gpio=%d encode_mask=0x%08" PRIx32
               " aux_gpio=%d aux_mask=0x%08" PRIx32 "\n",
               BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
               BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
               BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
               BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
        printf("half4_token_marker_selftest gpio4_gpio5_gpio2_gpio3"
               " each_high_ms=5\n");
        bench_pipeline_markers_selftest(&markers);
    }

    half4_producer_ctx_t producer = {
        .bs = bs,
        .sample_major_blocks = sample_major_blocks,
        .input_block_count = input_block_count,
        .buffers = {buf0, buf1},
        .free_q = free_q,
        .ready_q = ready_q,
        .start_sem = start_sem,
        .done_sem = done_sem,
        .markers = marker_ret == ESP_OK ? &markers : NULL,
        .last_buf = 0U,
        .last_block = 0U,
        .status = ESP_OK,
    };
    half4_token_consumer_ctx_t consumer = {
        .free_q = free_q,
        .ready_q = ready_q,
        .start_sem = start_sem,
        .done_sem = done_sem,
        .buffers = {buf0, buf1},
        .stage = stage,
        .stage_capacity = stage_capacity,
        .markers = marker_ret == ESP_OK ? &markers : NULL,
        .status = ESP_OK,
    };

    (void)esp_task_wdt_stop();
    BaseType_t ok0 = xTaskCreatePinnedToCore(
        half4_producer_task, "half4_bs", 4096, &producer, 20, NULL, 0);
    BaseType_t ok1 = xTaskCreatePinnedToCore(
        half4_token_consumer_task, "half4_token", 4096, &consumer, 20,
        NULL, 1);
    if (ok0 != pdPASS || ok1 != pdPASS) {
        bench_pipeline_markers_release(&markers);
        vSemaphoreDelete(done_sem);
        vSemaphoreDelete(start_sem);
        vQueueDelete(ready_q);
        vQueueDelete(free_q);
        (void)esp_task_wdt_restart();
        return ESP_ERR_NO_MEM;
    }

    const int64_t total_start = esp_timer_get_time();
    xSemaphoreGive(start_sem);
    xSemaphoreGive(start_sem);
    if (xSemaphoreTake(done_sem, portMAX_DELAY) != pdTRUE ||
        xSemaphoreTake(done_sem, portMAX_DELAY) != pdTRUE) {
        bench_pipeline_markers_release(&markers);
        vSemaphoreDelete(done_sem);
        vSemaphoreDelete(start_sem);
        vQueueDelete(ready_q);
        vQueueDelete(free_q);
        (void)esp_task_wdt_restart();
        return ESP_FAIL;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    (void)esp_task_wdt_restart();

    result->frames = consumer.frames;
    result->loads = (uint64_t)consumer.frames * BENCH_PAIR_COUNT *
                    BENCH_WORD_COUNT;
    result->bytes_written = consumer.bytes_written;
    result->ppa_us = producer.program_us;
    result->dma_us = producer.run_us;
    result->encode_us = consumer.encode_us;
    result->checksum = checksum32(stage, consumer.last_encoded_len);
    *stats = consumer.stats;
    *last_encoded_len = consumer.last_encoded_len;

    printf("half4_token_pipeline_producer frames=%" PRIu32
           " program_us=%" PRIu64 " run_us=%" PRIu64
           " last_buf=%" PRIu32 " last_block=%" PRIu32
           " h0=%u h1=%u status=0x%x\n",
           producer.frames, producer.program_us, producer.run_us,
           producer.last_buf, producer.last_block,
           (unsigned)producer.last_bytes_written[0],
           (unsigned)producer.last_bytes_written[1],
           (unsigned)producer.status);
    printf("half4_token_pipeline_consumer frames=%" PRIu32
           " encode_us=%" PRIu64 " last_block=%" PRIu32
           " last_len=%" PRIu32 " status=0x%x\n",
           consumer.frames, consumer.encode_us, consumer.last_block,
           consumer.last_encoded_len, (unsigned)consumer.status);

    const uint8_t *last_buffer =
        producer.last_buf == 0U ? buf0 : buf1;
    const uint8_t *expected =
        expected_blocks + consumer.last_block * BENCH_HALF4_BLOCK_BYTES;
    uint32_t bad_half = 0U;
    uint32_t bad_group = 0U;
    uint32_t bad_lane = 0U;
    uint8_t bad_actual = 0U;
    uint8_t bad_expected = 0U;
    if (producer.status == ESP_OK && consumer.status == ESP_OK &&
        !verify_half4_valid_bytes(last_buffer, expected, &bad_half,
                                  &bad_group, &bad_lane, &bad_actual,
                                  &bad_expected)) {
        printf("half4_token_pipeline_half4_verify_failed half=%" PRIu32
               " group=%" PRIu32 " lane=%" PRIu32
               " actual=0x%02x expected=0x%02x\n",
               bad_half, bad_group, bad_lane, bad_actual, bad_expected);
        result->verify_failed = 1U;
    }
    if (producer.status == ESP_OK && consumer.status == ESP_OK &&
        !verify_token_stream_against_half4(stage, consumer.last_encoded_len,
                                           expected)) {
        result->verify_failed = 1U;
    }
    if (producer.status != ESP_OK || consumer.status != ESP_OK) {
        result->verify_failed = 1U;
    }

    bench_pipeline_markers_release(&markers);
    vSemaphoreDelete(done_sem);
    vSemaphoreDelete(start_sem);
    vQueueDelete(ready_q);
    vQueueDelete(free_q);

    s_sink ^= result->checksum;
    if (producer.status != ESP_OK) {
        return producer.status;
    }
    if (consumer.status != ESP_OK) {
        return consumer.status;
    }
    return result->verify_failed == 0U ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static void print_token_stats(const char *prefix,
                              const la_pair_word_encode_stats_t *stats,
                              uint32_t last_encoded_len,
                              uint32_t frames)
{
    printf("%s last_len=%" PRIu32 " frames=%" PRIu32
           " tokens=%" PRIu32 " raw_tokens=%" PRIu32
           " run_tokens=%" PRIu32 " raw_words=%" PRIu32
           " run_words=%" PRIu32 "\n",
           prefix, last_encoded_len, frames, stats->token_count,
           stats->raw_token_count, stats->run_token_count,
           stats->raw_word_count, stats->run_word_count);
}

void app_main(void)
{
    board_power_init();

    printf("la_encoder_p4_bs_loopback_half4_token duration_us=%u"
           " frame_count=%u block_bytes=%u groups=%u samples=%u"
           " speed_opt=1 input=%s seed=0x%08x"
           " route=bs_loopback_half4_token passes=2"
           " input_bytes=%u input_guard=%u half_valid=%u"
           " half_stride=%u block_out=%u token=raw_run_span\n",
           (unsigned)BENCH_TEST_DURATION_US,
           (unsigned)BENCH_TEST_FRAME_COUNT, BENCH_DMA_BLOCK_BYTES,
           BENCH_GROUP_COUNT, BENCH_SAMPLE_COUNT,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U,
           BENCH_HALF4_INPUT_BYTES, BENCH_HALF4_INPUT_GUARD_BYTES,
           BENCH_HALF4_VALID_BYTES, BENCH_HALF4_STRIDE_BYTES,
           BENCH_HALF4_BLOCK_BYTES);
    printf("heap internal_free=%u psram_free=%u psram_largest=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM |
                                                      MALLOC_CAP_8BIT));

    const uint32_t input_block_count = BENCH_PPA_INPUT_BLOCK_COUNT;
    uint8_t *sample_major_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_HALF4_INPUT_BYTES * input_block_count,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    uint8_t *expected_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_HALF4_BLOCK_BYTES * input_block_count,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    uint8_t *pipeline_buf0 =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_HALF4_BLOCK_BYTES,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    uint8_t *pipeline_buf1 =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_HALF4_BLOCK_BYTES,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    uint8_t *stage =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE, BENCH_STAGE_BYTES,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    if (sample_major_blocks == NULL || expected_blocks == NULL ||
        pipeline_buf0 == NULL || pipeline_buf1 == NULL || stage == NULL) {
        printf("alloc_failed sample=%p expected=%p p0=%p p1=%p stage=%p\n",
               sample_major_blocks, expected_blocks, pipeline_buf0,
               pipeline_buf1, stage);
        heap_caps_free(stage);
        heap_caps_free(pipeline_buf1);
        heap_caps_free(pipeline_buf0);
        heap_caps_free(expected_blocks);
        heap_caps_free(sample_major_blocks);
        return;
    }

    for (uint32_t block = 0; block < input_block_count; block++) {
        uint8_t *sample =
            sample_major_blocks + block * BENCH_HALF4_INPUT_BYTES;
        uint8_t *expected =
            expected_blocks + block * BENCH_HALF4_BLOCK_BYTES;
        if (BENCH_INPUT_RANDOM) {
            fill_sample_major_random16(sample,
                                       BENCH_RANDOM_SEED + block * 0x10001U);
        } else {
            fill_sample_major_counter16(sample,
                                        block * BENCH_SAMPLE_COUNT);
        }
        memset(sample + BENCH_DMA_BLOCK_BYTES, 0,
               BENCH_HALF4_INPUT_GUARD_BYTES);
        fill_half4_expected_from_sample_major(expected, sample);
    }
    memset(pipeline_buf0, 0xA5, BENCH_HALF4_BLOCK_BYTES);
    memset(pipeline_buf1, 0xA5, BENCH_HALF4_BLOCK_BYTES);
    memset(stage, 0xA5, BENCH_STAGE_BYTES);

    bitscrambler_handle_t bs = NULL;
    esp_err_t ret =
        bitscrambler_loopback_create(&bs, SOC_BITSCRAMBLER_ATTACH_GPSPI2,
                                     BENCH_HALF4_INPUT_BYTES);
    printf("half4_token_bs_create ret=0x%x handle=%p attach=GPSPI2\n",
           (unsigned)ret, bs);
    if (ret != ESP_OK) {
        goto out;
    }

    bench_result_t encode_result;
    la_pair_word_encode_stats_t encode_stats;
    uint32_t encode_last_len = 0U;
    esp_err_t encode_ret =
        run_half4_token_encode_only_1s(expected_blocks, input_block_count,
                                       stage, BENCH_STAGE_BYTES,
                                       &encode_result, &encode_stats,
                                       &encode_last_len);
    if (encode_ret == ESP_OK &&
        !verify_token_stream_against_half4(
            stage, encode_last_len,
            expected_blocks +
                ((BENCH_TEST_FRAME_COUNT - 1U) % input_block_count) *
                    BENCH_HALF4_BLOCK_BYTES)) {
        encode_result.verify_failed = 1U;
        encode_ret = ESP_ERR_INVALID_RESPONSE;
    }
    printf("run_done name=half4_token_encode_only err=0x%x\n",
           (unsigned)encode_ret);
    print_result(&encode_result);
    print_token_stats("half4_token_encode_only_stats", &encode_stats,
                      encode_last_len, encode_result.frames);
    printf("complete_encode=%s verify=%" PRIu32
           " avg_ns_per_block=%" PRIu64
           " avg_token_ns_per_pair_word=%" PRIu64 "\n",
           (encode_ret == ESP_OK && encode_result.verify_failed == 0U) ?
               "ok" : "fail",
           encode_result.verify_failed,
           encode_result.frames != 0U ?
               (encode_result.total_us * 1000ULL) /
                   encode_result.frames : 0U,
           encode_result.loads != 0U ?
               (encode_result.total_us * 1000ULL) /
                   encode_result.loads : 0U);

    bench_result_t pipeline_result;
    la_pair_word_encode_stats_t pipeline_stats;
    uint32_t pipeline_last_len = 0U;
    esp_err_t pipeline_ret =
        run_half4_token_pipeline_1s(bs, sample_major_blocks,
                                    expected_blocks, input_block_count,
                                    pipeline_buf0, pipeline_buf1, stage,
                                    BENCH_STAGE_BYTES, &pipeline_result,
                                    &pipeline_stats, &pipeline_last_len);
    printf("run_done name=half4_repack_token_pipeline err=0x%x\n",
           (unsigned)pipeline_ret);
    print_result(&pipeline_result);
    print_token_stats("half4_token_pipeline_stats", &pipeline_stats,
                      pipeline_last_len, pipeline_result.frames);
    printf("complete_pipeline=%s verify=%" PRIu32
           " avg_ns_per_block=%" PRIu64
           " avg_bs_run_ns_per_pass=%" PRIu64
           " avg_token_ns_per_block=%" PRIu64
           " avg_token_ns_per_pair_word=%" PRIu64
           " sink=0x%016" PRIx64 "\n",
           (pipeline_ret == ESP_OK && pipeline_result.verify_failed == 0U) ?
               "ok" : "fail",
           pipeline_result.verify_failed,
           pipeline_result.frames != 0U ?
               (pipeline_result.total_us * 1000ULL) /
                   pipeline_result.frames : 0U,
           pipeline_result.frames != 0U ?
               (pipeline_result.dma_us * 1000ULL) /
                   (pipeline_result.frames * BENCH_HALF4_HALF_COUNT) : 0U,
           pipeline_result.frames != 0U ?
               (pipeline_result.encode_us * 1000ULL) /
                   pipeline_result.frames : 0U,
           pipeline_result.loads != 0U ?
               (pipeline_result.encode_us * 1000ULL) /
                   pipeline_result.loads : 0U,
           s_sink);

out:
    if (bs != NULL) {
        bitscrambler_free(bs);
    }
    heap_caps_free(stage);
    heap_caps_free(pipeline_buf1);
    heap_caps_free(pipeline_buf0);
    heap_caps_free(expected_blocks);
    heap_caps_free(sample_major_blocks);
}
