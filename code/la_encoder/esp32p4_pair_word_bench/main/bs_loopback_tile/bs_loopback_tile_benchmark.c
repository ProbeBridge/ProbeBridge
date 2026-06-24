#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "driver/bitscrambler.h"
#include "driver/bitscrambler_loopback.h"
#include "esp_heap_caps.h"
#include "esp_private/esp_task_wdt.h"
#include "esp_timer.h"
#include "hal/bitscrambler_peri_select.h"

BITSCRAMBLER_PROGRAM(bs_loopback_program_16ch_4s_pair_bytes,
                     "bs_loopback_16ch_4s_pair_bytes");

#define BENCH_BS_INPUT_GUARD_BYTES 8U
#define BENCH_BS_INPUT_BYTES (BENCH_DMA_BLOCK_BYTES + BENCH_BS_INPUT_GUARD_BYTES)
#define BENCH_BS_OUTPUT_SLACK_BYTES BENCH_CACHE_LINE_SIZE
#define BENCH_BS_OUTPUT_BYTES (BENCH_DMA_BLOCK_BYTES + BENCH_BS_OUTPUT_SLACK_BYTES)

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

static bool verify_bytes(const uint8_t *actual,
                         const uint8_t *expected,
                         uint32_t len,
                         uint32_t *bad_offset,
                         uint8_t *bad_actual,
                         uint8_t *bad_expected)
{
    for (uint32_t i = 0; i < len; i++) {
        if (actual[i] != expected[i]) {
            *bad_offset = i;
            *bad_actual = actual[i];
            *bad_expected = expected[i];
            return false;
        }
    }
    return true;
}

static esp_err_t run_bs_loopback_1s(bitscrambler_handle_t bs,
                                    uint8_t *sample_major_blocks,
                                    uint8_t *expected_blocks,
                                    uint32_t input_block_count,
                                    uint8_t *loopback_out,
                                    bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = "bs_loopback_16ch_4s_pair_bytes";

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("bs_loopback_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    }
    printf("bs_loopback_markers run_gpio=%d run_mask=0x%08" PRIx32
           " cache_gpio=%d cache_mask=0x%08" PRIx32
           " encode_gpio=%d encode_mask=0x%08" PRIx32
           " dma_gpio=%d dma_mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("bs_loopback_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    uint32_t last_block = 0U;
    size_t bytes_written = 0U;
    size_t last_bytes_written = 0U;
    esp_err_t ret = ESP_OK;

    (void)esp_task_wdt_stop();
    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block = frame % input_block_count;
        uint8_t *input = sample_major_blocks + block * BENCH_BS_INPUT_BYTES;

        bench_pipeline_marker_set(markers.ppa_mask);
        ret = bitscrambler_loopback_run(bs, input, BENCH_BS_INPUT_BYTES,
                                        loopback_out, BENCH_BS_OUTPUT_BYTES,
                                        &bytes_written);
        bench_pipeline_marker_clear(markers.ppa_mask);
        if (ret != ESP_OK) {
            printf("bs_loopback_run_failed frame=%" PRIu32
                   " block=%" PRIu32 " ret=0x%x bytes_written=%u\n",
                   frame, block, (unsigned)ret, (unsigned)bytes_written);
            goto out;
        }
        last_bytes_written = bytes_written;
        if (bytes_written < BENCH_DMA_BLOCK_BYTES) {
            printf("bs_loopback_len_mismatch frame=%" PRIu32
                   " block=%" PRIu32 " bytes_written=%u min_expected=%u\n",
                   frame, block, (unsigned)bytes_written,
                   (unsigned)BENCH_DMA_BLOCK_BYTES);
            ret = ESP_ERR_INVALID_SIZE;
            goto out;
        }

        last_block = block;
        result->frames++;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->dma_us = result->total_us;
    printf("bs_loopback_last_bytes_written=%u output_bytes=%u slack_bytes=%u\n",
           (unsigned)last_bytes_written, BENCH_BS_OUTPUT_BYTES,
           BENCH_BS_OUTPUT_SLACK_BYTES);

out:
    (void)esp_task_wdt_restart();
    result->checksum = checksum32(loopback_out, BENCH_DMA_BLOCK_BYTES);

    uint32_t bad_offset = 0U;
    uint8_t bad_actual = 0U;
    uint8_t bad_expected = 0U;
    const uint8_t *expected =
        expected_blocks + last_block * BENCH_DMA_BLOCK_BYTES;
    if (ret == ESP_OK &&
        !verify_bytes(loopback_out, expected, BENCH_DMA_BLOCK_BYTES,
                      &bad_offset, &bad_actual, &bad_expected)) {
        printf("bs_loopback_verify_failed offset=%" PRIu32
               " group=%" PRIu32 " pair=%" PRIu32
               " actual=0x%02x expected=0x%02x\n",
               bad_offset, bad_offset / BENCH_PAIR_COUNT,
               bad_offset % BENCH_PAIR_COUNT, bad_actual, bad_expected);
        result->verify_failed = 1U;
        ret = ESP_ERR_INVALID_RESPONSE;
    }

    bench_pipeline_markers_release(&markers);
    return ret;
}

void app_main(void)
{
    board_power_init();

    printf("la_encoder_p4_bs_loopback_tile duration_us=%u frame_count=%u"
           " block_bytes=%u groups=%u samples=%u speed_opt=1"
           " input=%s seed=0x%08x route=bs_loopback_tile"
           " tile_groups=1 sample_major_in=1 pair_byte_out=1"
           " loopback_input_bytes=%u guard_bytes=%u"
           " loopback_output_bytes=%u output_slack_bytes=%u\n",
           (unsigned)BENCH_TEST_DURATION_US, (unsigned)BENCH_TEST_FRAME_COUNT,
           BENCH_DMA_BLOCK_BYTES, BENCH_GROUP_COUNT, BENCH_SAMPLE_COUNT,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U,
           BENCH_BS_INPUT_BYTES, BENCH_BS_INPUT_GUARD_BYTES,
           BENCH_BS_OUTPUT_BYTES, BENCH_BS_OUTPUT_SLACK_BYTES);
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
                                BENCH_DMA_BLOCK_BYTES * input_block_count,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    uint8_t *loopback_out =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_BS_OUTPUT_BYTES,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    if (sample_major_blocks == NULL || expected_blocks == NULL ||
        loopback_out == NULL) {
        printf("alloc_failed sample=%p expected=%p out=%p\n",
               sample_major_blocks, expected_blocks, loopback_out);
        heap_caps_free(loopback_out);
        heap_caps_free(expected_blocks);
        heap_caps_free(sample_major_blocks);
        return;
    }

    for (uint32_t block = 0; block < input_block_count; block++) {
        uint8_t *sample =
            sample_major_blocks + block * BENCH_BS_INPUT_BYTES;
        uint8_t *expected =
            expected_blocks + block * BENCH_DMA_BLOCK_BYTES;
        if (BENCH_INPUT_RANDOM) {
            fill_sample_major_random16(sample,
                                       BENCH_RANDOM_SEED + block * 0x10001U);
            fill_repacked_random16(expected,
                                   BENCH_RANDOM_SEED + block * 0x10001U);
        } else {
            fill_sample_major_counter16(sample,
                                        block * BENCH_SAMPLE_COUNT);
            fill_repacked_counter16(expected,
                                    block * BENCH_SAMPLE_COUNT);
        }
        memset(sample + BENCH_DMA_BLOCK_BYTES, 0,
               BENCH_BS_INPUT_GUARD_BYTES);
    }
    memset(loopback_out, 0xA5, BENCH_BS_OUTPUT_BYTES);

    bitscrambler_handle_t bs = NULL;
    esp_err_t ret =
        bitscrambler_loopback_create(&bs, SOC_BITSCRAMBLER_ATTACH_GPSPI2,
                                     BENCH_BS_OUTPUT_BYTES);
    printf("bs_loopback_create ret=0x%x handle=%p attach=GPSPI2\n",
           (unsigned)ret, bs);
    if (ret == ESP_OK) {
        ret = bitscrambler_load_program(
            bs, bs_loopback_program_16ch_4s_pair_bytes);
        printf("bs_loopback_load_program ret=0x%x\n", (unsigned)ret);
    }
    if (ret != ESP_OK) {
        if (bs != NULL) {
            bitscrambler_free(bs);
        }
        heap_caps_free(loopback_out);
        heap_caps_free(expected_blocks);
        heap_caps_free(sample_major_blocks);
        return;
    }

    bench_result_t result;
    ret = run_bs_loopback_1s(bs, sample_major_blocks, expected_blocks,
                             input_block_count, loopback_out, &result);
    printf("run_done name=bs_loopback_16ch_4s_pair_bytes err=0x%x\n",
           (unsigned)ret);
    print_result(&result);
    const uint64_t avg_ns =
        result.frames != 0U ?
            (result.total_us * 1000ULL) / result.frames :
            0ULL;
    printf("complete=%s verify=%" PRIu32 " avg_ns_per_block=%" PRIu64
           " sink=0x%016" PRIx64 "\n",
           (ret == ESP_OK && result.verify_failed == 0U) ? "ok" : "fail",
           result.verify_failed, avg_ns, s_sink);

    bitscrambler_free(bs);
    heap_caps_free(loopback_out);
    heap_caps_free(expected_blocks);
    heap_caps_free(sample_major_blocks);
}
