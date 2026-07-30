#include "hb_la_chmajor_bench.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_private/dma2d.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/dma2d_types.h"
#include "hbprobe_usb.h"
#include "soc/dma2d_channel.h"
#include "soc/spi_struct.h"
#include "tusb.h"

#define HB_LA_CHMAJOR_VERSION 1U
#define HB_LA_CHMAJOR_STATE_IDLE 0U
#define HB_LA_CHMAJOR_STATE_DONE 2U
#define HB_LA_CHMAJOR_STATE_ERROR 3U
#define HB_LA_CHMAJOR_MODE_ENCODER 1U
#define HB_LA_CHMAJOR_MODE_OSPI_RX 2U
#define HB_LA_CHMAJOR_MODE_OSPI_ENCODER 3U
#define HB_LA_CHMAJOR_DEFAULT_CHANNELS 16U
#define HB_LA_CHMAJOR_DEFAULT_WORDS_PER_CHANNEL 252U
#define HB_LA_CHMAJOR_DEFAULT_BLOCK_BYTES \
    (HB_LA_CHMAJOR_DEFAULT_CHANNELS * HB_LA_CHMAJOR_DEFAULT_WORDS_PER_CHANNEL * sizeof(uint64_t))
#define HB_LA_CHMAJOR_MAX_BLOCK_BYTES (64U * 1024U)
#define HB_LA_CHMAJOR_DEFAULT_ITERATIONS 1024U
#define HB_LA_CHMAJOR_DEFAULT_SPI_CLOCK_HZ 80000000U
#define HB_LA_CHMAJOR_DEFAULT_SPI_QUEUE_DEPTH 4U
#define HB_LA_CHMAJOR_FLAG_SPI_DDR (1U << 0)
#define HB_LA_CHMAJOR_FLAG_SPI_OCTAL (1U << 1)
#define HB_LA_CHMAJOR_FLAG_SPI_DTR_HALF_BITLEN (1U << 2)
#define HB_LA_CHMAJOR_RAW_RING_DEPTH 4U
#define HB_LA_CHMAJOR_MAX_WORKERS 2U
#define HB_LA_CHMAJOR_CACHE_LINE_BYTES 64U
#define HB_LA_CHMAJOR_TASK_STACK_WORDS 4096U
#define HB_LA_CHMAJOR_DMA2D_TIMEOUT_MS 2000U
#define HB_LA_CHMAJOR_OSPI_TASK_PRIORITY 21U
#define HB_LA_CHMAJOR_ENCODER_TASK_PRIORITY 22U

typedef struct {
    uint32_t iterations;
    uint32_t block_bytes;
    uint32_t channel_count;
    uint32_t pattern;
    uint32_t spi_clock_hz;
    uint32_t spi_chunk_bytes;
    uint32_t spi_queue_depth;
    uint32_t spi_cmd_bits;
    uint32_t spi_addr_bits;
    uint32_t spi_dummy_bits;
    uint32_t flags;
    uint32_t worker_count;
} hb_la_chmajor_bench_config_t;

static hb_la_chmajor_bench_config_t s_cfg = {
    .iterations = HB_LA_CHMAJOR_DEFAULT_ITERATIONS,
    .block_bytes = HB_LA_CHMAJOR_DEFAULT_BLOCK_BYTES,
    .channel_count = HB_LA_CHMAJOR_DEFAULT_CHANNELS,
    .pattern = 1U,
    .spi_clock_hz = HB_LA_CHMAJOR_DEFAULT_SPI_CLOCK_HZ,
    .spi_chunk_bytes = HB_LA_CHMAJOR_DEFAULT_BLOCK_BYTES,
    .spi_queue_depth = HB_LA_CHMAJOR_DEFAULT_SPI_QUEUE_DEPTH,
    .spi_cmd_bits = 0U,
    .spi_addr_bits = 0U,
    .spi_dummy_bits = 0U,
    .flags = HB_LA_CHMAJOR_FLAG_SPI_DDR |
        HB_LA_CHMAJOR_FLAG_SPI_OCTAL |
        HB_LA_CHMAJOR_FLAG_SPI_DTR_HALF_BITLEN,
    .worker_count = 1U,
};

static hbprobe_la_chmajor_bench_info_t s_info;
static bool s_ospi_dtr_active;

typedef struct {
    SemaphoreHandle_t done_sem;
} hb_la_chmajor_dma2d_wait_ctx_t;

typedef struct {
    intptr_t tx_desc_base_addr;
    intptr_t rx_desc_base_addr;
    dma2d_transfer_ability_t ability;
    hb_la_chmajor_dma2d_wait_ctx_t *wait_ctx;
} hb_la_chmajor_dma2d_m2m_config_t;

typedef struct hb_la_chmajor_dma2d_transaction {
    hb_la_chmajor_dma2d_m2m_config_t config;
    dma2d_trans_config_t transaction;
    uint8_t transaction_placeholder[];
} hb_la_chmajor_dma2d_transaction_t;

typedef struct {
    uint8_t *tx_desc;
    uint8_t *rx_desc;
    hb_la_chmajor_dma2d_transaction_t *transaction;
    hb_la_chmajor_dma2d_wait_ctx_t wait_ctx;
    SemaphoreHandle_t done_sem;
} hb_la_chmajor_dma2d_worker_t;

static uint32_t hb_la_chmajor_cache_sync_len(uint32_t len)
{
    return (len + HB_LA_CHMAJOR_CACHE_LINE_BYTES - 1U) &
           ~(HB_LA_CHMAJOR_CACHE_LINE_BYTES - 1U);
}

static bool IRAM_ATTR hb_la_chmajor_dma2d_done_cb(
    dma2d_channel_handle_t dma2d_chan, dma2d_event_data_t *event_data,
    void *user_data)
{
    (void)dma2d_chan;
    (void)event_data;
    hb_la_chmajor_dma2d_transaction_t *transaction =
        (hb_la_chmajor_dma2d_transaction_t *)user_data;
    BaseType_t hp_task_woken = pdFALSE;
    if (transaction != NULL && transaction->config.wait_ctx != NULL &&
        transaction->config.wait_ctx->done_sem != NULL) {
        xSemaphoreGiveFromISR(transaction->config.wait_ctx->done_sem,
                              &hp_task_woken);
    }
    return hp_task_woken == pdTRUE;
}

static bool hb_la_chmajor_dma2d_on_picked(
    uint32_t channel_num, const dma2d_trans_channel_info_t *dma2d_chans,
    void *user_config)
{
    if (channel_num != 2U || dma2d_chans == NULL || user_config == NULL) {
        return false;
    }

    hb_la_chmajor_dma2d_transaction_t *transaction =
        (hb_la_chmajor_dma2d_transaction_t *)user_config;
    dma2d_channel_handle_t tx_chan = NULL;
    dma2d_channel_handle_t rx_chan = NULL;
    for (uint32_t i = 0; i < channel_num; i++) {
        if (dma2d_chans[i].dir == DMA2D_CHANNEL_DIRECTION_TX) {
            tx_chan = dma2d_chans[i].chan;
        } else {
            rx_chan = dma2d_chans[i].chan;
        }
    }
    if (tx_chan == NULL || rx_chan == NULL) {
        return false;
    }

    dma2d_trigger_t trigger = {
        .periph = DMA2D_TRIG_PERIPH_M2M,
        .periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_TX,
    };
    (void)dma2d_connect(tx_chan, &trigger);
    trigger.periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_RX;
    (void)dma2d_connect(rx_chan, &trigger);
    (void)dma2d_set_transfer_ability(tx_chan, &transaction->config.ability);
    (void)dma2d_set_transfer_ability(rx_chan, &transaction->config.ability);

    dma2d_rx_event_callbacks_t rx_callbacks = {
        .on_recv_eof = hb_la_chmajor_dma2d_done_cb,
    };
    (void)dma2d_register_rx_event_callbacks(rx_chan, &rx_callbacks,
                                            transaction);
    (void)dma2d_set_desc_addr(tx_chan,
                              transaction->config.tx_desc_base_addr);
    (void)dma2d_set_desc_addr(rx_chan,
                              transaction->config.rx_desc_base_addr);
    (void)dma2d_start(tx_chan);
    (void)dma2d_start(rx_chan);
    return false;
}

static dma2d_descriptor_t *hb_la_chmajor_dma2d_desc_at(uint8_t *base)
{
    return (dma2d_descriptor_t *)(void *)base;
}

static void hb_la_chmajor_dma2d_init_desc_linear(dma2d_descriptor_t *desc,
                                                 void *buffer,
                                                 uint32_t length,
                                                 bool tx_eof)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = length & 0x3FFFU;
    desc->hb_length = length & 0x3FFFU;
    desc->va_size = (length >> 14) & 0x3FFFU;
    desc->ha_length = (length >> 14) & 0x3FFFU;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->suc_eof = tx_eof ? 1U : 0U;
    desc->dma2d_en = 0U;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = buffer;
    desc->next = NULL;
}

static esp_err_t hb_la_chmajor_dma2d_worker_init(
    hb_la_chmajor_dma2d_worker_t *worker)
{
    memset(worker, 0, sizeof(*worker));
    worker->tx_desc = heap_caps_aligned_calloc(
        HB_LA_CHMAJOR_CACHE_LINE_BYTES, 1, HB_LA_CHMAJOR_CACHE_LINE_BYTES,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    worker->rx_desc = heap_caps_aligned_calloc(
        HB_LA_CHMAJOR_CACHE_LINE_BYTES, 1, HB_LA_CHMAJOR_CACHE_LINE_BYTES,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    worker->transaction = heap_caps_calloc(
        1, sizeof(*worker->transaction) + SIZEOF_DMA2D_TRANS_T,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    worker->done_sem = xSemaphoreCreateBinary();
    if (worker->tx_desc == NULL || worker->rx_desc == NULL ||
        worker->transaction == NULL || worker->done_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void hb_la_chmajor_dma2d_worker_deinit(
    hb_la_chmajor_dma2d_worker_t *worker)
{
    if (worker->done_sem != NULL) {
        vSemaphoreDelete(worker->done_sem);
        worker->done_sem = NULL;
    }
    heap_caps_free(worker->tx_desc);
    heap_caps_free(worker->rx_desc);
    heap_caps_free(worker->transaction);
    memset(worker, 0, sizeof(*worker));
}

static esp_err_t hb_la_chmajor_dma2d_copy_linear(
    dma2d_pool_handle_t pool, hb_la_chmajor_dma2d_worker_t *worker,
    const void *src, void *dst, uint32_t len, uint32_t *elapsed_us)
{
    if (elapsed_us != NULL) {
        *elapsed_us = 0U;
    }
    if (pool == NULL || worker == NULL || src == NULL || dst == NULL ||
        len == 0U || worker->tx_desc == NULL || worker->rx_desc == NULL ||
        worker->transaction == NULL || worker->done_sem == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    dma2d_descriptor_t *tx = hb_la_chmajor_dma2d_desc_at(worker->tx_desc);
    dma2d_descriptor_t *rx = hb_la_chmajor_dma2d_desc_at(worker->rx_desc);
    hb_la_chmajor_dma2d_init_desc_linear(tx, (void *)src, len, true);
    hb_la_chmajor_dma2d_init_desc_linear(rx, dst, len, false);

    const uint32_t sync_len = hb_la_chmajor_cache_sync_len(len);
    (void)esp_cache_msync((void *)src, sync_len,
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(dst, sync_len,
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(worker->tx_desc, HB_LA_CHMAJOR_CACHE_LINE_BYTES,
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(worker->rx_desc, HB_LA_CHMAJOR_CACHE_LINE_BYTES,
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    while (xSemaphoreTake(worker->done_sem, 0) == pdTRUE) {
    }

    hb_la_chmajor_dma2d_transaction_t *transaction = worker->transaction;
    memset(transaction, 0, sizeof(*transaction) + SIZEOF_DMA2D_TRANS_T);
    worker->wait_ctx.done_sem = worker->done_sem;
    transaction->config.tx_desc_base_addr = (intptr_t)tx;
    transaction->config.rx_desc_base_addr = (intptr_t)rx;
    transaction->config.ability = (dma2d_transfer_ability_t) {
        .desc_burst_en = true,
        .data_burst_length = 128,
        .access_ext_mem = true,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    transaction->config.wait_ctx = &worker->wait_ctx;
    transaction->transaction = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .on_job_picked = hb_la_chmajor_dma2d_on_picked,
        .user_config = transaction,
    };

    const int64_t start = esp_timer_get_time();
    esp_err_t ret = dma2d_enqueue(
        pool, &transaction->transaction,
        (dma2d_trans_t *)transaction->transaction_placeholder);
    if (ret == ESP_OK &&
        xSemaphoreTake(worker->done_sem,
                       pdMS_TO_TICKS(HB_LA_CHMAJOR_DMA2D_TIMEOUT_MS)) != pdTRUE) {
        bool need_yield = false;
        (void)dma2d_force_end(
            (dma2d_trans_t *)transaction->transaction_placeholder,
            &need_yield);
        ret = ESP_ERR_TIMEOUT;
    }
    const uint32_t us = (uint32_t)(esp_timer_get_time() - start);
    if (elapsed_us != NULL) {
        *elapsed_us = us;
    }
    if (ret == ESP_OK) {
        (void)esp_cache_msync(dst, sync_len,
                              ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                              ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
    return ret;
}

static void IRAM_ATTR hb_la_chmajor_spi_pre_cb(spi_transaction_t *trans)
{
    (void)trans;
    GPSPI2.user.opi_mode = s_ospi_dtr_active ? 1U : 0U;
    GPSPI2.misc.clk_data_dtr_en = s_ospi_dtr_active ? 1U : 0U;
    GPSPI2.misc.data_dtr_en = s_ospi_dtr_active ? 1U : 0U;
    GPSPI2.misc.addr_dtr_en =
        s_ospi_dtr_active && s_cfg.spi_addr_bits != 0U ? 1U : 0U;
    GPSPI2.misc.cmd_dtr_en =
        s_ospi_dtr_active && s_cfg.spi_cmd_bits != 0U ? 1U : 0U;
    GPSPI2.misc.dqs_idle_edge = 0U;
    if (s_ospi_dtr_active &&
        (s_cfg.flags & HB_LA_CHMAJOR_FLAG_SPI_DTR_HALF_BITLEN) != 0U &&
        trans->rxlength >= 2U) {
        GPSPI2.ms_dlen.ms_data_bitlen = (trans->rxlength / 2U) - 1U;
    }
}

static uint32_t hb_la_chmajor_checksum32(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void hb_la_chmajor_fill_sentinel(uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        data[i] = (uint8_t)(0x5aU ^ ((i * 17U) & 0xffU));
    }
}

static uint32_t hb_la_chmajor_count_sentinel(const uint8_t *data, uint32_t len)
{
    uint32_t unchanged = 0U;
    for (uint32_t i = 0; i < len; i++) {
        const uint8_t expected = (uint8_t)(0x5aU ^ ((i * 17U) & 0xffU));
        if (data[i] == expected) {
            unchanged++;
        }
    }
    return unchanged;
}

static bool hb_la_chmajor_config_valid(uint32_t block_bytes,
                                       uint32_t channel_count)
{
    if (channel_count == 0U || channel_count > 16U ||
        block_bytes == 0U || block_bytes > HB_LA_CHMAJOR_MAX_BLOCK_BYTES) {
        return false;
    }
    if ((block_bytes % (channel_count * sizeof(uint64_t))) != 0U) {
        return false;
    }
    return true;
}

static void hb_la_chmajor_reset_info(uint32_t mode)
{
    memset(&s_info, 0, sizeof(s_info));
    s_info.magic = HBPROBE_LA_CHMAJOR_BENCH_MAGIC;
    s_info.version = HB_LA_CHMAJOR_VERSION;
    s_info.state = HB_LA_CHMAJOR_STATE_IDLE;
    s_info.mode = mode;
    s_info.flags = s_cfg.flags;
    s_info.block_bytes = s_cfg.block_bytes;
    s_info.channel_count = s_cfg.channel_count;
    s_info.words_per_channel =
        s_cfg.channel_count != 0U ?
        s_cfg.block_bytes / (s_cfg.channel_count * sizeof(uint64_t)) : 0U;
    s_info.iterations = s_cfg.iterations;
    s_info.pattern = s_cfg.pattern;
    s_info.spi_clock_hz = s_cfg.spi_clock_hz;
    s_info.spi_chunk_bytes = s_cfg.spi_chunk_bytes;
    s_info.spi_queue_depth = s_cfg.spi_queue_depth;
    s_info.spi_cmd_bits = s_cfg.spi_cmd_bits;
    s_info.spi_addr_bits = s_cfg.spi_addr_bits;
    s_info.spi_dummy_bits = s_cfg.spi_dummy_bits;
    s_info.worker_count = s_cfg.worker_count != 0U ?
        s_cfg.worker_count : 1U;
    s_info.raw_ring_depth = HB_LA_CHMAJOR_RAW_RING_DEPTH;
}

static void hb_la_chmajor_fill_worst_case(uint8_t *raw, uint32_t block_bytes,
                                          uint32_t channel_count,
                                          uint32_t pattern)
{
    const int64_t start = esp_timer_get_time();
    uint64_t *words = (uint64_t *)raw;
    const uint32_t words_per_channel =
        block_bytes / (channel_count * sizeof(uint64_t));
    for (uint32_t ch = 0; ch < channel_count; ch++) {
        uint64_t *lane = words + ch * words_per_channel;
        uint64_t seed = 0x9e3779b97f4a7c15ULL ^
                        ((uint64_t)ch * 0x100000001b3ULL);
        for (uint32_t i = 0; i < words_per_channel; i++) {
            uint64_t v = seed + ((uint64_t)i * 0x6a09e667f3bcc909ULL);
            if (pattern == 2U) {
                v = (i & 1U) ? 0xaaaaaaaaaaaaaaaaULL : 0x5555555555555555ULL;
                v ^= (uint64_t)ch * 0x0101010101010101ULL;
            } else if (pattern == 3U) {
                v = 0ULL;
            }
            lane[i] = v;
        }
    }
    s_info.fill_us = (uint32_t)(esp_timer_get_time() - start);
}

static uint32_t IRAM_ATTR hb_la_chmajor_emit_raw_frame(
    const uint8_t *raw, uint32_t block_bytes, uint32_t channel_count,
    uint8_t *stage, uint32_t stage_bytes, uint32_t *raw_channels,
    uint32_t *rle_channels)
{
    const uint32_t words_per_channel =
        block_bytes / (channel_count * sizeof(uint64_t));
    const uint64_t *raw_words = (const uint64_t *)raw;
    uint8_t *out = stage;
    uint8_t *end = stage + stage_bytes;
    uint32_t raw_count = 0U;
    uint32_t rle_count = 0U;

    if ((uint32_t)(end - out) < 16U) {
        return 0U;
    }
    memcpy(out, "CHMR", 4);
    out += 4;
    memcpy(out, &block_bytes, sizeof(block_bytes));
    out += 4;
    memcpy(out, &channel_count, sizeof(channel_count));
    out += 4;
    memcpy(out, &words_per_channel, sizeof(words_per_channel));
    out += 4;

    for (uint32_t ch = 0; ch < channel_count; ch++) {
        const uint64_t *lane = raw_words + ch * words_per_channel;
        uint32_t runs = 1U;
        uint64_t prev = lane[0];
        for (uint32_t i = 1; i < words_per_channel; i++) {
            uint64_t cur = lane[i];
            if (cur != prev) {
                runs++;
                prev = cur;
            }
        }

        const uint32_t raw_bytes = words_per_channel * sizeof(uint64_t);
        if (runs + 2U >= words_per_channel) {
            if ((uint32_t)(end - out) < 8U + raw_bytes) {
                return 0U;
            }
            uint32_t tag = 0x00574152U; /* RAW */
            memcpy(out, &tag, sizeof(tag));
            out += 4;
            memcpy(out, &raw_bytes, sizeof(raw_bytes));
            out += 4;
            memcpy(out, lane, raw_bytes);
            out += raw_bytes;
            raw_count++;
        } else {
            if ((uint32_t)(end - out) < 12U + runs * 12U) {
                return 0U;
            }
            uint32_t tag = 0x00454c52U; /* RLE */
            memcpy(out, &tag, sizeof(tag));
            out += 4;
            memcpy(out, &runs, sizeof(runs));
            out += 4;
            uint32_t reserved = 0U;
            memcpy(out, &reserved, sizeof(reserved));
            out += 4;
            uint64_t value = lane[0];
            uint32_t count = 1U;
            for (uint32_t i = 1; i < words_per_channel; i++) {
                if (lane[i] == value) {
                    count++;
                    continue;
                }
                memcpy(out, &value, sizeof(value));
                out += 8;
                memcpy(out, &count, sizeof(count));
                out += 4;
                value = lane[i];
                count = 1U;
            }
            memcpy(out, &value, sizeof(value));
            out += 8;
            memcpy(out, &count, sizeof(count));
            out += 4;
            rle_count++;
        }
    }

    if (raw_channels != NULL) {
        *raw_channels = raw_count;
    }
    if (rle_channels != NULL) {
        *rle_channels = rle_count;
    }
    return (uint32_t)(out - stage);
}

static esp_err_t hb_la_chmajor_run_encoder(void)
{
    if (!hb_la_chmajor_config_valid(s_cfg.block_bytes, s_cfg.channel_count)) {
        return ESP_ERR_INVALID_ARG;
    }
    hb_la_chmajor_reset_info(HB_LA_CHMAJOR_MODE_ENCODER);

    uint8_t *raw = heap_caps_aligned_alloc(
        64, s_cfg.block_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                               MALLOC_CAP_8BIT);
    uint8_t *stage = heap_caps_aligned_alloc(
        64, HB_LA_CHMAJOR_MAX_BLOCK_BYTES + 1024U,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (raw == NULL || stage == NULL) {
        heap_caps_free(raw);
        heap_caps_free(stage);
        return ESP_ERR_NO_MEM;
    }

    hb_la_chmajor_fill_worst_case(raw, s_cfg.block_bytes, s_cfg.channel_count,
                                  s_cfg.pattern);

    uint32_t min_us = UINT32_MAX;
    uint32_t max_us = 0U;
    uint64_t total_us = 0U;
    uint32_t frame_len = 0U;
    uint32_t raw_channels = 0U;
    uint32_t rle_channels = 0U;
    const int64_t bench_start = esp_timer_get_time();
    for (uint32_t i = 0; i < s_cfg.iterations; i++) {
        uint32_t iter_raw = 0U;
        uint32_t iter_rle = 0U;
        const int64_t start = esp_timer_get_time();
        frame_len = hb_la_chmajor_emit_raw_frame(
            raw, s_cfg.block_bytes, s_cfg.channel_count, stage,
            HB_LA_CHMAJOR_MAX_BLOCK_BYTES + 1024U, &iter_raw, &iter_rle);
        const uint32_t us = (uint32_t)(esp_timer_get_time() - start);
        if (frame_len == 0U) {
            heap_caps_free(raw);
            heap_caps_free(stage);
            return ESP_ERR_INVALID_SIZE;
        }
        if (us < min_us) {
            min_us = us;
        }
        if (us > max_us) {
            max_us = us;
        }
        total_us += us;
        raw_channels = iter_raw;
        rle_channels = iter_rle;
    }
    const uint64_t elapsed_us = (uint64_t)(esp_timer_get_time() - bench_start);

    s_info.state = HB_LA_CHMAJOR_STATE_DONE;
    s_info.completed_iterations = s_cfg.iterations;
    s_info.output_bytes_per_block = frame_len;
    s_info.raw_fallback_channels = raw_channels;
    s_info.rle_channels = rle_channels;
    s_info.checksum = hb_la_chmajor_checksum32(stage, frame_len);
    s_info.encode_min_us = min_us == UINT32_MAX ? 0U : min_us;
    s_info.encode_avg_us =
        s_cfg.iterations != 0U ? (uint32_t)(total_us / s_cfg.iterations) : 0U;
    s_info.encode_max_us = max_us;
    s_info.input_bytes = (uint64_t)s_cfg.block_bytes * s_cfg.iterations;
    s_info.output_bytes = (uint64_t)frame_len * s_cfg.iterations;
    s_info.elapsed_us = elapsed_us;
    s_info.encode_total_us = total_us;
    if (elapsed_us != 0U) {
        s_info.mbps_x1000 =
            (uint32_t)((s_info.input_bytes * 1000ULL) / elapsed_us);
    }

    heap_caps_free(raw);
    heap_caps_free(stage);
    return ESP_OK;
}

static void hb_la_chmajor_spi_fill_bus(spi_bus_config_t *buscfg)
{
    memset(buscfg, 0, sizeof(*buscfg));
    buscfg->data0_io_num = 29;
    buscfg->data1_io_num = 31;
    buscfg->sclk_io_num = 30;
    buscfg->data2_io_num = 33;
    buscfg->data3_io_num = 32;
    buscfg->data4_io_num = 34;
    buscfg->data5_io_num = 35;
    buscfg->data6_io_num = 36;
    buscfg->data7_io_num = 37;
    buscfg->max_transfer_sz = s_cfg.spi_chunk_bytes;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
    buscfg->dma_burst_size = 32;
#endif
    buscfg->flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_OCTAL;
}

static void hb_la_chmajor_record_spi_regs(spi_transaction_t *trans)
{
    s_info.spi_result_flags = trans != NULL ? trans->flags : 0U;
    s_info.spi_misc_reg = GPSPI2.misc.val;
    s_info.spi_ctrl_reg = GPSPI2.ctrl.val;
    s_info.spi_user_reg = GPSPI2.user.val;
    s_info.spi_user1_reg = GPSPI2.user1.val;
    s_info.spi_user2_reg = GPSPI2.user2.val;
    s_info.spi_ms_dlen_reg = GPSPI2.ms_dlen.val;
}

static esp_err_t hb_la_chmajor_spi_start(spi_device_handle_t *out_dev)
{
    if (out_dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_dev = NULL;
    spi_bus_config_t buscfg;
    hb_la_chmajor_spi_fill_bus(&buscfg);
    esp_err_t ret = spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        return ret;
    }

    spi_device_interface_config_t devcfg = {
        .command_bits = (uint8_t)s_cfg.spi_cmd_bits,
        .address_bits = (uint8_t)s_cfg.spi_addr_bits,
        .dummy_bits = (uint8_t)s_cfg.spi_dummy_bits,
        .mode = 0,
        .clock_speed_hz = (int)s_cfg.spi_clock_hz,
        .spics_io_num = 28,
        .flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY,
        .queue_size = (int)(s_cfg.spi_queue_depth != 0U ?
                            s_cfg.spi_queue_depth : 1U),
        .pre_cb = hb_la_chmajor_spi_pre_cb,
    };
    s_ospi_dtr_active = (s_cfg.flags & HB_LA_CHMAJOR_FLAG_SPI_DDR) != 0U;
    if (s_cfg.flags & HB_LA_CHMAJOR_FLAG_SPI_DDR) {
        devcfg.flags |= SPI_DEVICE_DDRCLK;
    }
    ret = spi_bus_add_device(SPI2_HOST, &devcfg, out_dev);
    if (ret != ESP_OK) {
        (void)spi_bus_free(SPI2_HOST);
    }
    return ret;
}

static void hb_la_chmajor_spi_stop(spi_device_handle_t dev)
{
    if (dev != NULL) {
        (void)spi_bus_remove_device(dev);
    }
    (void)spi_bus_free(SPI2_HOST);
    s_ospi_dtr_active = false;
}

static esp_err_t hb_la_chmajor_spi_rx_once(spi_device_handle_t dev,
                                           uint8_t *rx, uint32_t chunk,
                                           uint32_t *elapsed_us,
                                           uint32_t *result_flags)
{
    if (elapsed_us != NULL) {
        *elapsed_us = 0U;
    }
    if (result_flags != NULL) {
        *result_flags = 0U;
    }
    if (dev == NULL || rx == NULL || chunk == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    spi_transaction_t trans = {
        .flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL,
        .rxlength = chunk * 8U,
        .rx_buffer = rx,
    };
    if (s_cfg.flags & HB_LA_CHMAJOR_FLAG_SPI_OCTAL) {
        trans.flags |= SPI_TRANS_MODE_OCT;
    }

    const int64_t start = esp_timer_get_time();
    esp_err_t ret = spi_device_polling_transmit(dev, &trans);
    const uint32_t us = (uint32_t)(esp_timer_get_time() - start);
    hb_la_chmajor_record_spi_regs(&trans);
    if (elapsed_us != NULL) {
        *elapsed_us = us;
    }
    if (result_flags != NULL) {
        *result_flags = trans.flags;
    }
    if (ret == ESP_OK &&
        (trans.flags & (SPI_TRANS_DMA_RX_FAIL | SPI_TRANS_DMA_TX_FAIL)) != 0U) {
        ret = ESP_ERR_INVALID_RESPONSE;
    }
    return ret;
}

static esp_err_t hb_la_chmajor_run_ospi_rx(void)
{
    uint32_t chunk = s_cfg.spi_chunk_bytes != 0U ?
        s_cfg.spi_chunk_bytes : s_cfg.block_bytes;
    if (chunk == 0U || chunk > HB_LA_CHMAJOR_MAX_BLOCK_BYTES ||
        (chunk & 3U) != 0U || s_cfg.iterations == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    hb_la_chmajor_reset_info(HB_LA_CHMAJOR_MODE_OSPI_RX);
    s_info.spi_chunk_bytes = chunk;

    uint8_t *rx = heap_caps_aligned_alloc(
        64, chunk, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (rx == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memset(rx, 0xa5, chunk);

    spi_device_handle_t dev = NULL;
    esp_err_t ret = hb_la_chmajor_spi_start(&dev);
    if (ret != ESP_OK) {
        s_info.last_error = (uint32_t)ret;
        s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
        heap_caps_free(rx);
        return ret;
    }

    uint32_t min_us = UINT32_MAX;
    uint32_t max_us = 0U;
    uint64_t total_us = 0U;
    const int64_t bench_start = esp_timer_get_time();
    for (uint32_t i = 0; i < s_cfg.iterations; i++) {
        uint32_t us = 0U;
        ret = hb_la_chmajor_spi_rx_once(dev, rx, chunk, &us, NULL);
        if (ret != ESP_OK) {
            s_info.last_error = (uint32_t)ret;
            s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
            break;
        }
        if (us < min_us) {
            min_us = us;
        }
        if (us > max_us) {
            max_us = us;
        }
        total_us += us;
        s_info.completed_iterations++;
    }
    const uint64_t elapsed_us = (uint64_t)(esp_timer_get_time() - bench_start);

    if (ret == ESP_OK) {
        s_info.state = HB_LA_CHMAJOR_STATE_DONE;
        s_info.last_error = ESP_OK;
    }
    if (ret == ESP_OK) {
        hb_la_chmajor_fill_sentinel(rx, chunk);
        uint32_t us = 0U;
        ret = hb_la_chmajor_spi_rx_once(dev, rx, chunk, &us, NULL);
        if (ret == ESP_OK) {
            s_info.spi_sentinel_unchanged =
                hb_la_chmajor_count_sentinel(rx, chunk);
        } else {
            s_info.last_error = (uint32_t)ret;
            s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
        }
    }
    s_info.ospi_completed_iterations = s_info.completed_iterations;
    s_info.ospi_min_us = min_us == UINT32_MAX ? 0U : min_us;
    s_info.ospi_avg_us = s_info.completed_iterations != 0U ?
        (uint32_t)(total_us / s_info.completed_iterations) : 0U;
    s_info.ospi_max_us = max_us;
    s_info.encode_min_us = min_us == UINT32_MAX ? 0U : min_us;
    s_info.encode_avg_us = s_info.completed_iterations != 0U ?
        (uint32_t)(total_us / s_info.completed_iterations) : 0U;
    s_info.encode_max_us = max_us;
    s_info.input_bytes = (uint64_t)chunk * s_info.completed_iterations;
    s_info.output_bytes = s_info.input_bytes;
    s_info.elapsed_us = elapsed_us;
    s_info.encode_total_us = total_us;
    s_info.checksum = hb_la_chmajor_checksum32(rx, chunk);
    if (elapsed_us != 0U) {
        s_info.mbps_x1000 =
            (uint32_t)((s_info.input_bytes * 1000ULL) / elapsed_us);
    }

    hb_la_chmajor_spi_stop(dev);
    heap_caps_free(rx);
    return ret;
}

typedef struct hb_la_chmajor_combined_ctx hb_la_chmajor_combined_ctx_t;

typedef struct {
    hb_la_chmajor_combined_ctx_t *ctx;
    uint32_t worker;
} hb_la_chmajor_encoder_task_arg_t;

struct hb_la_chmajor_combined_ctx {
    SemaphoreHandle_t lock;
    SemaphoreHandle_t raw_ready_sem;
    spi_device_handle_t spi_dev;
    dma2d_pool_handle_t dma2d_pool;
    uint8_t *rx_ring[HB_LA_CHMAJOR_RAW_RING_DEPTH];
    uint8_t *encode_raw;
    uint8_t *stage[HB_LA_CHMAJOR_MAX_WORKERS];
    uint8_t *psram;
    hb_la_chmajor_dma2d_worker_t dma2d_worker[HB_LA_CHMAJOR_MAX_WORKERS];
    hb_la_chmajor_encoder_task_arg_t worker_arg[HB_LA_CHMAJOR_MAX_WORKERS];
    uint32_t chunk;
    uint32_t stage_bytes;
    uint32_t psram_stride;
    uint32_t iterations;
    uint32_t worker_count;
    bool stop;
    bool ospi_done;
    uint32_t encoder_started_workers;
    uint32_t encoder_done_workers;
    esp_err_t first_error;
    uint32_t ring_used;
    uint32_t rx_inflight;
    uint32_t ring_write_index;
    uint32_t ring_high_watermark;
    uint32_t ring_overflow;
    uint32_t rx_completed;
    uint32_t encode_next;
    uint32_t encode_completed;
    uint32_t output_bytes_per_block;
    uint32_t raw_channels;
    uint32_t rle_channels;
    uint32_t checksum;
    uint32_t encode_min_us;
    uint32_t encode_max_us;
    uint32_t ospi_min_us;
    uint32_t ospi_max_us;
    uint32_t dma2d_max_us;
    uint32_t total_max_us;
    uint32_t dma2d_count;
    uint64_t encode_total_us;
    uint64_t ospi_total_us;
    uint64_t dma2d_total_us;
    uint64_t total_total_us;
    uint64_t output_bytes;
};

static uint32_t hb_la_chmajor_combined_occupancy(
    const hb_la_chmajor_combined_ctx_t *ctx)
{
    return ctx->ring_used + ctx->rx_inflight;
}

static void hb_la_chmajor_combined_update_high_locked(
    hb_la_chmajor_combined_ctx_t *ctx)
{
    const uint32_t occupancy = hb_la_chmajor_combined_occupancy(ctx);
    if (occupancy > ctx->ring_high_watermark) {
        ctx->ring_high_watermark = occupancy;
    }
}

static void hb_la_chmajor_combined_set_error_locked(
    hb_la_chmajor_combined_ctx_t *ctx, esp_err_t err)
{
    if (ctx->first_error == ESP_OK) {
        ctx->first_error = err;
    }
    ctx->stop = true;
}

static void hb_la_chmajor_combined_wake_workers(
    hb_la_chmajor_combined_ctx_t *ctx)
{
    for (uint32_t i = 0; i < HB_LA_CHMAJOR_MAX_WORKERS; i++) {
        if (ctx->raw_ready_sem != NULL) {
            xSemaphoreGive(ctx->raw_ready_sem);
        }
    }
}

static void hb_la_chmajor_ospi_task(void *arg)
{
    hb_la_chmajor_combined_ctx_t *ctx = (hb_la_chmajor_combined_ctx_t *)arg;
    for (uint32_t i = 0; i < ctx->iterations; i++) {
        xSemaphoreTake(ctx->lock, portMAX_DELAY);
        if (ctx->stop) {
            xSemaphoreGive(ctx->lock);
            break;
        }
        if (hb_la_chmajor_combined_occupancy(ctx) >=
            HB_LA_CHMAJOR_RAW_RING_DEPTH) {
            ctx->ring_overflow++;
            hb_la_chmajor_combined_set_error_locked(ctx, ESP_ERR_NO_MEM);
            xSemaphoreGive(ctx->lock);
            hb_la_chmajor_combined_wake_workers(ctx);
            break;
        }
        const uint32_t slot = ctx->ring_write_index;
        ctx->ring_write_index =
            (slot + 1U) % HB_LA_CHMAJOR_RAW_RING_DEPTH;
        ctx->rx_inflight = 1U;
        hb_la_chmajor_combined_update_high_locked(ctx);
        xSemaphoreGive(ctx->lock);

        uint32_t rx_us = 0U;
        esp_err_t ret = hb_la_chmajor_spi_rx_once(
            ctx->spi_dev, ctx->rx_ring[slot], ctx->chunk, &rx_us, NULL);

        xSemaphoreTake(ctx->lock, portMAX_DELAY);
        ctx->rx_inflight = 0U;
        if (ret != ESP_OK) {
            hb_la_chmajor_combined_set_error_locked(ctx, ret);
            xSemaphoreGive(ctx->lock);
            hb_la_chmajor_combined_wake_workers(ctx);
            break;
        }
        ctx->ring_used++;
        ctx->rx_completed++;
        if (rx_us < ctx->ospi_min_us) {
            ctx->ospi_min_us = rx_us;
        }
        if (rx_us > ctx->ospi_max_us) {
            ctx->ospi_max_us = rx_us;
        }
        ctx->ospi_total_us += rx_us;
        hb_la_chmajor_combined_update_high_locked(ctx);
        xSemaphoreGive(ctx->lock);
        xSemaphoreGive(ctx->raw_ready_sem);
    }

    xSemaphoreTake(ctx->lock, portMAX_DELAY);
    ctx->ospi_done = true;
    xSemaphoreGive(ctx->lock);
    hb_la_chmajor_combined_wake_workers(ctx);
    vTaskDelete(NULL);
}

static void hb_la_chmajor_encoder_task(void *arg)
{
    hb_la_chmajor_encoder_task_arg_t *task_arg =
        (hb_la_chmajor_encoder_task_arg_t *)arg;
    hb_la_chmajor_combined_ctx_t *ctx = task_arg->ctx;
    const uint32_t worker = task_arg->worker;
    uint8_t *stage = ctx->stage[worker];

    while (true) {
        xSemaphoreTake(ctx->lock, portMAX_DELAY);
        if (ctx->stop || ctx->encode_next >= ctx->iterations) {
            xSemaphoreGive(ctx->lock);
            break;
        }
        const uint32_t seq = ctx->encode_next++;
        xSemaphoreGive(ctx->lock);

        if (xSemaphoreTake(ctx->raw_ready_sem, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        xSemaphoreTake(ctx->lock, portMAX_DELAY);
        if (ctx->stop) {
            xSemaphoreGive(ctx->lock);
            break;
        }
        xSemaphoreGive(ctx->lock);

        uint32_t raw_channels = 0U;
        uint32_t rle_channels = 0U;
        const int64_t total_start = esp_timer_get_time();
        const int64_t encode_start = esp_timer_get_time();
        const uint32_t frame_len = hb_la_chmajor_emit_raw_frame(
            ctx->encode_raw, s_cfg.block_bytes, s_cfg.channel_count, stage,
            ctx->stage_bytes, &raw_channels, &rle_channels);
        const uint32_t encode_us =
            (uint32_t)(esp_timer_get_time() - encode_start);
        if (frame_len == 0U || frame_len > ctx->psram_stride) {
            xSemaphoreTake(ctx->lock, portMAX_DELAY);
            hb_la_chmajor_combined_set_error_locked(
                ctx, frame_len == 0U ? ESP_ERR_INVALID_SIZE :
                                       ESP_ERR_INVALID_ARG);
            xSemaphoreGive(ctx->lock);
            hb_la_chmajor_combined_wake_workers(ctx);
            break;
        }

        xSemaphoreTake(ctx->lock, portMAX_DELAY);
        if (ctx->ring_used == 0U) {
            hb_la_chmajor_combined_set_error_locked(ctx, ESP_ERR_INVALID_STATE);
            xSemaphoreGive(ctx->lock);
            hb_la_chmajor_combined_wake_workers(ctx);
            break;
        }
        ctx->ring_used--;
        ctx->encode_completed++;
        if (encode_us < ctx->encode_min_us) {
            ctx->encode_min_us = encode_us;
        }
        if (encode_us > ctx->encode_max_us) {
            ctx->encode_max_us = encode_us;
        }
        ctx->encode_total_us += encode_us;
        ctx->output_bytes_per_block = frame_len;
        ctx->raw_channels = raw_channels;
        ctx->rle_channels = rle_channels;
        ctx->checksum = hb_la_chmajor_checksum32(stage, frame_len);
        xSemaphoreGive(ctx->lock);

        uint32_t dma2d_us = 0U;
        esp_err_t ret = hb_la_chmajor_dma2d_copy_linear(
            ctx->dma2d_pool, &ctx->dma2d_worker[worker], stage,
            ctx->psram + (uint64_t)seq * ctx->psram_stride, frame_len,
            &dma2d_us);
        const uint32_t total_us =
            (uint32_t)(esp_timer_get_time() - total_start);

        xSemaphoreTake(ctx->lock, portMAX_DELAY);
        if (ret != ESP_OK) {
            hb_la_chmajor_combined_set_error_locked(ctx, ret);
            xSemaphoreGive(ctx->lock);
            hb_la_chmajor_combined_wake_workers(ctx);
            break;
        }
        ctx->dma2d_count++;
        ctx->dma2d_total_us += dma2d_us;
        ctx->output_bytes += frame_len;
        if (dma2d_us > ctx->dma2d_max_us) {
            ctx->dma2d_max_us = dma2d_us;
        }
        ctx->total_total_us += total_us;
        if (total_us > ctx->total_max_us) {
            ctx->total_max_us = total_us;
        }
        xSemaphoreGive(ctx->lock);
    }

    xSemaphoreTake(ctx->lock, portMAX_DELAY);
    ctx->encoder_done_workers++;
    xSemaphoreGive(ctx->lock);
    hb_la_chmajor_combined_wake_workers(ctx);
    vTaskDelete(NULL);
}

static void hb_la_chmajor_combined_cleanup(
    hb_la_chmajor_combined_ctx_t *ctx)
{
    if (ctx->spi_dev != NULL) {
        hb_la_chmajor_spi_stop(ctx->spi_dev);
        ctx->spi_dev = NULL;
    }
    if (ctx->dma2d_pool != NULL) {
        (void)dma2d_release_pool(ctx->dma2d_pool);
        ctx->dma2d_pool = NULL;
    }
    for (uint32_t i = 0; i < HB_LA_CHMAJOR_RAW_RING_DEPTH; i++) {
        heap_caps_free(ctx->rx_ring[i]);
        ctx->rx_ring[i] = NULL;
    }
    for (uint32_t i = 0; i < HB_LA_CHMAJOR_MAX_WORKERS; i++) {
        heap_caps_free(ctx->stage[i]);
        ctx->stage[i] = NULL;
        hb_la_chmajor_dma2d_worker_deinit(&ctx->dma2d_worker[i]);
    }
    heap_caps_free(ctx->encode_raw);
    ctx->encode_raw = NULL;
    heap_caps_free(ctx->psram);
    ctx->psram = NULL;
    if (ctx->raw_ready_sem != NULL) {
        vSemaphoreDelete(ctx->raw_ready_sem);
        ctx->raw_ready_sem = NULL;
    }
    if (ctx->lock != NULL) {
        vSemaphoreDelete(ctx->lock);
        ctx->lock = NULL;
    }
}

static esp_err_t hb_la_chmajor_combined_alloc(
    hb_la_chmajor_combined_ctx_t *ctx)
{
    ctx->stage_bytes = HB_LA_CHMAJOR_MAX_BLOCK_BYTES + 1024U;
    ctx->lock = xSemaphoreCreateMutex();
    ctx->raw_ready_sem = xSemaphoreCreateCounting(
        HB_LA_CHMAJOR_RAW_RING_DEPTH, 0U);
    if (ctx->lock == NULL || ctx->raw_ready_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }

    ctx->encode_raw = heap_caps_aligned_alloc(
        HB_LA_CHMAJOR_CACHE_LINE_BYTES, s_cfg.block_bytes,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (ctx->encode_raw == NULL) {
        return ESP_ERR_NO_MEM;
    }
    for (uint32_t i = 0; i < HB_LA_CHMAJOR_RAW_RING_DEPTH; i++) {
        ctx->rx_ring[i] = heap_caps_aligned_alloc(
            HB_LA_CHMAJOR_CACHE_LINE_BYTES, ctx->chunk,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
        if (ctx->rx_ring[i] == NULL) {
            return ESP_ERR_NO_MEM;
        }
        memset(ctx->rx_ring[i], 0xa5, ctx->chunk);
    }
    for (uint32_t i = 0; i < ctx->worker_count; i++) {
        ctx->stage[i] = heap_caps_aligned_alloc(
            HB_LA_CHMAJOR_CACHE_LINE_BYTES, ctx->stage_bytes,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
        if (ctx->stage[i] == NULL ||
            hb_la_chmajor_dma2d_worker_init(&ctx->dma2d_worker[i]) != ESP_OK) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

static esp_err_t hb_la_chmajor_run_ospi_encoder(void)
{
    uint32_t chunk = s_cfg.spi_chunk_bytes != 0U ?
        s_cfg.spi_chunk_bytes : s_cfg.block_bytes;
    if (!hb_la_chmajor_config_valid(s_cfg.block_bytes, s_cfg.channel_count) ||
        chunk == 0U || chunk > HB_LA_CHMAJOR_MAX_BLOCK_BYTES ||
        (chunk & 3U) != 0U || s_cfg.iterations == 0U ||
        s_cfg.worker_count == 0U ||
        s_cfg.worker_count > HB_LA_CHMAJOR_MAX_WORKERS) {
        return ESP_ERR_INVALID_ARG;
    }

    hb_la_chmajor_reset_info(HB_LA_CHMAJOR_MODE_OSPI_ENCODER);
    s_info.spi_chunk_bytes = chunk;
    s_info.worker_count = s_cfg.worker_count;
    s_info.raw_ring_depth = HB_LA_CHMAJOR_RAW_RING_DEPTH;

    hb_la_chmajor_combined_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.chunk = chunk;
    ctx.iterations = s_cfg.iterations;
    ctx.worker_count = s_cfg.worker_count;
    ctx.first_error = ESP_OK;
    ctx.encode_min_us = UINT32_MAX;
    ctx.ospi_min_us = UINT32_MAX;

    esp_err_t ret = hb_la_chmajor_combined_alloc(&ctx);
    if (ret != ESP_OK) {
        hb_la_chmajor_combined_cleanup(&ctx);
        return ret;
    }

    hb_la_chmajor_fill_worst_case(ctx.encode_raw, s_cfg.block_bytes,
                                  s_cfg.channel_count, s_cfg.pattern);
    uint32_t warm_raw_channels = 0U;
    uint32_t warm_rle_channels = 0U;
    const uint32_t warm_frame_len = hb_la_chmajor_emit_raw_frame(
        ctx.encode_raw, s_cfg.block_bytes, s_cfg.channel_count, ctx.stage[0],
        ctx.stage_bytes, &warm_raw_channels, &warm_rle_channels);
    if (warm_frame_len == 0U) {
        hb_la_chmajor_combined_cleanup(&ctx);
        return ESP_ERR_INVALID_SIZE;
    }
    ctx.output_bytes_per_block = warm_frame_len;
    ctx.raw_channels = warm_raw_channels;
    ctx.rle_channels = warm_rle_channels;
    ctx.checksum = hb_la_chmajor_checksum32(ctx.stage[0], warm_frame_len);
    ctx.psram_stride = hb_la_chmajor_cache_sync_len(warm_frame_len);
    const uint64_t psram_bytes =
        (uint64_t)ctx.psram_stride * (uint64_t)ctx.iterations;
    if (psram_bytes == 0ULL || psram_bytes > (uint64_t)SIZE_MAX) {
        hb_la_chmajor_combined_cleanup(&ctx);
        return ESP_ERR_INVALID_SIZE;
    }
    ctx.psram = heap_caps_aligned_alloc(
        HB_LA_CHMAJOR_CACHE_LINE_BYTES, (size_t)psram_bytes,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (ctx.psram == NULL) {
        hb_la_chmajor_combined_cleanup(&ctx);
        return ESP_ERR_NO_MEM;
    }

    dma2d_pool_config_t pool_config = {
        .pool_id = 0,
        .intr_priority = 0,
    };
    ret = dma2d_acquire_pool(&pool_config, &ctx.dma2d_pool);
    if (ret != ESP_OK) {
        hb_la_chmajor_combined_cleanup(&ctx);
        return ret;
    }

    ret = hb_la_chmajor_spi_start(&ctx.spi_dev);
    if (ret != ESP_OK) {
        hb_la_chmajor_combined_cleanup(&ctx);
        return ret;
    }

    const int64_t bench_start = esp_timer_get_time();
    BaseType_t ok = pdPASS;
    for (uint32_t i = 0; i < ctx.worker_count; i++) {
        ctx.worker_arg[i].ctx = &ctx;
        ctx.worker_arg[i].worker = i;
        ok = xTaskCreatePinnedToCore(
            hb_la_chmajor_encoder_task, i == 0U ? "chm_enc0" : "chm_enc1",
            HB_LA_CHMAJOR_TASK_STACK_WORDS, &ctx.worker_arg[i],
            HB_LA_CHMAJOR_ENCODER_TASK_PRIORITY, NULL,
            (i + 1U) % portNUM_PROCESSORS);
        if (ok != pdPASS) {
            xSemaphoreTake(ctx.lock, portMAX_DELAY);
            ctx.ospi_done = true;
            hb_la_chmajor_combined_set_error_locked(&ctx, ESP_ERR_NO_MEM);
            xSemaphoreGive(ctx.lock);
            hb_la_chmajor_combined_wake_workers(&ctx);
            break;
        }
        xSemaphoreTake(ctx.lock, portMAX_DELAY);
        ctx.encoder_started_workers++;
        xSemaphoreGive(ctx.lock);
    }
    if (ok == pdPASS) {
        ok = xTaskCreatePinnedToCore(
            hb_la_chmajor_ospi_task, "chm_ospi",
            HB_LA_CHMAJOR_TASK_STACK_WORDS, &ctx,
            HB_LA_CHMAJOR_OSPI_TASK_PRIORITY, NULL, 0);
        if (ok != pdPASS) {
            xSemaphoreTake(ctx.lock, portMAX_DELAY);
            ctx.ospi_done = true;
            hb_la_chmajor_combined_set_error_locked(&ctx, ESP_ERR_NO_MEM);
            xSemaphoreGive(ctx.lock);
            hb_la_chmajor_combined_wake_workers(&ctx);
        }
    }

    const int64_t deadline = bench_start + 120000000LL;
    while (true) {
        xSemaphoreTake(ctx.lock, portMAX_DELAY);
        const bool done =
            ctx.ospi_done &&
            ctx.encoder_done_workers >= ctx.encoder_started_workers;
        xSemaphoreGive(ctx.lock);
        if (done) {
            break;
        }
        if (esp_timer_get_time() > deadline) {
            xSemaphoreTake(ctx.lock, portMAX_DELAY);
            hb_la_chmajor_combined_set_error_locked(&ctx, ESP_ERR_TIMEOUT);
            xSemaphoreGive(ctx.lock);
            hb_la_chmajor_combined_wake_workers(&ctx);
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    const uint64_t elapsed_us = (uint64_t)(esp_timer_get_time() - bench_start);

    xSemaphoreTake(ctx.lock, portMAX_DELAY);
    ret = ctx.first_error;
    s_info.state = ret == ESP_OK ? HB_LA_CHMAJOR_STATE_DONE :
                                   HB_LA_CHMAJOR_STATE_ERROR;
    s_info.last_error = (uint32_t)ret;
    s_info.completed_iterations = ctx.encode_completed;
    s_info.ospi_completed_iterations = ctx.rx_completed;
    s_info.raw_ring_high_watermark = ctx.ring_high_watermark;
    s_info.raw_ring_overflow = ctx.ring_overflow;
    s_info.output_bytes_per_block = ctx.output_bytes_per_block;
    s_info.raw_fallback_channels = ctx.raw_channels;
    s_info.rle_channels = ctx.rle_channels;
    s_info.checksum = ctx.checksum;
    s_info.encode_min_us = ctx.encode_min_us == UINT32_MAX ? 0U :
        ctx.encode_min_us;
    s_info.encode_avg_us = ctx.encode_completed != 0U ?
        (uint32_t)(ctx.encode_total_us / ctx.encode_completed) : 0U;
    s_info.encode_max_us = ctx.encode_max_us;
    s_info.ospi_min_us = ctx.ospi_min_us == UINT32_MAX ? 0U :
        ctx.ospi_min_us;
    s_info.ospi_avg_us = ctx.rx_completed != 0U ?
        (uint32_t)(ctx.ospi_total_us / ctx.rx_completed) : 0U;
    s_info.ospi_max_us = ctx.ospi_max_us;
    s_info.dma2d_write_count = ctx.dma2d_count;
    s_info.dma2d_write_avg_us = ctx.dma2d_count != 0U ?
        (uint32_t)(ctx.dma2d_total_us / ctx.dma2d_count) : 0U;
    s_info.dma2d_write_max_us = ctx.dma2d_max_us;
    s_info.total_avg_us = ctx.dma2d_count != 0U ?
        (uint32_t)(ctx.total_total_us / ctx.dma2d_count) : 0U;
    s_info.total_max_us = ctx.total_max_us;
    s_info.input_bytes = (uint64_t)chunk * ctx.rx_completed;
    s_info.output_bytes = ctx.output_bytes;
    s_info.elapsed_us = elapsed_us;
    s_info.encode_total_us = ctx.encode_total_us;
    if (elapsed_us != 0U) {
        s_info.mbps_x1000 =
            (uint32_t)((s_info.input_bytes * 1000ULL) / elapsed_us);
    }
    xSemaphoreGive(ctx.lock);

    hb_la_chmajor_combined_cleanup(&ctx);
    return ret;
}

static esp_err_t hb_la_chmajor_config(uint32_t selector, uint32_t value)
{
    switch (selector) {
    case 1:
        s_cfg.iterations = value != 0U ? value : HB_LA_CHMAJOR_DEFAULT_ITERATIONS;
        return ESP_OK;
    case 2:
        s_cfg.block_bytes = value != 0U ? value : HB_LA_CHMAJOR_DEFAULT_BLOCK_BYTES;
        return ESP_OK;
    case 3:
        s_cfg.channel_count = value != 0U ? value : HB_LA_CHMAJOR_DEFAULT_CHANNELS;
        return ESP_OK;
    case 4:
        s_cfg.pattern = value;
        return ESP_OK;
    case 5:
        s_cfg.spi_clock_hz = value != 0U ? value : HB_LA_CHMAJOR_DEFAULT_SPI_CLOCK_HZ;
        return ESP_OK;
    case 6:
        s_cfg.spi_chunk_bytes = value != 0U ? value : s_cfg.block_bytes;
        return ESP_OK;
    case 7:
        s_cfg.spi_queue_depth = value != 0U ? value : HB_LA_CHMAJOR_DEFAULT_SPI_QUEUE_DEPTH;
        return ESP_OK;
    case 8:
        s_cfg.flags = value;
        return ESP_OK;
    case 9:
        if (value > 16U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_cfg.spi_cmd_bits = value;
        return ESP_OK;
    case 10:
        if (value > 32U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_cfg.spi_addr_bits = value;
        return ESP_OK;
    case 11:
        if (value > 255U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_cfg.spi_dummy_bits = value;
        return ESP_OK;
    case 12:
        if (value == 0U || value > HB_LA_CHMAJOR_MAX_WORKERS) {
            return ESP_ERR_INVALID_ARG;
        }
        s_cfg.worker_count = value;
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

bool hb_la_chmajor_bench_control_xfer_cb(
    uint8_t rhport, uint8_t stage,
    tusb_control_request_t const *request)
{
    if (stage != CONTROL_STAGE_SETUP ||
        request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) {
        return false;
    }

    switch (request->bRequest) {
    case HBPROBE_REQ_LA_CHMAJOR_BENCH_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hb_la_chmajor_config(selector, value);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_CHMAJOR_BENCH_START: {
        uint32_t mode = request->wValue;
        esp_err_t ret;
        if (mode == HB_LA_CHMAJOR_MODE_ENCODER) {
            ret = hb_la_chmajor_run_encoder();
        } else if (mode == HB_LA_CHMAJOR_MODE_OSPI_RX) {
            ret = hb_la_chmajor_run_ospi_rx();
        } else if (mode == HB_LA_CHMAJOR_MODE_OSPI_ENCODER) {
            ret = hb_la_chmajor_run_ospi_encoder();
        } else {
            ret = ESP_ERR_INVALID_ARG;
        }
        if (ret != ESP_OK && s_info.magic != HBPROBE_LA_CHMAJOR_BENCH_MAGIC) {
            hb_la_chmajor_reset_info(mode);
            s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
        }
        s_info.last_error = (uint32_t)ret;
        return tud_control_status(rhport, request);
    }
    case HBPROBE_REQ_LA_CHMAJOR_BENCH_STATUS:
        if (s_info.magic != HBPROBE_LA_CHMAJOR_BENCH_MAGIC) {
            hb_la_chmajor_reset_info(0U);
        }
        return tud_control_xfer(rhport, request, &s_info, sizeof(s_info));
    case HBPROBE_REQ_LA_CHMAJOR_BENCH_CLEAR:
        hb_la_chmajor_reset_info(0U);
        return tud_control_status(rhport, request);
    default:
        return false;
    }
}
