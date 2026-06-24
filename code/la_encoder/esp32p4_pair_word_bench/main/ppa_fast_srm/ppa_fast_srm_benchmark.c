#include <inttypes.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "dma2d_priv.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "hal/dma2d_ll.h"
#include "hal/ppa_ll.h"
#include "soc/dma2d_channel.h"

typedef struct {
    dma2d_pool_handle_t pool;
    dma2d_channel_handle_t tx_chan;
    dma2d_channel_handle_t rx_chan;
    dma2d_descriptor_t *tx_desc;
    dma2d_descriptor_t *rx_desc;
    uint8_t *tx_desc_mem;
    uint8_t *rx_desc_mem;
    uint8_t *trans_mem;
    dma2d_trans_config_t trans_config;
    int tx_id;
    int rx_id;
    uint32_t ppa_block_h;
    uint32_t ppa_block_v;
    ppa_srm_rotation_angle_t rotation;
    bool mirror_x;
    bool mirror_y;
    atomic_uint done_count;
} ppa_fast_srm_ctx_t;

static void cache_msync_range_local(const void *addr, uint32_t len, int flags)
{
    const uintptr_t start =
        (uintptr_t)addr & ~(uintptr_t)(BENCH_CACHE_LINE_SIZE - 1U);
    const uintptr_t end =
        ((uintptr_t)addr + (uintptr_t)len +
         (uintptr_t)BENCH_CACHE_LINE_SIZE - 1U) &
        ~(uintptr_t)(BENCH_CACHE_LINE_SIZE - 1U);

    if (end > start) {
        (void)esp_cache_msync((void *)start, (size_t)(end - start), flags);
    }
}

static void fill_srm_tx_desc(dma2d_descriptor_t *desc, const uint8_t *raw)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = BENCH_RGB565_IN_HEIGHT;
    desc->hb_length = BENCH_RGB565_IN_WIDTH_PIXELS;
    desc->dma2d_en = 1U;
    desc->suc_eof = 1U;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->va_size = BENCH_RGB565_IN_HEIGHT;
    desc->ha_length = BENCH_RGB565_IN_WIDTH_PIXELS;
    desc->pbyte = DMA2D_DESCRIPTOR_PBYTE_2B0_PER_PIXEL;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = (void *)raw;
    desc->next = NULL;
}

static void fill_srm_rx_desc(dma2d_descriptor_t *desc, uint8_t *pair2_major)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = 2U;
    desc->hb_length = 2U;
    desc->dma2d_en = 1U;
    desc->suc_eof = 1U;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->va_size = BENCH_RGB565_OUT_HEIGHT;
    desc->ha_length = BENCH_RGB565_OUT_WIDTH;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = pair2_major;
    desc->next = NULL;
}

static void configure_srm_regs(const ppa_fast_srm_ctx_t *ctx)
{
    ppa_ll_srm_set_rx_color_mode(PPA_LL_GET_HW, PPA_SRM_COLOR_MODE_RGB565);
    ppa_ll_srm_enable_rx_byte_swap(PPA_LL_GET_HW, false);
    ppa_ll_srm_enable_rx_rgb_swap(PPA_LL_GET_HW, false);
    ppa_ll_srm_configure_rx_alpha(PPA_LL_GET_HW, PPA_ALPHA_NO_CHANGE, 0U);
    ppa_ll_srm_set_tx_color_mode(PPA_LL_GET_HW, PPA_SRM_COLOR_MODE_RGB565);
    ppa_ll_srm_set_rotation_angle(PPA_LL_GET_HW, ctx->rotation);
    ppa_ll_srm_set_scaling_x(PPA_LL_GET_HW, 1U, 0U);
    ppa_ll_srm_set_scaling_y(PPA_LL_GET_HW, 1U, 0U);
    ppa_ll_srm_enable_mirror_x(PPA_LL_GET_HW, ctx->mirror_x);
    ppa_ll_srm_enable_mirror_y(PPA_LL_GET_HW, ctx->mirror_y);
    ppa_ll_srm_bypass_mb_order(PPA_LL_GET_HW, true);
}

static bool IRAM_ATTR ppa_fast_srm_done_cb(dma2d_channel_handle_t dma2d_chan,
                                           dma2d_event_data_t *event_data,
                                           void *user_data)
{
    (void)dma2d_chan;
    (void)event_data;
    ppa_fast_srm_ctx_t *ctx = (ppa_fast_srm_ctx_t *)user_data;
    if (ctx != NULL) {
        atomic_fetch_add_explicit(&ctx->done_count, 1U,
                                  memory_order_release);
    }
    return false;
}

static bool ppa_fast_srm_on_picked(uint32_t num_chans,
                                   const dma2d_trans_channel_info_t *chans,
                                   void *user_config)
{
    ppa_fast_srm_ctx_t *ctx = (ppa_fast_srm_ctx_t *)user_config;
    dma2d_channel_handle_t tx_chan = NULL;
    dma2d_channel_handle_t rx_chan = NULL;
    if (ctx == NULL || chans == NULL || num_chans != 2U) {
        return false;
    }

    for (uint32_t i = 0; i < num_chans; i++) {
        if (chans[i].dir == DMA2D_CHANNEL_DIRECTION_TX) {
            tx_chan = chans[i].chan;
        } else if (chans[i].dir == DMA2D_CHANNEL_DIRECTION_RX) {
            rx_chan = chans[i].chan;
        }
    }
    if (tx_chan == NULL || rx_chan == NULL) {
        return false;
    }
    ctx->tx_chan = tx_chan;
    ctx->rx_chan = rx_chan;
    ctx->tx_id = tx_chan->channel_id;
    ctx->rx_id = rx_chan->channel_id;

    dma2d_trigger_t trigger = {
        .periph = DMA2D_TRIG_PERIPH_PPA_SRM,
        .periph_sel_id = SOC_DMA2D_TRIG_PERIPH_PPA_SRM_TX,
    };
    if (dma2d_connect(tx_chan, &trigger) != ESP_OK) {
        return false;
    }
    trigger.periph_sel_id = SOC_DMA2D_TRIG_PERIPH_PPA_SRM_RX;
    if (dma2d_connect(rx_chan, &trigger) != ESP_OK) {
        return false;
    }

    const dma2d_transfer_ability_t ability = {
        .access_ext_mem = true,
        .data_burst_length = 128,
        .desc_burst_en = true,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    if (dma2d_set_transfer_ability(tx_chan, &ability) != ESP_OK ||
        dma2d_set_transfer_ability(rx_chan, &ability) != ESP_OK) {
        return false;
    }

    ppa_ll_srm_reset(PPA_LL_GET_HW);
    ppa_ll_srm_get_dma_dscr_port_mode_block_size(
        PPA_LL_GET_HW, PPA_SRM_COLOR_MODE_RGB565,
        ppa_ll_srm_get_mb_size(PPA_LL_GET_HW), &ctx->ppa_block_h,
        &ctx->ppa_block_v);
    const dma2d_dscr_port_mode_config_t dscr_port_config = {
        .block_h = ctx->ppa_block_h,
        .block_v = ctx->ppa_block_v,
    };
    if (dma2d_configure_dscr_port_mode(tx_chan, &dscr_port_config) != ESP_OK) {
        return false;
    }
    dma2d_rx_event_callbacks_t rx_callbacks = {
        .on_recv_eof = ppa_fast_srm_done_cb,
    };
    if (dma2d_register_rx_event_callbacks(rx_chan, &rx_callbacks, ctx) !=
        ESP_OK) {
        return false;
    }
    if (dma2d_set_desc_addr(tx_chan, (intptr_t)ctx->tx_desc) != ESP_OK ||
        dma2d_set_desc_addr(rx_chan, (intptr_t)ctx->rx_desc) != ESP_OK) {
        return false;
    }
    if (dma2d_start(tx_chan) != ESP_OK || dma2d_start(rx_chan) != ESP_OK) {
        return false;
    }
    configure_srm_regs(ctx);
    ppa_ll_srm_start(PPA_LL_GET_HW);
    return false;
}

static esp_err_t ppa_fast_srm_init(ppa_fast_srm_ctx_t *ctx,
                                   const bench_ppa_transpose_result_t *config)
{
    if (ctx == NULL || config == NULL || !config->valid) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->rotation = config->rotation;
    ctx->mirror_x = config->mirror_x;
    ctx->mirror_y = config->mirror_y;

    ctx->tx_desc_mem = heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                               BENCH_CACHE_LINE_SIZE,
                                               MALLOC_CAP_INTERNAL |
                                               MALLOC_CAP_DMA |
                                               MALLOC_CAP_8BIT);
    ctx->rx_desc_mem = heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                               BENCH_CACHE_LINE_SIZE,
                                               MALLOC_CAP_INTERNAL |
                                               MALLOC_CAP_DMA |
                                               MALLOC_CAP_8BIT);
    if (ctx->tx_desc_mem == NULL || ctx->rx_desc_mem == NULL) {
        return ESP_ERR_NO_MEM;
    }
    ctx->tx_desc = (dma2d_descriptor_t *)(void *)ctx->tx_desc_mem;
    ctx->rx_desc = (dma2d_descriptor_t *)(void *)ctx->rx_desc_mem;

    const dma2d_pool_config_t pool_config = {
        .pool_id = 0,
        .intr_priority = 0,
    };
    esp_err_t ret = dma2d_acquire_pool(&pool_config, &ctx->pool);
    if (ret != ESP_OK) {
        return ret;
    }

    ctx->trans_mem = heap_caps_calloc(1, SIZEOF_DMA2D_TRANS_T,
                                      MALLOC_CAP_INTERNAL |
                                      MALLOC_CAP_8BIT);
    if (ctx->trans_mem == NULL) {
        return ESP_ERR_NO_MEM;
    }
    ctx->trans_config = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = 0,
        .specified_tx_channel_mask = 0,
        .specified_rx_channel_mask = 0,
        .on_job_picked = ppa_fast_srm_on_picked,
        .user_config = ctx,
    };
    atomic_store_explicit(&ctx->done_count, 0U, memory_order_release);
    return ESP_OK;
}

static void ppa_fast_srm_deinit(ppa_fast_srm_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->pool != NULL) {
        (void)dma2d_release_pool(ctx->pool);
    }
    heap_caps_free(ctx->tx_desc_mem);
    heap_caps_free(ctx->rx_desc_mem);
    heap_caps_free(ctx->trans_mem);
    memset(ctx, 0, sizeof(*ctx));
}

static esp_err_t ppa_fast_srm_run_one(ppa_fast_srm_ctx_t *ctx,
                                      const uint8_t *raw,
                                      uint8_t *pair2_major)
{
    if (ctx == NULL || raw == NULL || pair2_major == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    fill_srm_tx_desc(ctx->tx_desc, raw);
    fill_srm_rx_desc(ctx->rx_desc, pair2_major);
    cache_msync_range_local(raw, BENCH_DMA_BLOCK_BYTES,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    cache_msync_range_local(pair2_major, BENCH_DMA_BLOCK_BYTES,
                            ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    cache_msync_range_local(ctx->tx_desc, BENCH_CACHE_LINE_SIZE,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    cache_msync_range_local(ctx->rx_desc, BENCH_CACHE_LINE_SIZE,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    const uint32_t expected_done =
        atomic_load_explicit(&ctx->done_count, memory_order_acquire) + 1U;
    esp_err_t ret = dma2d_enqueue(ctx->pool, &ctx->trans_config,
                                  (dma2d_trans_t *)ctx->trans_mem);
    if (ret != ESP_OK) {
        return ret;
    }

    uint32_t spin = 0U;
    while (atomic_load_explicit(&ctx->done_count, memory_order_acquire) <
           expected_done) {
        spin++;
        if (spin > 10000000U) {
            printf("ppa_fast_timeout done=%u expected=%" PRIu32 "\n",
                   atomic_load_explicit(&ctx->done_count,
                                        memory_order_acquire),
                   expected_done);
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

static esp_err_t run_1s_ppa_fast_srm(
    const char *name,
    ppa_fast_srm_ctx_t *fast_ctx,
    const uint8_t *raw_input_blocks,
    uint32_t raw_input_count,
    uint8_t *ppa_output0,
    uint8_t *ppa_output1,
    bench_result_t *result)
{
    if (raw_input_count == 0U || fast_ctx == NULL ||
        raw_input_blocks == NULL || ppa_output0 == NULL ||
        ppa_output1 == NULL || result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = name;

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("ppa_fast_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    }
    printf("ppa_fast_markers wait_gpio=%d wait_mask=0x%08" PRIx32
           " cache_gpio=%d cache_mask=0x%08" PRIx32
           " encode_gpio=%d encode_mask=0x%08" PRIx32
           " dma_gpio=%d dma_mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("ppa_fast_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    uint8_t *ppa_outputs[BENCH_PPA_QUEUE_DEPTH] = {
        ppa_output0,
        ppa_output1,
    };
    const uint8_t *last_raw = raw_input_blocks;
    uint8_t *last_output = ppa_outputs[0];
    esp_err_t ret = ESP_OK;

    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint8_t *raw =
            raw_input_blocks +
            (frame % raw_input_count) * BENCH_DMA_BLOCK_BYTES;
        uint8_t *out = ppa_outputs[frame % BENCH_PPA_QUEUE_DEPTH];

        bench_pipeline_marker_set(markers.ppa_mask);
        ret = ppa_fast_srm_run_one(fast_ctx, raw, out);
        bench_pipeline_marker_clear(markers.ppa_mask);
        if (ret != ESP_OK) {
            printf("ppa_fast_frame_failed frame=%" PRIu32 " ret=0x%x\n",
                   frame, (unsigned)ret);
            goto out;
        }
        last_raw = raw;
        last_output = out;
        result->frames++;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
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
                                         &bad_group, &actual, &expected) ? 0U :
                                                                          1U;
    if (result->verify_failed != 0U) {
        printf("ppa_fast_verify_failed bad_pair2=%" PRIu32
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

    printf("la_encoder_p4_rgb565_ppa_fast_srm duration_us=%u frame_count=%u"
           " block_bytes=%u raw_blocks=%u input_blocks=%u"
           " output_blocks=%u/%u groups=%u words_per_pair=%u"
           " rgb565_groups_per_row=%u ppa_out=%ux%u row_lanes=%u"
           " row_words=%u ppa_queue_depth=%u"
           " speed_opt=1 phase_timing=%u input=%s seed=0x%08x"
           " token_mixed=%u route=ppa_fast_srm dma2d_enqueue_only=1\n",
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
        heap_caps_free(raw_sample_blocks);
        return;
    }

    ppa_client_handle_t ppa_keepalive = NULL;
    const ppa_client_config_t ppa_client_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    esp_err_t ret = ppa_register_client(&ppa_client_config, &ppa_keepalive);
    if (ret != ESP_OK) {
        printf("ppa_keepalive_register_failed err=0x%x\n", (unsigned)ret);
        heap_caps_free(raw_sample_blocks);
        return;
    }

    ppa_fast_srm_ctx_t fast_ctx;
    ret = ppa_fast_srm_init(&fast_ctx, &ppa_result);
    printf("ppa_fast_srm_init ret=0x%x tx=%d rx=%d block_h=%" PRIu32
           " block_v=%" PRIu32 "\n",
           (unsigned)ret, fast_ctx.tx_id, fast_ctx.rx_id,
           fast_ctx.ppa_block_h, fast_ctx.ppa_block_v);
    if (ret != ESP_OK) {
        (void)ppa_unregister_client(ppa_keepalive);
        heap_caps_free(raw_sample_blocks);
        return;
    }

    bench_result_t ppa_result_stats;
    ret = run_1s_ppa_fast_srm(
        "ppa_rgb565_fast_srm", &fast_ctx, raw_input_blocks,
        BENCH_PPA_INPUT_BLOCK_COUNT, raw_sample_2pair_block0,
        raw_sample_2pair_block1, &ppa_result_stats);
    printf("run_done name=ppa_rgb565_fast_srm err=0x%x\n", (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&ppa_result_stats);
    }

    printf("complete=%s verify=%" PRIu32 " sink=0x%016" PRIx64 "\n",
           (ret == ESP_OK && ppa_result_stats.verify_failed == 0U) ? "ok" :
                                                                     "fail",
           ppa_result_stats.verify_failed, s_sink);

    ppa_fast_srm_deinit(&fast_ctx);
    (void)ppa_unregister_client(ppa_keepalive);
    heap_caps_free(raw_sample_blocks);
}
