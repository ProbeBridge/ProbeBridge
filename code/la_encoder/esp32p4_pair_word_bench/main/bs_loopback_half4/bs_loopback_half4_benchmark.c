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

typedef struct {
    uint64_t p0;
    uint64_t p1;
    uint64_t p2;
    uint64_t p3;
} half4_words_t;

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
    uint64_t program_us;
    uint64_t run_us;
    uint32_t frames;
    uint32_t last_buf;
    uint32_t last_block;
    size_t last_bytes_written[2];
    volatile esp_err_t status;
} half4_producer_ctx_t;

static uint32_t xorshift32_local(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void put_u16_le(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
}

static uint16_t rd_u16_le(const uint8_t *src)
{
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8U);
}

static inline uint32_t IRAM_ATTR rd_u32_le(const uint8_t *src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) |
           ((uint32_t)src[3] << 24U);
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

static inline half4_words_t IRAM_ATTR load_half4_words(const uint8_t *base)
{
    half4_words_t out = {0};

    for (uint32_t i = 0; i < 8U; i++) {
        const uint32_t g = rd_u32_le(base + i * BENCH_HALF4_PAIR_PER_HALF);
        const uint32_t shift = i * 8U;
        out.p0 |= ((uint64_t)(g & 0x000000FFU)) << shift;
        out.p1 |= ((uint64_t)((g >> 8U) & 0xFFU)) << shift;
        out.p2 |= ((uint64_t)((g >> 16U) & 0xFFU)) << shift;
        out.p3 |= ((uint64_t)((g >> 24U) & 0xFFU)) << shift;
    }
    return out;
}

static uint64_t IRAM_ATTR load_half4_block_sink(const uint8_t *half4)
{
    uint64_t acc = 0x9e3779b97f4a7c15ULL;

    for (uint32_t half = 0; half < BENCH_HALF4_HALF_COUNT; half++) {
        const uint8_t *base = half4 + half * BENCH_HALF4_STRIDE_BYTES;
        for (uint32_t word = 0; word < BENCH_WORD_COUNT; word++) {
            const half4_words_t words =
                load_half4_words(base + word * 8U *
                                        BENCH_HALF4_PAIR_PER_HALF);
            acc ^= words.p0 ^ words.p1 ^ words.p2 ^ words.p3;
        }
    }
    return acc;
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
    esp_err_t ret = ESP_OK;

    for (uint32_t half = 0; half < BENCH_HALF4_HALF_COUNT; half++) {
        uint8_t *out = half4 + half * BENCH_HALF4_STRIDE_BYTES;
        int64_t start = esp_timer_get_time();
        ret = bitscrambler_load_program(bs, programs[half]);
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

static esp_err_t run_half4_repack_1s(bitscrambler_handle_t bs,
                                     uint8_t *sample_major_blocks,
                                     uint8_t *expected_blocks,
                                     uint32_t input_block_count,
                                     uint8_t *half4_out,
                                     bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = "bs_loopback_half4_repack";

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("half4_marker_init_failed err=0x%x\n", (unsigned)marker_ret);
    }
    printf("half4_markers bs_gpio=%d bs_mask=0x%08" PRIx32
           " cache_gpio=%d cache_mask=0x%08" PRIx32
           " load_gpio=%d load_mask=0x%08" PRIx32
           " aux_gpio=%d aux_mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("half4_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    uint64_t program_us = 0U;
    uint64_t run_us = 0U;
    uint32_t last_block = 0U;
    size_t last_bytes_written[2] = {0};
    esp_err_t ret = ESP_OK;

    (void)esp_task_wdt_stop();
    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block = frame % input_block_count;
        const uint8_t *input =
            sample_major_blocks + block * BENCH_HALF4_INPUT_BYTES;

        bench_pipeline_marker_set(markers.ppa_mask);
        ret = run_half4_repack_block(bs, input, half4_out, &program_us,
                                     &run_us, last_bytes_written);
        bench_pipeline_marker_clear(markers.ppa_mask);
        if (ret != ESP_OK) {
            printf("half4_repack_failed frame=%" PRIu32
                   " block=%" PRIu32 " ret=0x%x h0=%u h1=%u\n",
                   frame, block, (unsigned)ret,
                   (unsigned)last_bytes_written[0],
                   (unsigned)last_bytes_written[1]);
            goto out;
        }
        last_block = block;
        result->frames++;
        result->loads += BENCH_HALF4_HALF_COUNT;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    result->ppa_us = program_us;
    result->dma_us = run_us;

out:
    (void)esp_task_wdt_restart();
    result->checksum = checksum32(half4_out, BENCH_HALF4_BLOCK_BYTES);

    uint32_t bad_half = 0U;
    uint32_t bad_group = 0U;
    uint32_t bad_lane = 0U;
    uint8_t bad_actual = 0U;
    uint8_t bad_expected = 0U;
    const uint8_t *expected =
        expected_blocks + last_block * BENCH_HALF4_BLOCK_BYTES;
    if (ret == ESP_OK &&
        !verify_half4_valid_bytes(half4_out, expected, &bad_half,
                                  &bad_group, &bad_lane, &bad_actual,
                                  &bad_expected)) {
        printf("half4_verify_failed half=%" PRIu32 " group=%" PRIu32
               " lane=%" PRIu32 " actual=0x%02x expected=0x%02x\n",
               bad_half, bad_group, bad_lane, bad_actual, bad_expected);
        result->verify_failed = 1U;
        ret = ESP_ERR_INVALID_RESPONSE;
    }

    printf("half4_repack_last_bytes h0=%u h1=%u stride=%u valid=%u\n",
           (unsigned)last_bytes_written[0],
           (unsigned)last_bytes_written[1],
           BENCH_HALF4_STRIDE_BYTES, BENCH_HALF4_VALID_BYTES);
    printf("half4_repack_phase_us program=%" PRIu64 " run=%" PRIu64
           " total=%" PRIu64 "\n",
           program_us, run_us, result->total_us);

    bench_pipeline_markers_release(&markers);
    return ret;
}

static esp_err_t run_half4_load_only_1s(uint8_t *half4_blocks,
                                        uint32_t block_count,
                                        bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = "half4_load_only";

    uint64_t acc = 0U;
    (void)esp_task_wdt_stop();
    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block = frame % block_count;
        const uint8_t *half4 = half4_blocks + block * BENCH_HALF4_BLOCK_BYTES;
        acc ^= load_half4_block_sink(half4);
        result->frames++;
        result->loads += BENCH_HALF4_HALF_COUNT * BENCH_WORD_COUNT;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->encode_us = result->total_us;
    result->checksum = (uint32_t)acc ^ (uint32_t)(acc >> 32U);
    s_sink ^= acc;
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
        esp_err_t ret =
            run_half4_repack_block(ctx->bs, input, ctx->buffers[buf],
                                   &ctx->program_us, &ctx->run_us,
                                   ctx->last_bytes_written);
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

typedef struct {
    QueueHandle_t free_q;
    QueueHandle_t ready_q;
    SemaphoreHandle_t start_sem;
    SemaphoreHandle_t done_sem;
    uint8_t *buffers[2];
    uint64_t load_us;
    uint32_t frames;
    volatile esp_err_t status;
    uint64_t sink;
} half4_load_consumer_ctx_t;

static void half4_load_consumer_task(void *arg)
{
    half4_load_consumer_ctx_t *ctx = (half4_load_consumer_ctx_t *)arg;
    uint64_t acc = 0U;

    if (xSemaphoreTake(ctx->start_sem, portMAX_DELAY) != pdTRUE) {
        ctx->status = ESP_FAIL;
        xSemaphoreGive(ctx->done_sem);
        vTaskDelete(NULL);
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
        const int64_t start = esp_timer_get_time();
        acc ^= load_half4_block_sink(ctx->buffers[item.buf]);
        ctx->load_us += (uint64_t)(esp_timer_get_time() - start);
        ctx->frames++;
        if (xQueueSend(ctx->free_q, &item.buf, portMAX_DELAY) != pdTRUE) {
            ctx->status = ESP_FAIL;
            break;
        }
    }

    ctx->sink = acc;
    xSemaphoreGive(ctx->done_sem);
    vTaskDelete(NULL);
}

static esp_err_t run_half4_pipeline_1s(bitscrambler_handle_t bs,
                                       uint8_t *sample_major_blocks,
                                       uint8_t *expected_blocks,
                                       uint32_t input_block_count,
                                       uint8_t *buf0,
                                       uint8_t *buf1,
                                       bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = "half4_repack_load_pipeline";

    QueueHandle_t free_q = xQueueCreate(2, sizeof(uint32_t));
    QueueHandle_t ready_q = xQueueCreate(2, sizeof(half4_queue_item_t));
    SemaphoreHandle_t start_sem = xSemaphoreCreateCounting(2, 0);
    SemaphoreHandle_t done_sem = xSemaphoreCreateCounting(2, 0);
    if (free_q == NULL || ready_q == NULL || start_sem == NULL ||
        done_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }

    uint32_t b0 = 0U;
    uint32_t b1 = 1U;
    (void)xQueueSend(free_q, &b0, 0);
    (void)xQueueSend(free_q, &b1, 0);

    half4_producer_ctx_t producer = {
        .bs = bs,
        .sample_major_blocks = sample_major_blocks,
        .input_block_count = input_block_count,
        .buffers = {buf0, buf1},
        .free_q = free_q,
        .ready_q = ready_q,
        .start_sem = start_sem,
        .done_sem = done_sem,
        .last_buf = 0U,
        .last_block = 0U,
        .status = ESP_OK,
    };
    half4_load_consumer_ctx_t consumer = {
        .free_q = free_q,
        .ready_q = ready_q,
        .start_sem = start_sem,
        .done_sem = done_sem,
        .buffers = {buf0, buf1},
        .status = ESP_OK,
    };

    (void)esp_task_wdt_stop();
    BaseType_t ok0 = xTaskCreatePinnedToCore(
        half4_producer_task, "half4_bs", 4096, &producer, 20, NULL, 0);
    BaseType_t ok1 = xTaskCreatePinnedToCore(
        half4_load_consumer_task, "half4_load", 4096, &consumer, 20,
        NULL, 1);
    if (ok0 != pdPASS || ok1 != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    const int64_t total_start = esp_timer_get_time();
    xSemaphoreGive(start_sem);
    xSemaphoreGive(start_sem);
    if (xSemaphoreTake(done_sem, portMAX_DELAY) != pdTRUE ||
        xSemaphoreTake(done_sem, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    (void)esp_task_wdt_restart();

    result->frames = consumer.frames;
    result->loads =
        (uint64_t)consumer.frames * BENCH_HALF4_HALF_COUNT * BENCH_WORD_COUNT;
    result->bytes_written =
        (uint64_t)consumer.frames * BENCH_DMA_BLOCK_BYTES;
    result->ppa_us = producer.program_us;
    result->dma_us = producer.run_us;
    result->encode_us = consumer.load_us;
    result->checksum =
        (uint32_t)consumer.sink ^ (uint32_t)(consumer.sink >> 32U);
    s_sink ^= consumer.sink;

    printf("half4_pipeline_producer frames=%" PRIu32
           " program_us=%" PRIu64 " run_us=%" PRIu64
           " last_buf=%" PRIu32 " last_block=%" PRIu32
           " h0=%u h1=%u status=0x%x\n",
           producer.frames, producer.program_us, producer.run_us,
           producer.last_buf, producer.last_block,
           (unsigned)producer.last_bytes_written[0],
           (unsigned)producer.last_bytes_written[1],
           (unsigned)producer.status);
    printf("half4_pipeline_consumer frames=%" PRIu32
           " load_us=%" PRIu64 " status=0x%x\n",
           consumer.frames, consumer.load_us, (unsigned)consumer.status);

    uint32_t bad_half = 0U;
    uint32_t bad_group = 0U;
    uint32_t bad_lane = 0U;
    uint8_t bad_actual = 0U;
    uint8_t bad_expected = 0U;
    const uint8_t *last_buffer =
        producer.last_buf == 0U ? buf0 : buf1;
    const uint8_t *expected =
        expected_blocks + producer.last_block * BENCH_HALF4_BLOCK_BYTES;
    if (producer.status == ESP_OK && consumer.status == ESP_OK &&
        !verify_half4_valid_bytes(last_buffer, expected, &bad_half,
                                  &bad_group, &bad_lane, &bad_actual,
                                  &bad_expected)) {
        printf("half4_pipeline_verify_failed half=%" PRIu32
               " group=%" PRIu32 " lane=%" PRIu32
               " actual=0x%02x expected=0x%02x\n",
               bad_half, bad_group, bad_lane, bad_actual, bad_expected);
        result->verify_failed = 1U;
    }

    vSemaphoreDelete(done_sem);
    vSemaphoreDelete(start_sem);
    vQueueDelete(ready_q);
    vQueueDelete(free_q);

    if (producer.status != ESP_OK) {
        return producer.status;
    }
    if (consumer.status != ESP_OK) {
        return consumer.status;
    }
    return result->verify_failed == 0U ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

void app_main(void)
{
    board_power_init();

    printf("la_encoder_p4_bs_loopback_half4 duration_us=%u frame_count=%u"
           " block_bytes=%u groups=%u samples=%u speed_opt=1"
           " input=%s seed=0x%08x route=bs_loopback_half4"
           " passes=2 input_bytes=%u input_guard=%u"
           " half_valid=%u half_stride=%u block_out=%u\n",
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
    uint8_t *half4_out =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_HALF4_BLOCK_BYTES,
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
    if (sample_major_blocks == NULL || expected_blocks == NULL ||
        half4_out == NULL || pipeline_buf0 == NULL || pipeline_buf1 == NULL) {
        printf("alloc_failed sample=%p expected=%p out=%p p0=%p p1=%p\n",
               sample_major_blocks, expected_blocks, half4_out,
               pipeline_buf0, pipeline_buf1);
        heap_caps_free(pipeline_buf1);
        heap_caps_free(pipeline_buf0);
        heap_caps_free(half4_out);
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
    memset(half4_out, 0xA5, BENCH_HALF4_BLOCK_BYTES);
    memset(pipeline_buf0, 0xA5, BENCH_HALF4_BLOCK_BYTES);
    memset(pipeline_buf1, 0xA5, BENCH_HALF4_BLOCK_BYTES);

    bitscrambler_handle_t bs = NULL;
    esp_err_t ret =
        bitscrambler_loopback_create(&bs, SOC_BITSCRAMBLER_ATTACH_GPSPI2,
                                     BENCH_HALF4_INPUT_BYTES);
    printf("half4_bs_create ret=0x%x handle=%p attach=GPSPI2\n",
           (unsigned)ret, bs);
    if (ret != ESP_OK) {
        goto out;
    }

    bench_result_t repack_result;
    ret = run_half4_repack_1s(bs, sample_major_blocks, expected_blocks,
                              input_block_count, half4_out, &repack_result);
    printf("run_done name=bs_loopback_half4_repack err=0x%x\n",
           (unsigned)ret);
    print_result(&repack_result);
    printf("complete_repack=%s verify=%" PRIu32
           " avg_ns_per_block=%" PRIu64
           " avg_run_ns_per_pass=%" PRIu64
           " avg_program_ns_per_pass=%" PRIu64 "\n",
           (ret == ESP_OK && repack_result.verify_failed == 0U) ?
               "ok" : "fail",
           repack_result.verify_failed,
           repack_result.frames != 0U ?
               (repack_result.total_us * 1000ULL) / repack_result.frames : 0U,
           repack_result.loads != 0U ?
               (repack_result.dma_us * 1000ULL) / repack_result.loads : 0U,
           repack_result.loads != 0U ?
               (repack_result.ppa_us * 1000ULL) / repack_result.loads : 0U);

    bench_result_t load_result;
    esp_err_t load_ret =
        run_half4_load_only_1s(expected_blocks, input_block_count,
                               &load_result);
    printf("run_done name=half4_load_only err=0x%x\n", (unsigned)load_ret);
    print_result(&load_result);
    printf("complete_load=%s avg_ns_per_block=%" PRIu64
           " avg_ns_per_half_word_batch=%" PRIu64 "\n",
           load_ret == ESP_OK ? "ok" : "fail",
           load_result.frames != 0U ?
               (load_result.total_us * 1000ULL) / load_result.frames : 0U,
           load_result.loads != 0U ?
               (load_result.total_us * 1000ULL) / load_result.loads : 0U);

    bench_result_t pipeline_result;
    esp_err_t pipeline_ret =
        run_half4_pipeline_1s(bs, sample_major_blocks, expected_blocks,
                              input_block_count, pipeline_buf0,
                              pipeline_buf1, &pipeline_result);
    printf("run_done name=half4_repack_load_pipeline err=0x%x\n",
           (unsigned)pipeline_ret);
    print_result(&pipeline_result);
    printf("complete_pipeline=%s verify=%" PRIu32
           " avg_ns_per_block=%" PRIu64
           " avg_bs_run_ns_per_pass=%" PRIu64
           " avg_load_ns_per_block=%" PRIu64
           " sink=0x%016" PRIx64 "\n",
           (pipeline_ret == ESP_OK && pipeline_result.verify_failed == 0U) ?
               "ok" : "fail",
           pipeline_result.verify_failed,
           pipeline_result.frames != 0U ?
               (pipeline_result.total_us * 1000ULL) /
                   pipeline_result.frames : 0U,
           pipeline_result.loads != 0U ?
               (pipeline_result.dma_us * 1000ULL) /
                   (pipeline_result.frames * BENCH_HALF4_HALF_COUNT) : 0U,
           pipeline_result.frames != 0U ?
               (pipeline_result.encode_us * 1000ULL) /
                   pipeline_result.frames : 0U,
           s_sink);

out:
    if (bs != NULL) {
        bitscrambler_free(bs);
    }
    heap_caps_free(pipeline_buf1);
    heap_caps_free(pipeline_buf0);
    heap_caps_free(half4_out);
    heap_caps_free(expected_blocks);
    heap_caps_free(sample_major_blocks);
}
