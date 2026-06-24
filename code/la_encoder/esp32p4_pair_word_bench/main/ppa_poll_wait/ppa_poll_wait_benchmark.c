#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

/*
 * Actual RGB565 PPA route:
 *
 *   out[((group % BENCH_RGB565_GROUPS_PER_ROW) * BENCH_RGB565_PAIR2_COUNT +
 *        pair2) * BENCH_RGB565_OUT_WIDTH * 2 +
 *       (group / BENCH_RGB565_GROUPS_PER_ROW) * 2] =
 *       raw[group * BENCH_PAIR_COUNT + pair2 * 2]
 *
 * The adjacent byte in the RGB565 pixel carries pair2 * 2 + 1. This is a
 * verified pair2-major/row-lane layout, not the folded Gray8 time-contiguous
 * row layout assumed by ppa_pair_contiguous_benchmark.c.
 */
typedef struct {
    atomic_uint done_count;
} ppa_poll_wait_ctx_t;

static bool ppa_poll_done_callback(ppa_client_handle_t ppa_client,
                                   ppa_event_data_t *event_data,
                                   void *user_data)
{
    (void)ppa_client;
    (void)event_data;
    ppa_poll_wait_ctx_t *ctx = (ppa_poll_wait_ctx_t *)user_data;
    if (ctx != NULL) {
        atomic_fetch_add_explicit(&ctx->done_count, 1U, memory_order_release);
    }
    return false;
}

static esp_err_t ppa_rgb565_poll_wait(uint32_t expected_done,
                                      ppa_poll_wait_ctx_t *ctx)
{
    if (ctx == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    while (atomic_load_explicit(&ctx->done_count, memory_order_acquire) <
           expected_done) {
    }
    return ESP_OK;
}

static esp_err_t run_1s_ppa_rgb565_poll_wait(
    const char *name,
    ppa_client_handle_t ppa_client,
    ppa_poll_wait_ctx_t *poll_ctx,
    const bench_ppa_transpose_result_t *ppa_config,
    const uint8_t *raw_input_blocks,
    uint32_t raw_input_count,
    uint8_t *ppa_output0,
    uint8_t *ppa_output1,
    bench_result_t *result)
{
    if (raw_input_count == 0U || ppa_client == NULL || poll_ctx == NULL ||
        ppa_config == NULL || !ppa_config->valid || ppa_output0 == NULL ||
        ppa_output1 == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = name;
    atomic_store_explicit(&poll_ctx->done_count, 0U, memory_order_release);

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("ppa_poll_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    }
    printf("ppa_poll_markers poll_gpio=%d poll_mask=0x%08" PRIx32
           " submit_gpio=%d submit_mask=0x%08" PRIx32
           " encode_gpio=%d encode_mask=0x%08" PRIx32
           " dma_gpio=%d dma_mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("ppa_poll_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    uint8_t *ppa_outputs[BENCH_PPA_QUEUE_DEPTH] = {
        ppa_output0,
        ppa_output1,
    };
    const uint8_t *last_raw = raw_input_blocks;
    uint8_t *last_output = ppa_outputs[0];
    esp_err_t ret = ESP_OK;

    const int64_t total_start = esp_timer_get_time();
    uint32_t submitted = 0U;
    uint32_t completed = 0U;
    uint32_t pending_head = 0U;
    uint32_t pending_count = 0U;
    const uint8_t *pending_raw[BENCH_PPA_QUEUE_DEPTH] = {0};
    uint8_t *pending_output[BENCH_PPA_QUEUE_DEPTH] = {0};

    while (completed < BENCH_TEST_FRAME_COUNT) {
        while (pending_count < BENCH_PPA_QUEUE_DEPTH &&
               submitted < BENCH_TEST_FRAME_COUNT) {
            const uint32_t pending_tail =
                (pending_head + pending_count) % BENCH_PPA_QUEUE_DEPTH;
            const uint8_t *raw =
                raw_input_blocks +
                (submitted % raw_input_count) * BENCH_DMA_BLOCK_BYTES;
            uint8_t *out = ppa_outputs[submitted % BENCH_PPA_QUEUE_DEPTH];

            bench_pipeline_marker_set(markers.cache_mask);
            ret = ppa_rgb565_submit_native_to_pair2_major_user_data(
                ppa_client, raw, out, ppa_config, poll_ctx, NULL);
            bench_pipeline_marker_clear(markers.cache_mask);
            if (ret != ESP_OK) {
                goto out;
            }

            pending_raw[pending_tail] = raw;
            pending_output[pending_tail] = out;
            pending_count++;
            submitted++;
        }

        bench_pipeline_marker_set(markers.ppa_mask);
        ret = ppa_rgb565_poll_wait(completed + 1U, poll_ctx);
        bench_pipeline_marker_clear(markers.ppa_mask);
        if (ret != ESP_OK) {
            goto out;
        }

        last_raw = pending_raw[pending_head];
        last_output = pending_output[pending_head];
        pending_head = (pending_head + 1U) % BENCH_PPA_QUEUE_DEPTH;
        pending_count--;

        result->frames++;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
        completed++;
    }

    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    result->ppa_us = result->total_us;
    result->checksum = checksum32(last_output, BENCH_DMA_BLOCK_BYTES);

    uint32_t bad_pair2 = 0U;
    uint32_t bad_group = 0U;
    uint16_t actual = 0U;
    uint16_t expected = 0U;
    result->verify_failed =
        verify_pair2_major_rgb565_layout(last_raw, last_output, &bad_pair2,
                                         &bad_group, &actual, &expected) ?
            0U :
            1U;
    if (result->verify_failed != 0U) {
        printf("ppa_poll_verify_failed bad_pair2=%" PRIu32
               " bad_group=%" PRIu32 " actual=0x%04x expected=0x%04x\n",
               bad_pair2, bad_group, actual, expected);
    }

out:
    bench_pipeline_markers_release(&markers);
    return ret;
}

void app_main(void)
{
    board_power_init();

    uint8_t *raw_sample_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_DMA_BLOCK_BYTES *
                                    BENCH_RAW_SAMPLE_BLOCK_COUNT,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);
    ppa_poll_wait_ctx_t poll_ctx = {0};

    printf("la_encoder_p4_rgb565_ppa_poll_wait duration_us=%u frame_count=%u"
           " block_bytes=%u raw_blocks=%u input_blocks=%u"
           " output_blocks=%u/%u groups=%u words_per_pair=%u"
           " rgb565_groups_per_row=%u ppa_out=%ux%u row_lanes=%u"
           " row_words=%u ppa_queue_depth=%u"
           " speed_opt=1 phase_timing=%u input=%s seed=0x%08x"
           " token_mixed=%u route=ppa_poll_wait"
           " layout=rgb565_pair2_major_row_lanes\n",
           (unsigned)BENCH_TEST_DURATION_US, (unsigned)BENCH_TEST_FRAME_COUNT,
           BENCH_DMA_BLOCK_BYTES, BENCH_RAW_SAMPLE_BLOCK_COUNT,
           BENCH_PPA_INPUT_BLOCK_COUNT, BENCH_PPA_OUTPUT0_BLOCK_INDEX,
           BENCH_PPA_OUTPUT1_BLOCK_INDEX, BENCH_GROUP_COUNT, BENCH_WORD_COUNT,
           BENCH_RGB565_GROUPS_PER_ROW, BENCH_RGB565_OUT_WIDTH,
           BENCH_RGB565_OUT_HEIGHT, BENCH_PPA_ROW_LANE_COUNT,
           BENCH_PPA_ROW_WORD_COUNT, BENCH_PPA_QUEUE_DEPTH,
           BENCH_MEASURE_PHASE_TIMING,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U,
           BENCH_ENCODER_TOKEN_MIXED);
    printf("heap internal_free=%u psram_free=%u psram_largest=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM |
                                                      MALLOC_CAP_8BIT));

    if (raw_sample_blocks == NULL) {
        printf("alloc_failed raw_blocks=%p\n", raw_sample_blocks);
        return;
    }

    uint8_t *raw_input_blocks = raw_sample_blocks;
    uint8_t *raw_sample_2pair_block0 =
        raw_sample_blocks +
        BENCH_PPA_OUTPUT0_BLOCK_INDEX * BENCH_DMA_BLOCK_BYTES;
    uint8_t *raw_sample_2pair_block1 =
        raw_sample_blocks +
        BENCH_PPA_OUTPUT1_BLOCK_INDEX * BENCH_DMA_BLOCK_BYTES;
    for (uint32_t block = 0; block < BENCH_PPA_INPUT_BLOCK_COUNT; block++) {
        uint8_t *raw = raw_input_blocks + block * BENCH_DMA_BLOCK_BYTES;
        if (BENCH_INPUT_RANDOM) {
            fill_repacked_random16(raw, BENCH_RANDOM_SEED + block * 0x10001U);
        } else {
            fill_repacked_counter16(raw, block * BENCH_SAMPLE_COUNT);
        }
    }

    bench_ppa_transpose_result_t ppa_result;
    esp_err_t ppa_ret = ppa_rgb565_probe_native_to_pair2_major(
        raw_input_blocks, raw_sample_2pair_block0, &ppa_result);
    printf("ppa_rgb565_selected ret=0x%x valid=%u rotation=%s"
           " mirror_x=%u mirror_y=%u ppa_us=%" PRIu64 "\n",
           (unsigned)ppa_ret, ppa_result.valid,
           ppa_rotation_name(ppa_result.rotation), ppa_result.mirror_x,
           ppa_result.mirror_y, ppa_result.ppa_us);
    if (ppa_ret != ESP_OK || !ppa_result.valid) {
        printf("ppa_rgb565_failed\n");
        return;
    }

    ppa_client_handle_t ppa_client = NULL;
    ppa_client_config_t ppa_client_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = BENCH_PPA_QUEUE_DEPTH,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    esp_err_t ret = ppa_register_client(&ppa_client_config, &ppa_client);
    if (ret != ESP_OK) {
        printf("ppa_register_failed err=0x%x\n", (unsigned)ret);
        return;
    }
    const ppa_event_callbacks_t ppa_callbacks = {
        .on_trans_done = ppa_poll_done_callback,
    };
    ret = ppa_client_register_event_callbacks(ppa_client, &ppa_callbacks);
    if (ret != ESP_OK) {
        printf("ppa_callback_register_failed err=0x%x\n", (unsigned)ret);
        return;
    }

    bench_result_t ppa_result_stats;
    ret = run_1s_ppa_rgb565_poll_wait(
        "ppa_rgb565_poll_wait", ppa_client, &poll_ctx, &ppa_result,
        raw_input_blocks, BENCH_PPA_INPUT_BLOCK_COUNT, raw_sample_2pair_block0,
        raw_sample_2pair_block1, &ppa_result_stats);
    printf("run_done name=ppa_rgb565_poll_wait err=0x%x\n", (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&ppa_result_stats);
    }

    printf("complete=%s verify=%" PRIu32
           " done_count=%u sink=0x%016" PRIx64 "\n",
           (ret == ESP_OK && ppa_result_stats.verify_failed == 0U) ? "ok" :
                                                                      "fail",
           ppa_result_stats.verify_failed,
           atomic_load_explicit(&poll_ctx.done_count, memory_order_acquire),
           s_sink);

    (void)ppa_unregister_client(ppa_client);
    heap_caps_free(raw_sample_blocks);
}
