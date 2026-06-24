#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "driver/bitscrambler.h"
#include "driver/bitscrambler_loopback.h"
#include "esp_heap_caps.h"
#include "esp_private/esp_task_wdt.h"
#include "esp_timer.h"
#include "hal/bitscrambler_peri_select.h"

BITSCRAMBLER_PROGRAM(bs_program_pair0_16ch_4s_pair_major,
                     "bs_pair0_16ch_4s_pair_major");
BITSCRAMBLER_PROGRAM(bs_program_pair1_16ch_4s_pair_major,
                     "bs_pair1_16ch_4s_pair_major");
BITSCRAMBLER_PROGRAM(bs_program_pair2_16ch_4s_pair_major,
                     "bs_pair2_16ch_4s_pair_major");
BITSCRAMBLER_PROGRAM(bs_program_pair3_16ch_4s_pair_major,
                     "bs_pair3_16ch_4s_pair_major");
BITSCRAMBLER_PROGRAM(bs_program_pair4_16ch_4s_pair_major,
                     "bs_pair4_16ch_4s_pair_major");
BITSCRAMBLER_PROGRAM(bs_program_pair5_16ch_4s_pair_major,
                     "bs_pair5_16ch_4s_pair_major");
BITSCRAMBLER_PROGRAM(bs_program_pair6_16ch_4s_pair_major,
                     "bs_pair6_16ch_4s_pair_major");
BITSCRAMBLER_PROGRAM(bs_program_pair7_16ch_4s_pair_major,
                     "bs_pair7_16ch_4s_pair_major");

#define BENCH_BS_INPUT_GUARD_BYTES 8U
#define BENCH_BS_INPUT_BYTES (BENCH_DMA_BLOCK_BYTES + BENCH_BS_INPUT_GUARD_BYTES)
#define BENCH_PAIR_MAJOR_ROW_SLACK_BYTES BENCH_CACHE_LINE_SIZE
#define BENCH_PAIR_MAJOR_ROW_STRIDE \
    (BENCH_GROUP_COUNT + BENCH_PAIR_MAJOR_ROW_SLACK_BYTES)
#define BENCH_PAIR_MAJOR_BYTES \
    (BENCH_PAIR_COUNT * BENCH_PAIR_MAJOR_ROW_STRIDE)

static const uint8_t *const s_pair_programs[BENCH_PAIR_COUNT] = {
    bs_program_pair0_16ch_4s_pair_major,
    bs_program_pair1_16ch_4s_pair_major,
    bs_program_pair2_16ch_4s_pair_major,
    bs_program_pair3_16ch_4s_pair_major,
    bs_program_pair4_16ch_4s_pair_major,
    bs_program_pair5_16ch_4s_pair_major,
    bs_program_pair6_16ch_4s_pair_major,
    bs_program_pair7_16ch_4s_pair_major,
};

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

static void fill_pair_major_expected_from_sample_major(uint8_t *dst,
                                                       const uint8_t *sample)
{
    memset(dst, 0xCD, BENCH_PAIR_MAJOR_BYTES);
    for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
        uint16_t sample_words[4];
        for (uint32_t s = 0; s < 4U; s++) {
            const uint32_t sample_index = group * 4U + s;
            sample_words[s] = rd_u16_le(sample + sample_index * 2U);
        }
        for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
            dst[pair * BENCH_PAIR_MAJOR_ROW_STRIDE + group] =
                pack_pair_byte_from_samples(sample_words, pair);
        }
    }
}

static bool verify_pair_major_rows(const uint8_t *actual,
                                   const uint8_t *expected,
                                   uint32_t *bad_pair,
                                   uint32_t *bad_group,
                                   uint8_t *bad_actual,
                                   uint8_t *bad_expected)
{
    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        const uint8_t *actual_row =
            actual + pair * BENCH_PAIR_MAJOR_ROW_STRIDE;
        const uint8_t *expected_row =
            expected + pair * BENCH_PAIR_MAJOR_ROW_STRIDE;
        for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
            if (actual_row[group] != expected_row[group]) {
                *bad_pair = pair;
                *bad_group = group;
                *bad_actual = actual_row[group];
                *bad_expected = expected_row[group];
                return false;
            }
        }
    }
    return true;
}

static esp_err_t run_pair_major8_1s(bitscrambler_handle_t bs,
                                    uint8_t *sample_major_blocks,
                                    uint8_t *expected_blocks,
                                    uint32_t input_block_count,
                                    uint8_t *pair_major_out,
                                    bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = "bs_loopback_pair_major8";

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("bs_pair_major8_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    }
    printf("bs_pair_major8_markers run_gpio=%d run_mask=0x%08" PRIx32
           " cache_gpio=%d cache_mask=0x%08" PRIx32
           " encode_gpio=%d encode_mask=0x%08" PRIx32
           " dma_gpio=%d dma_mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("bs_pair_major8_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    uint32_t last_block = 0U;
    uint64_t load_us = 0U;
    uint64_t run_us = 0U;
    size_t last_bytes_written[BENCH_PAIR_COUNT] = {0};
    esp_err_t ret = ESP_OK;

    (void)esp_task_wdt_stop();
    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block = frame % input_block_count;
        uint8_t *input = sample_major_blocks + block * BENCH_BS_INPUT_BYTES;

        bench_pipeline_marker_set(markers.ppa_mask);
        for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
            uint8_t *row_out =
                pair_major_out + pair * BENCH_PAIR_MAJOR_ROW_STRIDE;
            size_t bytes_written = 0U;

            int64_t phase_start = esp_timer_get_time();
            ret = bitscrambler_load_program(bs, s_pair_programs[pair]);
            load_us += (uint64_t)(esp_timer_get_time() - phase_start);
            if (ret != ESP_OK) {
                bench_pipeline_marker_clear(markers.ppa_mask);
                printf("bs_pair_major8_load_failed frame=%" PRIu32
                       " block=%" PRIu32 " pair=%" PRIu32 " ret=0x%x\n",
                       frame, block, pair, (unsigned)ret);
                goto out;
            }

            phase_start = esp_timer_get_time();
            ret = bitscrambler_loopback_run(bs, input, BENCH_BS_INPUT_BYTES,
                                            row_out,
                                            BENCH_PAIR_MAJOR_ROW_STRIDE,
                                            &bytes_written);
            run_us += (uint64_t)(esp_timer_get_time() - phase_start);
            last_bytes_written[pair] = bytes_written;
            if (ret != ESP_OK) {
                bench_pipeline_marker_clear(markers.ppa_mask);
                printf("bs_pair_major8_run_failed frame=%" PRIu32
                       " block=%" PRIu32 " pair=%" PRIu32
                       " ret=0x%x bytes_written=%u\n",
                       frame, block, pair, (unsigned)ret,
                       (unsigned)bytes_written);
                goto out;
            }
            if (bytes_written < BENCH_GROUP_COUNT) {
                bench_pipeline_marker_clear(markers.ppa_mask);
                printf("bs_pair_major8_len_mismatch frame=%" PRIu32
                       " block=%" PRIu32 " pair=%" PRIu32
                       " bytes_written=%u min_expected=%u\n",
                       frame, block, pair, (unsigned)bytes_written,
                       (unsigned)BENCH_GROUP_COUNT);
                ret = ESP_ERR_INVALID_SIZE;
                goto out;
            }
        }
        bench_pipeline_marker_clear(markers.ppa_mask);

        last_block = block;
        result->frames++;
        result->loads += BENCH_PAIR_COUNT;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }

    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    result->ppa_us = load_us;
    result->dma_us = run_us;
    printf("bs_pair_major8_last_bytes_written");
    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        printf(" p%" PRIu32 "=%u", pair,
               (unsigned)last_bytes_written[pair]);
    }
    printf(" row_stride=%u valid_row_bytes=%u row_slack=%u\n",
           BENCH_PAIR_MAJOR_ROW_STRIDE, BENCH_GROUP_COUNT,
           BENCH_PAIR_MAJOR_ROW_SLACK_BYTES);
    printf("bs_pair_major8_phase_us load=%" PRIu64 " run=%" PRIu64
           " total=%" PRIu64 "\n",
           load_us, run_us, result->total_us);

out:
    (void)esp_task_wdt_restart();
    result->checksum = checksum32(pair_major_out, BENCH_PAIR_MAJOR_BYTES);

    uint32_t bad_pair = 0U;
    uint32_t bad_group = 0U;
    uint8_t bad_actual = 0U;
    uint8_t bad_expected = 0U;
    const uint8_t *expected =
        expected_blocks + last_block * BENCH_PAIR_MAJOR_BYTES;
    if (ret == ESP_OK &&
        !verify_pair_major_rows(pair_major_out, expected, &bad_pair,
                                &bad_group, &bad_actual, &bad_expected)) {
        printf("bs_pair_major8_verify_failed pair=%" PRIu32
               " group=%" PRIu32 " actual=0x%02x expected=0x%02x\n",
               bad_pair, bad_group, bad_actual, bad_expected);
        result->verify_failed = 1U;
        ret = ESP_ERR_INVALID_RESPONSE;
    }

    bench_pipeline_markers_release(&markers);
    return ret;
}

void app_main(void)
{
    board_power_init();

    printf("la_encoder_p4_bs_loopback_pair_major8 duration_us=%u"
           " frame_count=%u block_bytes=%u groups=%u samples=%u"
           " speed_opt=1 input=%s seed=0x%08x route=bs_loopback_pair_major8"
           " passes=8 sample_major_in=1 pair_major_out=1"
           " loopback_input_bytes=%u guard_bytes=%u"
           " row_stride=%u row_valid=%u row_slack=%u output_bytes=%u\n",
           (unsigned)BENCH_TEST_DURATION_US,
           (unsigned)BENCH_TEST_FRAME_COUNT, BENCH_DMA_BLOCK_BYTES,
           BENCH_GROUP_COUNT, BENCH_SAMPLE_COUNT,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U,
           BENCH_BS_INPUT_BYTES, BENCH_BS_INPUT_GUARD_BYTES,
           BENCH_PAIR_MAJOR_ROW_STRIDE, BENCH_GROUP_COUNT,
           BENCH_PAIR_MAJOR_ROW_SLACK_BYTES, BENCH_PAIR_MAJOR_BYTES);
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
                                BENCH_BS_INPUT_BYTES * input_block_count,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    uint8_t *expected_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_PAIR_MAJOR_BYTES * input_block_count,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    uint8_t *pair_major_out =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_PAIR_MAJOR_BYTES,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    if (sample_major_blocks == NULL || expected_blocks == NULL ||
        pair_major_out == NULL) {
        printf("alloc_failed sample=%p expected=%p out=%p\n",
               sample_major_blocks, expected_blocks, pair_major_out);
        heap_caps_free(pair_major_out);
        heap_caps_free(expected_blocks);
        heap_caps_free(sample_major_blocks);
        return;
    }

    for (uint32_t block = 0; block < input_block_count; block++) {
        uint8_t *sample =
            sample_major_blocks + block * BENCH_BS_INPUT_BYTES;
        uint8_t *expected =
            expected_blocks + block * BENCH_PAIR_MAJOR_BYTES;
        if (BENCH_INPUT_RANDOM) {
            fill_sample_major_random16(sample,
                                       BENCH_RANDOM_SEED + block * 0x10001U);
        } else {
            fill_sample_major_counter16(sample,
                                        block * BENCH_SAMPLE_COUNT);
        }
        memset(sample + BENCH_DMA_BLOCK_BYTES, 0,
               BENCH_BS_INPUT_GUARD_BYTES);
        fill_pair_major_expected_from_sample_major(expected, sample);
    }
    memset(pair_major_out, 0xA5, BENCH_PAIR_MAJOR_BYTES);

    bitscrambler_handle_t bs = NULL;
    esp_err_t ret =
        bitscrambler_loopback_create(&bs, SOC_BITSCRAMBLER_ATTACH_GPSPI2,
                                     BENCH_BS_INPUT_BYTES);
    printf("bs_pair_major8_create ret=0x%x handle=%p attach=GPSPI2\n",
           (unsigned)ret, bs);
    if (ret != ESP_OK) {
        heap_caps_free(pair_major_out);
        heap_caps_free(expected_blocks);
        heap_caps_free(sample_major_blocks);
        return;
    }

    bench_result_t result;
    ret = run_pair_major8_1s(bs, sample_major_blocks, expected_blocks,
                             input_block_count, pair_major_out, &result);
    printf("run_done name=bs_loopback_pair_major8 err=0x%x\n",
           (unsigned)ret);
    print_result(&result);
    const uint64_t avg_ns =
        result.frames != 0U ?
            (result.total_us * 1000ULL) / result.frames :
            0ULL;
    const uint64_t avg_run_ns =
        result.loads != 0U ? (result.dma_us * 1000ULL) / result.loads : 0ULL;
    const uint64_t avg_load_ns =
        result.loads != 0U ? (result.ppa_us * 1000ULL) / result.loads : 0ULL;
    printf("complete=%s verify=%" PRIu32 " avg_ns_per_block=%" PRIu64
           " avg_run_ns_per_pass=%" PRIu64
           " avg_load_ns_per_pass=%" PRIu64
           " sink=0x%016" PRIx64 "\n",
           (ret == ESP_OK && result.verify_failed == 0U) ? "ok" : "fail",
           result.verify_failed, avg_ns, avg_run_ns, avg_load_ns, s_sink);

    bitscrambler_free(bs);
    heap_caps_free(pair_major_out);
    heap_caps_free(expected_blocks);
    heap_caps_free(sample_major_blocks);
}
