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
#include "freertos/task.h"
#include "hal/bitscrambler_peri_select.h"

BITSCRAMBLER_PROGRAM(bs_program_half0_16ch_4s_half4_compact,
                     "bs_half0_16ch_4s_half4_compact");
BITSCRAMBLER_PROGRAM(bs_program_half1_16ch_4s_half4_compact,
                     "bs_half1_16ch_4s_half4_compact");
BITSCRAMBLER_PROGRAM(bs_program_half4_compact_to_time2,
                     "bs_half4_compact_to_time2");

#define BENCH_PAIR2_TIME2_PASS_COUNT 3U
#define BENCH_PAIR2_TIME2_INPUT_GUARD_BYTES 8U
#define BENCH_PAIR2_TIME2_INPUT_BYTES \
    (BENCH_DMA_BLOCK_BYTES + BENCH_PAIR2_TIME2_INPUT_GUARD_BYTES)
#define BENCH_PAIR2_TIME2_HALF_COUNT 2U
#define BENCH_PAIR2_TIME2_PAIR_PER_HALF 4U
#define BENCH_PAIR2_TIME2_PAIR2_PER_HALF 2U
#define BENCH_PAIR2_TIME2_GROUPS_PER_CHUNK 2U
#define BENCH_PAIR2_TIME2_CHUNK_COUNT \
    (BENCH_GROUP_COUNT / BENCH_PAIR2_TIME2_GROUPS_PER_CHUNK)
#define BENCH_PAIR2_TIME2_HALF_VALID_BYTES \
    (BENCH_GROUP_COUNT * BENCH_PAIR2_TIME2_PAIR_PER_HALF)
#define BENCH_PAIR2_TIME2_VALID_BYTES \
    (BENCH_PAIR2_TIME2_HALF_COUNT * BENCH_PAIR2_TIME2_HALF_VALID_BYTES)
#define BENCH_PAIR2_TIME2_STAGE_INPUT_BYTES \
    (BENCH_PAIR2_TIME2_VALID_BYTES + BENCH_PAIR2_TIME2_INPUT_GUARD_BYTES)
#define BENCH_PAIR2_TIME2_SLACK_BYTES BENCH_CACHE_LINE_SIZE
#define BENCH_PAIR2_TIME2_BLOCK_BYTES \
    (BENCH_PAIR2_TIME2_VALID_BYTES + BENCH_PAIR2_TIME2_SLACK_BYTES)
#define BENCH_PAIR2_TIME2_HALF_CHUNK_BYTES 8U
#define BENCH_PAIR2_TIME2_WORD_CHUNKS \
    (BENCH_WORD_GROUPS / BENCH_PAIR2_TIME2_GROUPS_PER_CHUNK)
#define BENCH_PAIR2_TIME2_WORD_BYTES \
    (BENCH_PAIR2_TIME2_WORD_CHUNKS * BENCH_PAIR2_TIME2_HALF_CHUNK_BYTES)

typedef struct {
    uint64_t even;
    uint64_t odd;
} pair2_time2_words_t;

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

static inline uint16_t IRAM_ATTR rd_u16_le(const uint8_t *src)
{
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8U);
}

static inline uint32_t IRAM_ATTR BENCH_ALWAYS_INLINE
load_u32_aligned(const uint8_t *src)
{
    return *(const uint32_t *)src;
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

static uint8_t pack_pair_byte_from_sample_major(const uint8_t *sample,
                                                uint32_t group,
                                                uint32_t pair)
{
    uint16_t sample_words[4];
    for (uint32_t s = 0; s < 4U; s++) {
        const uint32_t sample_index = group * 4U + s;
        sample_words[s] = rd_u16_le(sample + sample_index * 2U);
    }
    return pack_pair_byte_from_samples(sample_words, pair);
}

static void fill_half4_compact_expected_from_sample_major(uint8_t *dst,
                                                          const uint8_t *sample)
{
    memset(dst, 0xCD, BENCH_PAIR2_TIME2_BLOCK_BYTES);
    for (uint32_t half = 0; half < BENCH_PAIR2_TIME2_HALF_COUNT; half++) {
        uint8_t *half_dst =
            dst + half * BENCH_PAIR2_TIME2_HALF_VALID_BYTES;
        const uint32_t pair_base = half * BENCH_PAIR2_TIME2_PAIR_PER_HALF;
        for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
            uint8_t *out =
                half_dst + group * BENCH_PAIR2_TIME2_PAIR_PER_HALF;
            for (uint32_t lane = 0; lane < BENCH_PAIR2_TIME2_PAIR_PER_HALF;
                 lane++) {
                out[lane] = pack_pair_byte_from_sample_major(
                    sample, group, pair_base + lane);
            }
        }
    }
}

static void fill_pair2_time2_expected_from_sample_major(uint8_t *dst,
                                                        const uint8_t *sample)
{
    memset(dst, 0xCD, BENCH_PAIR2_TIME2_BLOCK_BYTES);

    for (uint32_t half = 0; half < BENCH_PAIR2_TIME2_HALF_COUNT; half++) {
        uint8_t *half_dst =
            dst + half * BENCH_PAIR2_TIME2_HALF_VALID_BYTES;
        const uint32_t pair_base = half * BENCH_PAIR2_TIME2_PAIR_PER_HALF;

        for (uint32_t chunk = 0; chunk < BENCH_PAIR2_TIME2_CHUNK_COUNT;
             chunk++) {
            const uint32_t group0 =
                chunk * BENCH_PAIR2_TIME2_GROUPS_PER_CHUNK;
            const uint32_t group1 = group0 + 1U;
            uint8_t *out =
                half_dst + chunk * BENCH_PAIR2_TIME2_HALF_CHUNK_BYTES;

            for (uint32_t pair2 = 0;
                 pair2 < BENCH_PAIR2_TIME2_PAIR2_PER_HALF; pair2++) {
                const uint32_t even_pair = pair_base + pair2 * 2U;
                const uint32_t odd_pair = even_pair + 1U;
                uint8_t *word = out + pair2 * 4U;

                word[0] = pack_pair_byte_from_sample_major(sample, group0,
                                                           even_pair);
                word[1] = pack_pair_byte_from_sample_major(sample, group1,
                                                           even_pair);
                word[2] = pack_pair_byte_from_sample_major(sample, group0,
                                                           odd_pair);
                word[3] = pack_pair_byte_from_sample_major(sample, group1,
                                                           odd_pair);
            }
        }
    }
}

static bool verify_valid_bytes(const char *name,
                               const uint8_t *actual,
                               const uint8_t *expected,
                               uint32_t valid_bytes)
{
    for (uint32_t i = 0; i < valid_bytes; i++) {
        if (actual[i] != expected[i]) {
            printf("%s_verify_failed offset=%" PRIu32
                   " actual=0x%02x expected=0x%02x\n",
                   name, i, actual[i], expected[i]);
            return false;
        }
    }
    return true;
}

static uint64_t make_pair_word_from_sample_major(const uint8_t *sample,
                                                 uint32_t pair,
                                                 uint32_t word)
{
    uint64_t value = 0U;

    for (uint32_t i = 0; i < BENCH_WORD_GROUPS; i++) {
        const uint32_t group = word * BENCH_WORD_GROUPS + i;
        const uint8_t byte =
            pack_pair_byte_from_sample_major(sample, group, pair);
        value |= (uint64_t)byte << (i * 8U);
    }
    return value;
}

static inline pair2_time2_words_t IRAM_ATTR BENCH_ALWAYS_INLINE
load_pair2_time2_pair_words(const uint8_t *__restrict block,
                            uint32_t pair2,
                            uint32_t word)
{
    const uint32_t half = pair2 / BENCH_PAIR2_TIME2_PAIR2_PER_HALF;
    const uint32_t pair2_in_half =
        pair2 - half * BENCH_PAIR2_TIME2_PAIR2_PER_HALF;
    const uint8_t *p =
        block + half * BENCH_PAIR2_TIME2_HALF_VALID_BYTES +
        word * BENCH_PAIR2_TIME2_WORD_BYTES + pair2_in_half * 4U;
    const uint32_t x0 = load_u32_aligned(p);
    const uint32_t x1 =
        load_u32_aligned(p + BENCH_PAIR2_TIME2_HALF_CHUNK_BYTES);
    const uint32_t x2 =
        load_u32_aligned(p + BENCH_PAIR2_TIME2_HALF_CHUNK_BYTES * 2U);
    const uint32_t x3 =
        load_u32_aligned(p + BENCH_PAIR2_TIME2_HALF_CHUNK_BYTES * 3U);

    const pair2_time2_words_t words = {
        .even = (uint64_t)(x0 & 0xFFFFU) |
                ((uint64_t)(x1 & 0xFFFFU) << 16U) |
                ((uint64_t)(x2 & 0xFFFFU) << 32U) |
                ((uint64_t)(x3 & 0xFFFFU) << 48U),
        .odd = (uint64_t)(x0 >> 16U) |
               ((uint64_t)(x1 >> 16U) << 16U) |
               ((uint64_t)(x2 >> 16U) << 32U) |
               ((uint64_t)(x3 >> 16U) << 48U),
    };
    return words;
}

static bool verify_pair2_time2_loads_against_sample_major(
    const uint8_t *block,
    const uint8_t *sample,
    uint32_t *bad_pair,
    uint32_t *bad_word,
    uint64_t *bad_actual,
    uint64_t *bad_expected)
{
    for (uint32_t word = 0; word < BENCH_WORD_COUNT; word++) {
        for (uint32_t pair2 = 0;
             pair2 < BENCH_PAIR_COUNT / 2U; pair2++) {
            const pair2_time2_words_t words =
                load_pair2_time2_pair_words(block, pair2, word);
            const uint32_t even_pair = pair2 * 2U;
            const uint32_t odd_pair = even_pair + 1U;
            const uint64_t even_expected =
                make_pair_word_from_sample_major(sample, even_pair, word);
            const uint64_t odd_expected =
                make_pair_word_from_sample_major(sample, odd_pair, word);

            if (words.even != even_expected) {
                *bad_pair = even_pair;
                *bad_word = word;
                *bad_actual = words.even;
                *bad_expected = even_expected;
                return false;
            }
            if (words.odd != odd_expected) {
                *bad_pair = odd_pair;
                *bad_word = word;
                *bad_actual = words.odd;
                *bad_expected = odd_expected;
                return false;
            }
        }
    }
    return true;
}

static esp_err_t load_and_run(bitscrambler_handle_t bs,
                              const uint8_t *program,
                              const uint8_t *input,
                              uint32_t input_bytes,
                              uint8_t *output,
                              uint32_t output_capacity,
                              uint64_t *program_us,
                              uint64_t *run_us,
                              size_t *bytes_written)
{
    int64_t start = esp_timer_get_time();
    esp_err_t ret = bitscrambler_load_program(bs, program);
    *program_us += (uint64_t)(esp_timer_get_time() - start);
    if (ret != ESP_OK) {
        return ret;
    }

    start = esp_timer_get_time();
    ret = bitscrambler_loopback_run(bs, (void *)input, input_bytes, output,
                                    output_capacity, bytes_written);
    *run_us += (uint64_t)(esp_timer_get_time() - start);
    return ret;
}

static esp_err_t run_pair2_time2_repack_1s(bitscrambler_handle_t bs,
                                           uint8_t *sample_major_blocks,
                                           uint8_t *half4_expected_blocks,
                                           uint8_t *time2_expected_blocks,
                                           uint32_t input_block_count,
                                           uint8_t *half4,
                                           uint8_t *time2,
                                           bench_result_t *result,
                                           size_t last_bytes[3])
{
    memset(result, 0, sizeof(*result));
    memset(last_bytes, 0, sizeof(size_t) * BENCH_PAIR2_TIME2_PASS_COUNT);
    result->name = "pair2_time2_repack_3pass";

    (void)esp_task_wdt_stop();
    const int64_t total_start = esp_timer_get_time();
    esp_err_t ret = ESP_OK;
    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block = frame % input_block_count;
        const uint8_t *input =
            sample_major_blocks + block * BENCH_PAIR2_TIME2_INPUT_BYTES;
        uint8_t *half0 = half4;
        uint8_t *half1 = half4 + BENCH_PAIR2_TIME2_HALF_VALID_BYTES;

        ret = load_and_run(bs, bs_program_half0_16ch_4s_half4_compact,
                           input, BENCH_PAIR2_TIME2_INPUT_BYTES, half0,
                           BENCH_PAIR2_TIME2_HALF_VALID_BYTES +
                               BENCH_PAIR2_TIME2_SLACK_BYTES,
                           &result->ppa_us, &result->dma_us,
                           &last_bytes[0]);
        if (ret != ESP_OK ||
            last_bytes[0] < BENCH_PAIR2_TIME2_HALF_VALID_BYTES) {
            ret = ret == ESP_OK ? ESP_ERR_INVALID_SIZE : ret;
            break;
        }

        ret = load_and_run(bs, bs_program_half1_16ch_4s_half4_compact,
                           input, BENCH_PAIR2_TIME2_INPUT_BYTES, half1,
                           BENCH_PAIR2_TIME2_HALF_VALID_BYTES +
                               BENCH_PAIR2_TIME2_SLACK_BYTES,
                           &result->ppa_us, &result->dma_us,
                           &last_bytes[1]);
        if (ret != ESP_OK ||
            last_bytes[1] < BENCH_PAIR2_TIME2_HALF_VALID_BYTES) {
            ret = ret == ESP_OK ? ESP_ERR_INVALID_SIZE : ret;
            break;
        }

        ret = load_and_run(bs, bs_program_half4_compact_to_time2, half4,
                           BENCH_PAIR2_TIME2_STAGE_INPUT_BYTES, time2,
                           BENCH_PAIR2_TIME2_BLOCK_BYTES,
                           &result->ppa_us, &result->dma_us,
                           &last_bytes[2]);
        if (ret != ESP_OK ||
            last_bytes[2] < BENCH_PAIR2_TIME2_VALID_BYTES) {
            ret = ret == ESP_OK ? ESP_ERR_INVALID_SIZE : ret;
            break;
        }

        result->frames++;
        result->loads += BENCH_PAIR2_TIME2_PASS_COUNT;
        result->bytes_written += BENCH_PAIR2_TIME2_VALID_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    (void)esp_task_wdt_restart();

    if (result->frames != BENCH_TEST_FRAME_COUNT) {
        result->verify_failed = 1U;
    }

    if (ret == ESP_OK) {
        const uint32_t last_block =
            (BENCH_TEST_FRAME_COUNT - 1U) % input_block_count;
        const uint8_t *half4_expected =
            half4_expected_blocks +
            last_block * BENCH_PAIR2_TIME2_BLOCK_BYTES;
        const uint8_t *time2_expected =
            time2_expected_blocks +
            last_block * BENCH_PAIR2_TIME2_BLOCK_BYTES;
        const uint8_t *sample =
            sample_major_blocks +
            last_block * BENCH_PAIR2_TIME2_INPUT_BYTES;
        uint32_t bad_pair = 0U;
        uint32_t bad_word = 0U;
        uint64_t bad_actual64 = 0U;
        uint64_t bad_expected64 = 0U;

        if (!verify_valid_bytes("half4_compact", half4, half4_expected,
                                BENCH_PAIR2_TIME2_VALID_BYTES)) {
            result->verify_failed = 1U;
            ret = ESP_ERR_INVALID_RESPONSE;
        } else if (!verify_valid_bytes("pair2_time2", time2, time2_expected,
                                       BENCH_PAIR2_TIME2_VALID_BYTES)) {
            result->verify_failed = 1U;
            ret = ESP_ERR_INVALID_RESPONSE;
        } else if (!verify_pair2_time2_loads_against_sample_major(
                       time2, sample, &bad_pair, &bad_word, &bad_actual64,
                       &bad_expected64)) {
            printf("pair2_time2_load_verify_failed pair=%" PRIu32
                   " word=%" PRIu32 " actual=0x%016" PRIx64
                   " expected=0x%016" PRIx64 "\n",
                   bad_pair, bad_word, bad_actual64, bad_expected64);
            result->verify_failed = 1U;
            ret = ESP_ERR_INVALID_RESPONSE;
        }
    }

    result->checksum = checksum32(time2, BENCH_PAIR2_TIME2_VALID_BYTES);
    s_sink ^= result->checksum;
    return ret;
}

static esp_err_t run_pair2_time2_load_only_1s(uint8_t *pair2_time2_blocks,
                                              uint32_t block_count,
                                              bench_result_t *result)
{
    uint64_t acc = 0U;

    memset(result, 0, sizeof(*result));
    result->name = "pair2_time2_load_only";

    (void)esp_task_wdt_stop();
    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block_index = frame % block_count;
        const uint8_t *block =
            pair2_time2_blocks +
            block_index * BENCH_PAIR2_TIME2_BLOCK_BYTES;

        for (uint32_t word = 0; word < BENCH_WORD_COUNT; word++) {
            for (uint32_t pair2 = 0; pair2 < BENCH_PAIR_COUNT / 2U;
                 pair2++) {
                const pair2_time2_words_t words =
                    load_pair2_time2_pair_words(block, pair2, word);
                acc ^= words.even;
                acc ^= words.odd;
            }
        }
        result->frames++;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->encode_us = result->total_us;
    (void)esp_task_wdt_restart();

    result->loads = (uint64_t)result->frames * BENCH_PAIR_COUNT *
                    BENCH_WORD_COUNT;
    result->bytes_written = result->loads * sizeof(uint64_t);
    result->checksum = (uint32_t)acc ^ (uint32_t)(acc >> 32U);
    s_sink ^= acc;
    return ESP_OK;
}

void app_main(void)
{
    board_power_init();

    printf("la_encoder_p4_bs_loopback_pair2_time2 duration_us=%u"
           " frame_count=%u block_bytes=%u groups=%u samples=%u"
           " speed_opt=1 input=%s seed=0x%08x"
           " route=bs_loopback_pair2_time2 passes=%u"
           " input_bytes=%u input_guard=%u half_valid=%u valid=%u"
           " stage_input=%u block_out=%u"
           " chunks=%u half_chunk_bytes=%u word_chunks=%u\n",
           (unsigned)BENCH_TEST_DURATION_US,
           (unsigned)BENCH_TEST_FRAME_COUNT, BENCH_DMA_BLOCK_BYTES,
           BENCH_GROUP_COUNT, BENCH_SAMPLE_COUNT,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U,
           BENCH_PAIR2_TIME2_PASS_COUNT,
           BENCH_PAIR2_TIME2_INPUT_BYTES,
           BENCH_PAIR2_TIME2_INPUT_GUARD_BYTES,
           BENCH_PAIR2_TIME2_HALF_VALID_BYTES,
           BENCH_PAIR2_TIME2_VALID_BYTES,
           BENCH_PAIR2_TIME2_STAGE_INPUT_BYTES,
           BENCH_PAIR2_TIME2_BLOCK_BYTES,
           BENCH_PAIR2_TIME2_CHUNK_COUNT,
           BENCH_PAIR2_TIME2_HALF_CHUNK_BYTES,
           BENCH_PAIR2_TIME2_WORD_CHUNKS);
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
                                BENCH_PAIR2_TIME2_INPUT_BYTES *
                                    input_block_count,
                                MALLOC_CAP_INTERNAL |
                                    MALLOC_CAP_DMA |
                                    MALLOC_CAP_8BIT);
    uint8_t *half4_expected_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_PAIR2_TIME2_BLOCK_BYTES *
                                    input_block_count,
                                MALLOC_CAP_INTERNAL |
                                    MALLOC_CAP_DMA |
                                    MALLOC_CAP_8BIT);
    uint8_t *time2_expected_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_PAIR2_TIME2_BLOCK_BYTES *
                                    input_block_count,
                                MALLOC_CAP_INTERNAL |
                                    MALLOC_CAP_DMA |
                                    MALLOC_CAP_8BIT);
    uint8_t *half4 =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_PAIR2_TIME2_BLOCK_BYTES,
                                MALLOC_CAP_INTERNAL |
                                    MALLOC_CAP_DMA |
                                    MALLOC_CAP_8BIT);
    uint8_t *time2 =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_PAIR2_TIME2_BLOCK_BYTES,
                                MALLOC_CAP_INTERNAL |
                                    MALLOC_CAP_DMA |
                                    MALLOC_CAP_8BIT);
    if (sample_major_blocks == NULL || half4_expected_blocks == NULL ||
        time2_expected_blocks == NULL || half4 == NULL || time2 == NULL) {
        printf("alloc_failed sample=%p half4_exp=%p time2_exp=%p"
               " half4=%p time2=%p\n",
               sample_major_blocks, half4_expected_blocks,
               time2_expected_blocks, half4, time2);
        heap_caps_free(time2);
        heap_caps_free(half4);
        heap_caps_free(time2_expected_blocks);
        heap_caps_free(half4_expected_blocks);
        heap_caps_free(sample_major_blocks);
        return;
    }

    for (uint32_t block = 0; block < input_block_count; block++) {
        uint8_t *sample =
            sample_major_blocks +
            block * BENCH_PAIR2_TIME2_INPUT_BYTES;
        uint8_t *half4_expected =
            half4_expected_blocks +
            block * BENCH_PAIR2_TIME2_BLOCK_BYTES;
        uint8_t *time2_expected =
            time2_expected_blocks +
            block * BENCH_PAIR2_TIME2_BLOCK_BYTES;

        if (BENCH_INPUT_RANDOM) {
            fill_sample_major_random16(sample,
                                       BENCH_RANDOM_SEED + block * 0x10001U);
        } else {
            fill_sample_major_counter16(sample,
                                        block * BENCH_SAMPLE_COUNT);
        }
        memset(sample + BENCH_DMA_BLOCK_BYTES, 0,
               BENCH_PAIR2_TIME2_INPUT_GUARD_BYTES);
        fill_half4_compact_expected_from_sample_major(half4_expected,
                                                      sample);
        fill_pair2_time2_expected_from_sample_major(time2_expected, sample);
    }
    memset(half4, 0xA5, BENCH_PAIR2_TIME2_BLOCK_BYTES);
    memset(time2, 0xA5, BENCH_PAIR2_TIME2_BLOCK_BYTES);

    bitscrambler_handle_t bs = NULL;
    esp_err_t ret =
        bitscrambler_loopback_create(&bs, SOC_BITSCRAMBLER_ATTACH_GPSPI2,
                                     BENCH_PAIR2_TIME2_BLOCK_BYTES);
    printf("pair2_time2_bs_create ret=0x%x handle=%p attach=GPSPI2\n",
           (unsigned)ret, bs);
    if (ret != ESP_OK) {
        goto out_free;
    }

    bench_result_t repack_result;
    size_t last_bytes[3];
    ret = run_pair2_time2_repack_1s(bs, sample_major_blocks,
                                    half4_expected_blocks,
                                    time2_expected_blocks,
                                    input_block_count, half4, time2,
                                    &repack_result, last_bytes);
    printf("run_done name=pair2_time2_repack_3pass err=0x%x"
           " last_bytes_half0=%u last_bytes_half1=%u"
           " last_bytes_time2=%u\n",
           (unsigned)ret, (unsigned)last_bytes[0],
           (unsigned)last_bytes[1], (unsigned)last_bytes[2]);
    print_result(&repack_result);
    printf("complete_repack=%s verify=%" PRIu32
           " avg_ns_per_block=%" PRIu64
           " avg_program_load_ns_per_block=%" PRIu64
           " avg_bs_run_ns_per_pass=%" PRIu64 "\n",
           (ret == ESP_OK && repack_result.verify_failed == 0U) ?
               "ok" : "fail",
           repack_result.verify_failed,
           repack_result.frames != 0U ?
               (repack_result.total_us * 1000ULL) /
                   repack_result.frames : 0U,
           repack_result.frames != 0U ?
               (repack_result.ppa_us * 1000ULL) /
                   repack_result.frames : 0U,
           repack_result.frames != 0U ?
               (repack_result.dma_us * 1000ULL) /
                   (repack_result.frames *
                    BENCH_PAIR2_TIME2_PASS_COUNT) : 0U);

    bench_result_t load_result;
    esp_err_t load_ret =
        run_pair2_time2_load_only_1s(time2_expected_blocks,
                                     input_block_count, &load_result);
    printf("run_done name=pair2_time2_load_only err=0x%x\n",
           (unsigned)load_ret);
    print_result(&load_result);
    printf("complete_load=%s verify=%" PRIu32
           " avg_ns_per_block=%" PRIu64
           " avg_ns_per_pair_word=%" PRIu64
           " pair2_load_ops=%" PRIu64
           " u32_load_ops=%" PRIu64
           " sink=0x%016" PRIx64 "\n",
           (load_ret == ESP_OK && load_result.verify_failed == 0U) ?
               "ok" : "fail",
           load_result.verify_failed,
           load_result.frames != 0U ?
               (load_result.total_us * 1000ULL) /
                   load_result.frames : 0U,
           load_result.loads != 0U ?
               (load_result.total_us * 1000ULL) /
                   load_result.loads : 0U,
           (uint64_t)load_result.frames * (BENCH_PAIR_COUNT / 2U) *
               BENCH_WORD_COUNT,
           (uint64_t)load_result.frames * (BENCH_PAIR_COUNT / 2U) *
               BENCH_WORD_COUNT * 4ULL,
           s_sink);

out_free:
    if (bs != NULL) {
        bitscrambler_free(bs);
    }
    heap_caps_free(time2);
    heap_caps_free(half4);
    heap_caps_free(time2_expected_blocks);
    heap_caps_free(half4_expected_blocks);
    heap_caps_free(sample_major_blocks);
}
