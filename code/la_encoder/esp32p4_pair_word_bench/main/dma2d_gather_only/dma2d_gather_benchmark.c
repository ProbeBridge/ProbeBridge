#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_private/esp_task_wdt.h"
#include "esp_timer.h"
#include "soc/dma2d_channel.h"

typedef struct {
    dma2d_pool_handle_t pool;
    dma2d_descriptor_t *tx_desc;
    dma2d_descriptor_t *rx_desc;
    uint8_t *tx_desc_mem;
    uint8_t *rx_desc_mem;
    dma2d_trans_config_t trans_config;
    uint8_t *trans_mem;
    atomic_uint done_count;
} dma2d_gather_ctx_t;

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

static bool verify_pair_major_local(const uint8_t *raw,
                                    const uint8_t *pair_major,
                                    uint32_t *bad_pair,
                                    uint32_t *bad_group,
                                    uint8_t *actual,
                                    uint8_t *expected)
{
    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
            const uint8_t a = pair_major[pair * BENCH_GROUP_COUNT + group];
            const uint8_t e = raw[group * BENCH_PAIR_COUNT + pair];
            if (a != e) {
                *bad_pair = pair;
                *bad_group = group;
                *actual = a;
                *expected = e;
                return false;
            }
        }
    }
    return true;
}

static void fill_tx_desc_column(dma2d_descriptor_t *desc,
                                const uint8_t *raw,
                                uint32_t pair)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = BENCH_GROUP_COUNT;
    desc->hb_length = 1U;
    desc->dma2d_en = 1U;
    desc->suc_eof = 1U;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->va_size = BENCH_GROUP_COUNT;
    desc->ha_length = BENCH_PAIR_COUNT;
    desc->pbyte = DMA2D_DESCRIPTOR_PBYTE_1B0_PER_PIXEL;
    desc->x = pair;
    desc->y = 0U;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = (void *)raw;
    desc->next = NULL;
}

static void fill_rx_desc_column(dma2d_descriptor_t *desc,
                                uint8_t *pair_major,
                                uint32_t pair)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = BENCH_GROUP_COUNT;
    desc->hb_length = 1U;
    desc->dma2d_en = 1U;
    desc->suc_eof = 0U;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->va_size = BENCH_GROUP_COUNT;
    desc->ha_length = 1U;
    desc->pbyte = DMA2D_DESCRIPTOR_PBYTE_1B0_PER_PIXEL;
    desc->x = 0U;
    desc->y = 0U;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = pair_major + pair * BENCH_GROUP_COUNT;
    desc->next = NULL;
}

static bool IRAM_ATTR dma2d_gather_done_cb(dma2d_channel_handle_t dma2d_chan,
                                           dma2d_event_data_t *event_data,
                                           void *user_data)
{
    (void)dma2d_chan;
    (void)event_data;
    dma2d_gather_ctx_t *ctx = (dma2d_gather_ctx_t *)user_data;
    if (ctx != NULL) {
        atomic_fetch_add_explicit(&ctx->done_count, 1U,
                                  memory_order_release);
    }
    return false;
}

static bool dma2d_gather_on_picked(uint32_t num_chans,
                                   const dma2d_trans_channel_info_t *chans,
                                   void *user_config)
{
    dma2d_gather_ctx_t *ctx = (dma2d_gather_ctx_t *)user_config;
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

    dma2d_trigger_t trigger = {
        .periph = DMA2D_TRIG_PERIPH_M2M,
        .periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_TX,
    };
    if (dma2d_connect(tx_chan, &trigger) != ESP_OK) {
        return false;
    }
    trigger.periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_RX;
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

    dma2d_rx_event_callbacks_t rx_callbacks = {
        .on_recv_eof = dma2d_gather_done_cb,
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
    return false;
}

static esp_err_t dma2d_gather_init(dma2d_gather_ctx_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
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
    ctx->trans_mem = heap_caps_calloc(1, SIZEOF_DMA2D_TRANS_T,
                                      MALLOC_CAP_INTERNAL |
                                      MALLOC_CAP_8BIT);
    if (ctx->tx_desc_mem == NULL || ctx->rx_desc_mem == NULL ||
        ctx->trans_mem == NULL) {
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
    ctx->trans_config = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .specified_tx_channel_mask = 0,
        .specified_rx_channel_mask = 0,
        .on_job_picked = dma2d_gather_on_picked,
        .user_config = ctx,
    };
    atomic_store_explicit(&ctx->done_count, 0U, memory_order_release);
    return ESP_OK;
}

static void dma2d_gather_deinit(dma2d_gather_ctx_t *ctx)
{
    if (ctx->pool != NULL) {
        (void)dma2d_release_pool(ctx->pool);
    }
    heap_caps_free(ctx->tx_desc_mem);
    heap_caps_free(ctx->rx_desc_mem);
    heap_caps_free(ctx->trans_mem);
    memset(ctx, 0, sizeof(*ctx));
}

static esp_err_t dma2d_gather_pair(dma2d_gather_ctx_t *ctx,
                                   const uint8_t *raw,
                                   uint8_t *pair_major,
                                   uint32_t pair)
{
    fill_tx_desc_column(ctx->tx_desc, raw, pair);
    fill_rx_desc_column(ctx->rx_desc, pair_major, pair);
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
            printf("dma2d_gather_timeout pair=%" PRIu32
                   " done=%u expected=%" PRIu32 "\n",
                   pair,
                   atomic_load_explicit(&ctx->done_count,
                                        memory_order_acquire),
                   expected_done);
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

static esp_err_t dma2d_gather_block(dma2d_gather_ctx_t *ctx,
                                    const uint8_t *raw,
                                    uint8_t *pair_major)
{
    cache_msync_range_local(raw, BENCH_DMA_BLOCK_BYTES,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    cache_msync_range_local(pair_major, BENCH_DMA_BLOCK_BYTES,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        esp_err_t ret = dma2d_gather_pair(ctx, raw, pair_major, pair);
        if (ret != ESP_OK) {
            return ret;
        }
    }
    return ESP_OK;
}

static esp_err_t run_1s_dma2d_gather(const char *name,
                                     dma2d_gather_ctx_t *ctx,
                                     const uint8_t *raw_input_blocks,
                                     uint32_t raw_input_count,
                                     uint8_t *pair_major,
                                     bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = name;

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("dma2d_gather_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    }
    printf("dma2d_gather_markers wait_gpio=%d wait_mask=0x%08" PRIx32
           " cache_gpio=%d cache_mask=0x%08" PRIx32
           " encode_gpio=%d encode_mask=0x%08" PRIx32
           " dma_gpio=%d dma_mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("dma2d_gather_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    const uint8_t *last_raw = raw_input_blocks;
    (void)esp_task_wdt_stop();
    const int64_t total_start = esp_timer_get_time();
    esp_err_t ret = ESP_OK;
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint8_t *raw =
            raw_input_blocks +
            (frame % raw_input_count) * BENCH_DMA_BLOCK_BYTES;
        bench_pipeline_marker_set(markers.dma_mask);
        ret = dma2d_gather_block(ctx, raw, pair_major);
        bench_pipeline_marker_clear(markers.dma_mask);
        if (ret != ESP_OK) {
            printf("dma2d_gather_frame_failed frame=%" PRIu32
                   " ret=0x%x\n",
                   frame, (unsigned)ret);
            goto out;
        }
        last_raw = raw;
        result->frames++;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }

    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    result->dma_us = result->total_us;
    cache_msync_range_local(pair_major, BENCH_DMA_BLOCK_BYTES,
                            ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    result->checksum = checksum32(pair_major, BENCH_DMA_BLOCK_BYTES);

    uint32_t bad_pair = 0U;
    uint32_t bad_group = 0U;
    uint8_t actual = 0U;
    uint8_t expected = 0U;
    result->verify_failed =
        verify_pair_major_local(last_raw, pair_major, &bad_pair, &bad_group,
                                &actual, &expected) ? 0U : 1U;
    if (result->verify_failed != 0U) {
        printf("dma2d_gather_verify_failed pair=%" PRIu32
               " group=%" PRIu32 " actual=0x%02x expected=0x%02x\n",
               bad_pair, bad_group, actual, expected);
    }

out:
    (void)esp_task_wdt_restart();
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

    printf("la_encoder_p4_dma2d_gather duration_us=%u frame_count=%u"
           " block_bytes=%u raw_blocks=%u input_blocks=%u output_block=%u"
           " groups=%u pairs=%u speed_opt=1 input=%s seed=0x%08x"
           " route=dma2d_gather_only transactions_per_block=%u\n",
           (unsigned)BENCH_TEST_DURATION_US, (unsigned)BENCH_TEST_FRAME_COUNT,
           BENCH_DMA_BLOCK_BYTES, BENCH_RAW_SAMPLE_BLOCK_COUNT,
           BENCH_PPA_INPUT_BLOCK_COUNT, BENCH_PPA_OUTPUT0_BLOCK_INDEX,
           BENCH_GROUP_COUNT, BENCH_PAIR_COUNT,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U,
           BENCH_PAIR_COUNT);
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
    uint8_t *pair_major =
        raw_sample_blocks +
        BENCH_PPA_OUTPUT0_BLOCK_INDEX * BENCH_DMA_BLOCK_BYTES;
    for (uint32_t block = 0; block < BENCH_PPA_INPUT_BLOCK_COUNT; block++) {
        uint8_t *raw = raw_input_blocks + block * BENCH_DMA_BLOCK_BYTES;
        if (BENCH_INPUT_RANDOM) {
            fill_repacked_random16(raw, BENCH_RANDOM_SEED + block * 0x10001U);
        } else {
            fill_repacked_counter16(raw, block * BENCH_SAMPLE_COUNT);
        }
    }

    dma2d_gather_ctx_t gather_ctx;
    esp_err_t ret = dma2d_gather_init(&gather_ctx);
    printf("dma2d_gather_init ret=0x%x\n", (unsigned)ret);
    if (ret != ESP_OK) {
        heap_caps_free(raw_sample_blocks);
        return;
    }

    bench_result_t result;
    ret = run_1s_dma2d_gather("dma2d_gather_only", &gather_ctx,
                              raw_input_blocks, BENCH_PPA_INPUT_BLOCK_COUNT,
                              pair_major, &result);
    printf("run_done name=dma2d_gather_only err=0x%x\n", (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&result);
    }
    printf("complete=%s verify=%" PRIu32 " done_count=%u sink=0x%016"
           PRIx64 "\n",
           (ret == ESP_OK && result.verify_failed == 0U) ? "ok" : "fail",
           result.verify_failed,
           atomic_load_explicit(&gather_ctx.done_count, memory_order_acquire),
           s_sink);

    dma2d_gather_deinit(&gather_ctx);
    heap_caps_free(raw_sample_blocks);
}
