#include "hb_la_chmajor_bench.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "hbprobe_usb.h"
#include "soc/spi_struct.h"
#include "tusb.h"

#define HB_LA_CHMAJOR_VERSION 1U
#define HB_LA_CHMAJOR_STATE_IDLE 0U
#define HB_LA_CHMAJOR_STATE_DONE 2U
#define HB_LA_CHMAJOR_STATE_ERROR 3U
#define HB_LA_CHMAJOR_MODE_ENCODER 1U
#define HB_LA_CHMAJOR_MODE_OSPI_RX 2U
#define HB_LA_CHMAJOR_DEFAULT_CHANNELS 16U
#define HB_LA_CHMAJOR_DEFAULT_WORDS_PER_CHANNEL 252U
#define HB_LA_CHMAJOR_DEFAULT_BLOCK_BYTES \
    (HB_LA_CHMAJOR_DEFAULT_CHANNELS * HB_LA_CHMAJOR_DEFAULT_WORDS_PER_CHANNEL * sizeof(uint64_t))
#define HB_LA_CHMAJOR_MAX_BLOCK_BYTES (64U * 1024U)
#define HB_LA_CHMAJOR_DEFAULT_ITERATIONS 1024U
#define HB_LA_CHMAJOR_DEFAULT_SPI_CLOCK_HZ 40000000U
#define HB_LA_CHMAJOR_DEFAULT_SPI_QUEUE_DEPTH 4U
#define HB_LA_CHMAJOR_FLAG_SPI_DDR (1U << 0)
#define HB_LA_CHMAJOR_FLAG_SPI_OCTAL (1U << 1)
#define HB_LA_CHMAJOR_FLAG_SPI_DTR_HALF_BITLEN (1U << 2)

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
};

static hbprobe_la_chmajor_bench_info_t s_info;
static bool s_ospi_dtr_active;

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
    buscfg->dma_burst_size = 32;
    buscfg->flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_OCTAL;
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

    spi_bus_config_t buscfg;
    hb_la_chmajor_spi_fill_bus(&buscfg);
    esp_err_t ret = spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        s_info.last_error = (uint32_t)ret;
        s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
        heap_caps_free(rx);
        return ret;
    }

    spi_device_handle_t dev = NULL;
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
    ret = spi_bus_add_device(SPI2_HOST, &devcfg, &dev);
    if (ret != ESP_OK) {
        s_info.last_error = (uint32_t)ret;
        s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
        (void)spi_bus_free(SPI2_HOST);
        heap_caps_free(rx);
        return ret;
    }

    uint32_t min_us = UINT32_MAX;
    uint32_t max_us = 0U;
    uint64_t total_us = 0U;
    const int64_t bench_start = esp_timer_get_time();
    for (uint32_t i = 0; i < s_cfg.iterations; i++) {
        spi_transaction_t trans = {
            .flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL,
            .rxlength = chunk * 8U,
            .rx_buffer = rx,
        };
        if (s_cfg.flags & HB_LA_CHMAJOR_FLAG_SPI_OCTAL) {
            trans.flags |= SPI_TRANS_MODE_OCT;
        }
        const int64_t start = esp_timer_get_time();
        ret = spi_device_polling_transmit(dev, &trans);
        const uint32_t us = (uint32_t)(esp_timer_get_time() - start);
        s_info.spi_result_flags = trans.flags;
        s_info.spi_misc_reg = GPSPI2.misc.val;
        s_info.spi_ctrl_reg = GPSPI2.ctrl.val;
        s_info.spi_user_reg = GPSPI2.user.val;
        s_info.spi_user1_reg = GPSPI2.user1.val;
        s_info.spi_user2_reg = GPSPI2.user2.val;
        s_info.spi_ms_dlen_reg = GPSPI2.ms_dlen.val;
        if (ret != ESP_OK) {
            s_info.last_error = (uint32_t)ret;
            s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
            break;
        }
        if (trans.flags & (SPI_TRANS_DMA_RX_FAIL | SPI_TRANS_DMA_TX_FAIL)) {
            s_info.spi_result_flags = trans.flags;
            s_info.last_error = ESP_ERR_INVALID_RESPONSE;
            s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
            ret = ESP_ERR_INVALID_RESPONSE;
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
        spi_transaction_t trans = {
            .flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL,
            .rxlength = chunk * 8U,
            .rx_buffer = rx,
        };
        if (s_cfg.flags & HB_LA_CHMAJOR_FLAG_SPI_OCTAL) {
            trans.flags |= SPI_TRANS_MODE_OCT;
        }
        ret = spi_device_polling_transmit(dev, &trans);
        s_info.spi_result_flags = trans.flags;
        s_info.spi_misc_reg = GPSPI2.misc.val;
        s_info.spi_ctrl_reg = GPSPI2.ctrl.val;
        s_info.spi_user_reg = GPSPI2.user.val;
        s_info.spi_user1_reg = GPSPI2.user1.val;
        s_info.spi_user2_reg = GPSPI2.user2.val;
        s_info.spi_ms_dlen_reg = GPSPI2.ms_dlen.val;
        if (ret == ESP_OK) {
            s_info.spi_sentinel_unchanged =
                hb_la_chmajor_count_sentinel(rx, chunk);
        } else {
            s_info.last_error = (uint32_t)ret;
            s_info.state = HB_LA_CHMAJOR_STATE_ERROR;
        }
    }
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

    (void)spi_bus_remove_device(dev);
    (void)spi_bus_free(SPI2_HOST);
    heap_caps_free(rx);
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
