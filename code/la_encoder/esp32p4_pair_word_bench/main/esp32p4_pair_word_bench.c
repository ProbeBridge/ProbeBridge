#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/dedic_gpio.h"
#include "driver/gpio.h"
#include "driver/ppa.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_ldo_regulator.h"
#include "esp_private/dma2d.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/dedic_gpio_cpu_ll.h"
#include "hal/dma2d_types.h"
#include "soc/dma2d_channel.h"

#include "la_pair_word_pipeline.h"

#define BENCH_DMA_BLOCK_BYTES 32256U
#define BENCH_GROUP_BYTES 8U
#define BENCH_PAIR_COUNT 8U
#define BENCH_CHANNEL_COUNT 16U
#define BENCH_GROUP_COUNT (BENCH_DMA_BLOCK_BYTES / BENCH_GROUP_BYTES)
#define BENCH_SAMPLE_COUNT (BENCH_GROUP_COUNT * 4U)
#define BENCH_WORD_GROUPS 8U
#define BENCH_WORD_COUNT (BENCH_GROUP_COUNT / BENCH_WORD_GROUPS)
#define BENCH_RGB565_GROUPS_PER_ROW 2U
#define BENCH_RGB565_PAIR2_COUNT (BENCH_PAIR_COUNT / 2U)
#define BENCH_RGB565_IN_WIDTH_PIXELS \
    (BENCH_RGB565_PAIR2_COUNT * BENCH_RGB565_GROUPS_PER_ROW)
#define BENCH_RGB565_IN_HEIGHT \
    (BENCH_GROUP_COUNT / BENCH_RGB565_GROUPS_PER_ROW)
#define BENCH_RGB565_OUT_WIDTH BENCH_RGB565_IN_HEIGHT
#define BENCH_RGB565_OUT_HEIGHT BENCH_RGB565_IN_WIDTH_PIXELS
#define BENCH_RGB565_OUT_STRIDE_BYTES (BENCH_RGB565_OUT_WIDTH * 2U)
#define BENCH_PPA_ROW_LANE_COUNT (BENCH_RGB565_OUT_HEIGHT * 2U)
#define BENCH_PPA_ROW_WORD_COUNT \
    (BENCH_RGB565_OUT_WIDTH / BENCH_WORD_RLE_UNIT_BYTES)
#define BENCH_CACHE_LINE_SIZE 64U
#define BENCH_PSRAM_RING_BYTES (30U * 1024U * 1024U)
#define BENCH_TEST_DURATION_US 1000000ULL
#define BENCH_SAMPLE_RATE_HZ 40000000ULL
#define BENCH_TEST_FRAME_COUNT \
    ((uint32_t)(((BENCH_TEST_DURATION_US * BENCH_SAMPLE_RATE_HZ) + \
                 ((uint64_t)BENCH_SAMPLE_COUNT * 1000000ULL) - 1ULL) / \
                ((uint64_t)BENCH_SAMPLE_COUNT * 1000000ULL)))
#define BENCH_RAW_SAMPLE_BLOCK_COUNT 5U
#define BENCH_PPA_OUTPUT_BLOCK_COUNT 2U
#define BENCH_PPA_QUEUE_DEPTH BENCH_PPA_OUTPUT_BLOCK_COUNT
#define BENCH_PPA_INPUT_BLOCK_COUNT \
    (BENCH_RAW_SAMPLE_BLOCK_COUNT - BENCH_PPA_OUTPUT_BLOCK_COUNT)
#define BENCH_PPA_OUTPUT0_BLOCK_INDEX \
    (BENCH_RAW_SAMPLE_BLOCK_COUNT - BENCH_PPA_OUTPUT_BLOCK_COUNT)
#define BENCH_PPA_OUTPUT1_BLOCK_INDEX \
    (BENCH_PPA_OUTPUT0_BLOCK_INDEX + 1U)
#define BENCH_STAGE_BYTES 65536U
#define BENCH_FRAME_HEADER_BYTES 48U
#define BENCH_PAIR_HEADER_BYTES 12U
#define BENCH_WORD_RLE_UNIT_BYTES 8U
#define BENCH_WORD_RLE_MAX_VARINT_BYTES 5U
#define BENCH_FRAME_MAGIC 0x3150525AU
#define BENCH_FRAME_FLAG_PAIR_LAYOUT 0x00000002U
#define BENCH_FRAME_FLAG_PPA_ROW_LANES 0x00000004U
#define BENCH_ENCODING_RAW 0U
#define BENCH_ENCODING_WORD_RLE 2U
#define BENCH_ENCODING_TOKEN_MIXED 3U
#define BENCH_TOKEN_RUN_FLAG 0x8000U
#define BENCH_TOKEN_LEN_MASK 0x7FFFU
#define BENCH_ENTROPY_SAMPLE_WORDS 64U
#define BENCH_ENTROPY_RAW_RATIO_NUM 3U
#define BENCH_ENTROPY_RAW_RATIO_DEN 4U
#define BENCH_ALWAYS_INLINE __attribute__((always_inline))
#define BENCH_MEASURE_PHASE_TIMING 1
#define BENCH_DMA2D_SYNC_DST_BEFORE_COPY 0
#define BENCH_INPUT_RANDOM 1
#define BENCH_RANDOM_SEED 0x12345678U
#define BENCH_ENCODER_TOKEN_MIXED 1
#define BENCH_PPA_MARKER_GPIO 4
#define BENCH_CACHE_MARKER_GPIO 5
#define BENCH_WORKER0_ENCODE_GPIO 2
#define BENCH_WORKER0_DMA_GPIO 3
#define BENCH_WORKER1_ENCODE_GPIO 2
#define BENCH_WORKER1_DMA_GPIO 3

typedef struct {
    SemaphoreHandle_t done_sem;
} bench_dma2d_wait_ctx_t;

typedef struct {
    intptr_t tx_desc_base_addr;
    intptr_t rx_desc_base_addr;
    dma2d_transfer_ability_t ability;
    bench_dma2d_wait_ctx_t *wait_ctx;
} bench_dma2d_m2m_config_t;

typedef struct bench_dma2d_transaction {
    bench_dma2d_m2m_config_t config;
    dma2d_trans_config_t transaction;
    bench_dma2d_wait_ctx_t wait_ctx;
    uint8_t transaction_placeholder[];
} bench_dma2d_transaction_t;

typedef struct {
    const char *name;
    uint32_t frames;
    uint32_t wraps;
    uint32_t verify_failed;
    uint32_t last_rle_mask;
    uint32_t last_raw_mask;
    uint32_t last_entropy_raw_mask;
    uint64_t loads;
    uint64_t bytes_written;
    uint64_t total_us;
    uint64_t ppa_us;
    uint64_t encode_us;
    uint64_t dma_us;
    uint32_t checksum;
} bench_result_t;

typedef enum {
    BENCH_RAW_LAYOUT_NATIVE = 0,
    BENCH_RAW_LAYOUT_PAIR_MAJOR8,
    BENCH_RAW_LAYOUT_PAIR2_MAJOR16,
    BENCH_RAW_LAYOUT_PPA_ROW_LANES,
} bench_raw_layout_t;

typedef struct {
    bool valid;
    esp_err_t ret;
    ppa_srm_rotation_angle_t rotation;
    bool mirror_x;
    bool mirror_y;
    uint64_t ppa_us;
} bench_ppa_transpose_result_t;

typedef struct {
    dedic_gpio_bundle_handle_t bundle;
    uint32_t mask;
} bench_marker_t;

typedef struct {
    dedic_gpio_bundle_handle_t bundle;
    uint32_t encode_mask;
    uint32_t dma_mask;
} bench_worker_markers_t;

typedef struct {
    dedic_gpio_bundle_handle_t bundle;
    uint32_t ppa_mask;
    uint32_t cache_mask;
    uint32_t encode_mask;
    uint32_t dma_mask;
} bench_pipeline_markers_t;

typedef struct {
    SemaphoreHandle_t done_sem;
} bench_ppa_wait_ctx_t;

typedef struct {
    const char *name;
    dma2d_pool_handle_t pool;
    uint8_t *tx_desc;
    uint8_t *rx_desc;
    bench_dma2d_transaction_t *transaction;
    SemaphoreHandle_t dma_done_sem;
    SemaphoreHandle_t start_sem;
    SemaphoreHandle_t worker_done_sem;
    const uint8_t *raw;
    bench_raw_layout_t raw_layout;
    uint8_t *stage;
    uint8_t *psram_base;
    uint32_t psram_bytes;
    uint32_t *slot_sequence;
    uint32_t slot_count;
    uint32_t first_sequence;
    uint32_t frame_count;
    uint32_t worker;
    uint32_t core;
    bench_result_t *result;
    volatile esp_err_t status;
} dual_worker_ctx_t;

static volatile uint64_t s_sink;
static esp_ldo_channel_handle_t s_ldo_vo4;

static esp_err_t bench_marker_init(int gpio, bench_marker_t *marker)
{
    const gpio_num_t gpio_num = (gpio_num_t)gpio;
    const gpio_config_t marker_gpio_config = {
        .pin_bit_mask = BIT64(gpio_num),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const int gpio_array[] = {
        gpio,
    };
    const dedic_gpio_bundle_config_t dedic_config = {
        .gpio_array = gpio_array,
        .array_size = 1,
        .flags = {
            .out_en = 1,
        },
    };

    memset(marker, 0, sizeof(*marker));
    ESP_ERROR_CHECK(gpio_reset_pin(gpio_num));
    ESP_ERROR_CHECK(gpio_config(&marker_gpio_config));
    ESP_ERROR_CHECK(gpio_set_drive_capability(gpio_num, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_level(gpio_num, 0));

    esp_err_t ret = dedic_gpio_new_bundle(&dedic_config, &marker->bundle);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = dedic_gpio_get_out_mask(marker->bundle, &marker->mask);
    if (ret != ESP_OK || marker->mask == 0U) {
        (void)dedic_gpio_del_bundle(marker->bundle);
        marker->bundle = NULL;
        marker->mask = 0U;
        return ret == ESP_OK ? ESP_ERR_INVALID_STATE : ret;
    }
    dedic_gpio_cpu_ll_enable_output(marker->mask);
    dedic_gpio_cpu_ll_write_mask(marker->mask, 0U);
    return ESP_OK;
}

static inline void IRAM_ATTR bench_marker_set(const bench_marker_t *marker)
{
    if (marker->mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(marker->mask, marker->mask);
    }
}

static inline void IRAM_ATTR bench_marker_clear(const bench_marker_t *marker)
{
    if (marker->mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(marker->mask, 0U);
    }
}

static void bench_marker_release(bench_marker_t *marker)
{
    bench_marker_clear(marker);
    if (marker->bundle != NULL) {
        (void)dedic_gpio_del_bundle(marker->bundle);
        marker->bundle = NULL;
        marker->mask = 0U;
    }
}

static esp_err_t bench_pipeline_markers_init(bench_pipeline_markers_t *markers)
{
    const gpio_num_t ppa_gpio = (gpio_num_t)BENCH_PPA_MARKER_GPIO;
    const gpio_num_t cache_gpio = (gpio_num_t)BENCH_CACHE_MARKER_GPIO;
    const gpio_num_t encode_gpio = (gpio_num_t)BENCH_WORKER0_ENCODE_GPIO;
    const gpio_num_t dma_gpio = (gpio_num_t)BENCH_WORKER0_DMA_GPIO;
    const gpio_config_t marker_gpio_config = {
        .pin_bit_mask = BIT64(ppa_gpio) | BIT64(cache_gpio) |
                        BIT64(encode_gpio) | BIT64(dma_gpio),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const int gpio_array[] = {
        BENCH_PPA_MARKER_GPIO,
        BENCH_CACHE_MARKER_GPIO,
        BENCH_WORKER0_ENCODE_GPIO,
        BENCH_WORKER0_DMA_GPIO,
    };
    const dedic_gpio_bundle_config_t dedic_config = {
        .gpio_array = gpio_array,
        .array_size = 4,
        .flags = {
            .out_en = 1,
        },
    };
    uint32_t out_mask = 0U;

    memset(markers, 0, sizeof(*markers));
    ESP_ERROR_CHECK(gpio_reset_pin(ppa_gpio));
    ESP_ERROR_CHECK(gpio_reset_pin(cache_gpio));
    ESP_ERROR_CHECK(gpio_reset_pin(encode_gpio));
    ESP_ERROR_CHECK(gpio_reset_pin(dma_gpio));
    ESP_ERROR_CHECK(gpio_config(&marker_gpio_config));
    ESP_ERROR_CHECK(gpio_set_drive_capability(ppa_gpio, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_drive_capability(cache_gpio, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_drive_capability(encode_gpio, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_drive_capability(dma_gpio, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_level(ppa_gpio, 0));
    ESP_ERROR_CHECK(gpio_set_level(cache_gpio, 0));
    ESP_ERROR_CHECK(gpio_set_level(encode_gpio, 0));
    ESP_ERROR_CHECK(gpio_set_level(dma_gpio, 0));

    esp_err_t ret = dedic_gpio_new_bundle(&dedic_config, &markers->bundle);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = dedic_gpio_get_out_mask(markers->bundle, &out_mask);
    if (ret != ESP_OK || (out_mask & 0xFU) != 0xFU) {
        (void)dedic_gpio_del_bundle(markers->bundle);
        markers->bundle = NULL;
        return ret == ESP_OK ? ESP_ERR_INVALID_STATE : ret;
    }

    markers->ppa_mask = out_mask & 0x1U;
    markers->cache_mask = out_mask & 0x2U;
    markers->encode_mask = out_mask & 0x4U;
    markers->dma_mask = out_mask & 0x8U;
    dedic_gpio_cpu_ll_enable_output(out_mask);
    dedic_gpio_cpu_ll_write_mask(out_mask, 0U);
    return ESP_OK;
}

static inline void IRAM_ATTR bench_pipeline_marker_set(uint32_t mask)
{
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, mask);
    }
}

static inline void IRAM_ATTR bench_pipeline_marker_clear(uint32_t mask)
{
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, 0U);
    }
}

static void bench_pipeline_markers_release(bench_pipeline_markers_t *markers)
{
    const uint32_t mask = markers->ppa_mask | markers->cache_mask |
                          markers->encode_mask | markers->dma_mask;
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, 0U);
    }
    if (markers->bundle != NULL) {
        (void)dedic_gpio_del_bundle(markers->bundle);
        markers->bundle = NULL;
    }
    markers->ppa_mask = 0U;
    markers->cache_mask = 0U;
    markers->encode_mask = 0U;
    markers->dma_mask = 0U;
}

static void bench_pipeline_markers_selftest(
    const bench_pipeline_markers_t *markers)
{
    const uint32_t masks[] = {
        markers->ppa_mask,
        markers->cache_mask,
        markers->encode_mask,
        markers->dma_mask,
    };

    for (uint32_t i = 0; i < sizeof(masks) / sizeof(masks[0]); i++) {
        bench_pipeline_marker_set(masks[i]);
        vTaskDelay(pdMS_TO_TICKS(5));
        bench_pipeline_marker_clear(masks[i]);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static esp_err_t bench_worker_markers_init(int encode_gpio,
                                           int dma_gpio,
                                           bench_worker_markers_t *markers)
{
    const gpio_num_t encode_gpio_num = (gpio_num_t)encode_gpio;
    const gpio_num_t dma_gpio_num = (gpio_num_t)dma_gpio;
    const gpio_config_t marker_gpio_config = {
        .pin_bit_mask = BIT64(encode_gpio_num) | BIT64(dma_gpio_num),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const int gpio_array[] = {
        encode_gpio,
        dma_gpio,
    };
    const dedic_gpio_bundle_config_t dedic_config = {
        .gpio_array = gpio_array,
        .array_size = 2,
        .flags = {
            .out_en = 1,
        },
    };
    uint32_t out_mask = 0U;

    memset(markers, 0, sizeof(*markers));
    ESP_ERROR_CHECK(gpio_reset_pin(encode_gpio_num));
    ESP_ERROR_CHECK(gpio_reset_pin(dma_gpio_num));
    ESP_ERROR_CHECK(gpio_config(&marker_gpio_config));
    ESP_ERROR_CHECK(gpio_set_drive_capability(encode_gpio_num,
                                              GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_drive_capability(dma_gpio_num,
                                              GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_level(encode_gpio_num, 0));
    ESP_ERROR_CHECK(gpio_set_level(dma_gpio_num, 0));

    esp_err_t ret = dedic_gpio_new_bundle(&dedic_config, &markers->bundle);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = dedic_gpio_get_out_mask(markers->bundle, &out_mask);
    if (ret != ESP_OK || (out_mask & 0x3U) != 0x3U) {
        (void)dedic_gpio_del_bundle(markers->bundle);
        markers->bundle = NULL;
        return ret == ESP_OK ? ESP_ERR_INVALID_STATE : ret;
    }

    markers->encode_mask = out_mask & 0x1U;
    markers->dma_mask = out_mask & 0x2U;
    dedic_gpio_cpu_ll_enable_output(markers->encode_mask | markers->dma_mask);
    dedic_gpio_cpu_ll_write_mask(markers->encode_mask | markers->dma_mask, 0U);
    return ESP_OK;
}

static inline void IRAM_ATTR bench_worker_encode_set(
    const bench_worker_markers_t *markers)
{
    if (markers->encode_mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(markers->encode_mask,
                                     markers->encode_mask);
    }
}

static inline void IRAM_ATTR bench_worker_encode_clear(
    const bench_worker_markers_t *markers)
{
    if (markers->encode_mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(markers->encode_mask, 0U);
    }
}

static inline void IRAM_ATTR bench_worker_dma_set(
    const bench_worker_markers_t *markers)
{
    if (markers->dma_mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(markers->dma_mask, markers->dma_mask);
    }
}

static inline void IRAM_ATTR bench_worker_dma_clear(
    const bench_worker_markers_t *markers)
{
    if (markers->dma_mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(markers->dma_mask, 0U);
    }
}

static void bench_worker_markers_release(bench_worker_markers_t *markers)
{
    const uint32_t mask = markers->encode_mask | markers->dma_mask;
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, 0U);
    }
    if (markers->bundle != NULL) {
        (void)dedic_gpio_del_bundle(markers->bundle);
        markers->bundle = NULL;
    }
    markers->encode_mask = 0U;
    markers->dma_mask = 0U;
}

static int bench_worker_encode_gpio(uint32_t worker)
{
    return worker == 0U ? BENCH_WORKER0_ENCODE_GPIO :
                          BENCH_WORKER1_ENCODE_GPIO;
}

static int bench_worker_dma_gpio(uint32_t worker)
{
    return worker == 0U ? BENCH_WORKER0_DMA_GPIO :
                          BENCH_WORKER1_DMA_GPIO;
}

static void board_power_init(void)
{
    const esp_ldo_channel_config_t ldo4_config = {
        .chan_id = 4,
        .voltage_mv = 3300,
        .flags.adjustable = true,
    };

    ESP_ERROR_CHECK(esp_ldo_acquire_channel(&ldo4_config, &s_ldo_vo4));
    printf("board_power ldo_vo4_mv=3300\n");
}

static void cache_msync_range(const void *addr, uint32_t len, int flags)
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

static void cache_msync_range_marked(const void *addr,
                                     uint32_t len,
                                     int flags,
                                     const bench_pipeline_markers_t *markers)
{
    bench_pipeline_marker_set(markers != NULL ? markers->cache_mask : 0U);
    cache_msync_range(addr, len, flags);
    bench_pipeline_marker_clear(markers != NULL ? markers->cache_mask : 0U);
}

static bool ppa_done_callback(ppa_client_handle_t ppa_client,
                              ppa_event_data_t *event_data,
                              void *user_data)
{
    (void)ppa_client;
    (void)event_data;
    BaseType_t higher_priority_task_woken = pdFALSE;
    bench_ppa_wait_ctx_t *ctx = (bench_ppa_wait_ctx_t *)user_data;
    if (ctx != NULL && ctx->done_sem != NULL) {
        xSemaphoreGiveFromISR(ctx->done_sem, &higher_priority_task_woken);
    }
    return higher_priority_task_woken == pdTRUE;
}

static inline void IRAM_ATTR put_u16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
}

static inline void IRAM_ATTR put_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
    dst[2] = (uint8_t)(value >> 16U);
    dst[3] = (uint8_t)(value >> 24U);
}

static void IRAM_ATTR put_u64(uint8_t *dst, uint64_t value)
{
    put_u32(dst, (uint32_t)value);
    put_u32(dst + 4U, (uint32_t)(value >> 32U));
}

static uint32_t checksum32(const uint8_t *data, uint32_t len)
{
    uint32_t acc = 0x811c9dc5U;
    for (uint32_t i = 0; i < len; i++) {
        acc ^= data[i];
        acc *= 16777619U;
    }
    return acc;
}

static inline uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8U);
}

static inline uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) |
           ((uint32_t)p[3] << 24U);
}

static inline uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4U) << 32U);
}

static bool verify_pair_word_against_native(const char *name,
                                            uint32_t slot,
                                            uint32_t sequence,
                                            uint32_t pair,
                                            uint32_t word,
                                            uint64_t value,
                                            const uint8_t *raw_native)
{
    const uint32_t group_base = word * BENCH_WORD_GROUPS;
    if (word >= BENCH_WORD_COUNT || group_base + BENCH_WORD_GROUPS >
                                       BENCH_GROUP_COUNT) {
        printf("verify_failed name=%s slot=%" PRIu32 " sequence=%" PRIu32
               " pair=%" PRIu32 " invalid_word=%" PRIu32 "\n",
               name, slot, sequence, pair, word);
        return false;
    }

    for (uint32_t i = 0; i < BENCH_WORD_GROUPS; i++) {
        const uint8_t actual = (uint8_t)(value >> (i * 8U));
        const uint8_t expected =
            raw_native[(group_base + i) * BENCH_PAIR_COUNT + pair];
        if (actual != expected) {
            printf("verify_failed name=%s slot=%" PRIu32
                   " sequence=%" PRIu32 " pair=%" PRIu32
                   " group=%" PRIu32 " actual=0x%02x expected=0x%02x\n",
                   name, slot, sequence, pair, group_base + i, actual,
                   expected);
            return false;
        }
    }
    return true;
}

static bool verify_ppa_row_lane_word_against_native(const char *name,
                                                    uint32_t slot,
                                                    uint32_t sequence,
                                                    uint32_t stream,
                                                    uint32_t word,
                                                    uint64_t value,
                                                    const uint8_t *raw_native)
{
    const uint32_t row = stream >> 1U;
    const uint32_t lane = stream & 1U;
    const uint32_t phase = row / BENCH_RGB565_PAIR2_COUNT;
    const uint32_t pair2 = row % BENCH_RGB565_PAIR2_COUNT;
    const uint32_t pair = pair2 * 2U + lane;
    const uint32_t col_base = word * BENCH_WORD_RLE_UNIT_BYTES;

    if (stream >= BENCH_PPA_ROW_LANE_COUNT ||
        word >= BENCH_PPA_ROW_WORD_COUNT ||
        col_base + BENCH_WORD_RLE_UNIT_BYTES > BENCH_RGB565_OUT_WIDTH ||
        phase >= BENCH_RGB565_GROUPS_PER_ROW ||
        pair >= BENCH_PAIR_COUNT) {
        printf("verify_failed name=%s slot=%" PRIu32 " sequence=%" PRIu32
               " stream=%" PRIu32 " invalid_word=%" PRIu32 "\n",
               name, slot, sequence, stream, word);
        return false;
    }

    for (uint32_t i = 0; i < BENCH_WORD_RLE_UNIT_BYTES; i++) {
        const uint32_t col = col_base + i;
        const uint32_t group = col * BENCH_RGB565_GROUPS_PER_ROW + phase;
        const uint8_t actual = (uint8_t)(value >> (i * 8U));
        const uint8_t expected = raw_native[group * BENCH_PAIR_COUNT + pair];
        if (actual != expected) {
            printf("verify_failed name=%s slot=%" PRIu32
                   " sequence=%" PRIu32 " stream=%" PRIu32
                   " row=%" PRIu32 " lane=%" PRIu32
                   " pair=%" PRIu32 " group=%" PRIu32
                   " actual=0x%02x expected=0x%02x\n",
                   name, slot, sequence, stream, row, lane, pair, group,
                   actual, expected);
            return false;
        }
    }
    return true;
}

static bool verify_token_pair_against_native(const char *name,
                                             uint32_t slot,
                                             uint32_t sequence,
                                             uint32_t pair,
                                             const uint8_t *payload,
                                             uint32_t encoded_len,
                                             const uint8_t *raw_native)
{
    uint32_t offset = 0U;
    uint32_t word = 0U;

    while (offset < encoded_len && word < BENCH_WORD_COUNT) {
        if (offset + 2U > encoded_len) {
            return false;
        }
        const uint16_t token = rd16(payload + offset);
        offset += 2U;
        const uint32_t len = token & BENCH_TOKEN_LEN_MASK;
        if (len == 0U) {
            return false;
        }

        if ((token & BENCH_TOKEN_RUN_FLAG) != 0U) {
            if (offset + BENCH_WORD_RLE_UNIT_BYTES > encoded_len) {
                return false;
            }
            const uint64_t value = rd64(payload + offset);
            offset += BENCH_WORD_RLE_UNIT_BYTES;
            for (uint32_t i = 0; i < len; i++) {
                if (!verify_pair_word_against_native(name, slot, sequence,
                                                     pair, word, value,
                                                     raw_native)) {
                    return false;
                }
                word++;
            }
        } else {
            if (offset + len * BENCH_WORD_RLE_UNIT_BYTES > encoded_len) {
                return false;
            }
            for (uint32_t i = 0; i < len; i++) {
                const uint64_t value = rd64(payload + offset);
                offset += BENCH_WORD_RLE_UNIT_BYTES;
                if (!verify_pair_word_against_native(name, slot, sequence,
                                                     pair, word, value,
                                                     raw_native)) {
                    return false;
                }
                word++;
            }
        }
    }

    if (offset != encoded_len || word != BENCH_WORD_COUNT) {
        printf("verify_failed name=%s slot=%" PRIu32 " sequence=%" PRIu32
               " pair=%" PRIu32 " token_offset=%" PRIu32
               " encoded_len=%" PRIu32 " words=%" PRIu32 "\n",
               name, slot, sequence, pair, offset, encoded_len, word);
        return false;
    }
    return true;
}

static bool verify_token_ppa_row_lane_against_native(const char *name,
                                                     uint32_t slot,
                                                     uint32_t sequence,
                                                     uint32_t stream,
                                                     const uint8_t *payload,
                                                     uint32_t encoded_len,
                                                     const uint8_t *raw_native)
{
    uint32_t offset = 0U;
    uint32_t word = 0U;

    while (offset < encoded_len && word < BENCH_PPA_ROW_WORD_COUNT) {
        if (offset + 2U > encoded_len) {
            return false;
        }
        const uint16_t token = rd16(payload + offset);
        offset += 2U;
        const uint32_t len = token & BENCH_TOKEN_LEN_MASK;
        if (len == 0U) {
            return false;
        }

        if ((token & BENCH_TOKEN_RUN_FLAG) != 0U) {
            if (offset + BENCH_WORD_RLE_UNIT_BYTES > encoded_len) {
                return false;
            }
            const uint64_t value = rd64(payload + offset);
            offset += BENCH_WORD_RLE_UNIT_BYTES;
            for (uint32_t i = 0; i < len; i++) {
                if (!verify_ppa_row_lane_word_against_native(
                        name, slot, sequence, stream, word, value,
                        raw_native)) {
                    return false;
                }
                word++;
            }
        } else {
            if (offset + len * BENCH_WORD_RLE_UNIT_BYTES > encoded_len) {
                return false;
            }
            for (uint32_t i = 0; i < len; i++) {
                const uint64_t value = rd64(payload + offset);
                offset += BENCH_WORD_RLE_UNIT_BYTES;
                if (!verify_ppa_row_lane_word_against_native(
                        name, slot, sequence, stream, word, value,
                        raw_native)) {
                    return false;
                }
                word++;
            }
        }
    }

    if (offset != encoded_len || word != BENCH_PPA_ROW_WORD_COUNT) {
        printf("verify_failed name=%s slot=%" PRIu32 " sequence=%" PRIu32
               " stream=%" PRIu32 " token_offset=%" PRIu32
               " encoded_len=%" PRIu32 " words=%" PRIu32 "\n",
               name, slot, sequence, stream, offset, encoded_len, word);
        return false;
    }
    return true;
}

static bool verify_frame_against_native_raw(const char *name,
                                            uint32_t slot,
                                            const uint8_t *frame,
                                            uint32_t frame_len,
                                            const uint8_t *raw_native)
{
    if (frame_len < BENCH_FRAME_HEADER_BYTES ||
        rd32(frame) != BENCH_FRAME_MAGIC ||
        rd16(frame + 6U) != BENCH_FRAME_HEADER_BYTES) {
        printf("verify_failed name=%s slot=%" PRIu32 " bad_frame_header\n",
               name, slot);
        return false;
    }

    const uint32_t sequence = rd32(frame + 8U);
    const uint32_t sample_count = rd32(frame + 20U);
    const uint32_t payload_len = rd32(frame + 24U);
    const uint32_t flags = rd32(frame + 28U);
    if (sample_count != BENCH_SAMPLE_COUNT ||
        payload_len + BENCH_FRAME_HEADER_BYTES != frame_len) {
        printf("verify_failed name=%s slot=%" PRIu32
               " sequence=%" PRIu32 " sample_count=%" PRIu32
               " payload_len=%" PRIu32 " frame_len=%" PRIu32 "\n",
               name, slot, sequence, sample_count, payload_len, frame_len);
        return false;
    }

    uint32_t off = BENCH_FRAME_HEADER_BYTES;
    bool seen_stream[1024] = {false};
    uint32_t seen_count = 0U;
    const bool ppa_row_lanes =
        (flags & BENCH_FRAME_FLAG_PPA_ROW_LANES) != 0U;
    const uint32_t stream_count =
        ppa_row_lanes ? BENCH_PPA_ROW_LANE_COUNT : BENCH_PAIR_COUNT;
    if (stream_count > 1024U) {
        return false;
    }
    for (uint32_t stream_index = 0; stream_index < stream_count;
         stream_index++) {
        if (off + BENCH_PAIR_HEADER_BYTES > frame_len) {
            return false;
        }
        const uint8_t *pair_header = frame + off;
        const uint32_t stream =
            ppa_row_lanes ?
                ((uint32_t)pair_header[0] |
                 ((uint32_t)pair_header[3] << 8U)) :
                pair_header[0];
        const uint32_t encoding = pair_header[1];
        const uint32_t encoded_len = rd32(pair_header + 4U);
        off += BENCH_PAIR_HEADER_BYTES;
        if (stream >= stream_count || seen_stream[stream] ||
            off + encoded_len > frame_len) {
            return false;
        }
        seen_stream[stream] = true;
        seen_count++;

        if (encoding != BENCH_ENCODING_TOKEN_MIXED) {
            printf("verify_failed name=%s slot=%" PRIu32
                   " sequence=%" PRIu32 " stream=%" PRIu32
                   " encoding=%" PRIu32 "\n",
                   name, slot, sequence, stream, encoding);
            return false;
        }

        if (ppa_row_lanes) {
            if (!verify_token_ppa_row_lane_against_native(
                    name, slot, sequence, stream, frame + off, encoded_len,
                    raw_native)) {
                return false;
            }
        } else {
            if (!verify_token_pair_against_native(name, slot, sequence, stream,
                                                  frame + off, encoded_len,
                                                  raw_native)) {
                return false;
            }
        }
        off += encoded_len;
    }

    if (off != frame_len || seen_count != stream_count) {
        printf("verify_failed name=%s slot=%" PRIu32
               " off=%" PRIu32 " frame_len=%" PRIu32
               " seen_count=%" PRIu32 " stream_count=%" PRIu32 "\n",
               name, slot, off, frame_len, seen_count, stream_count);
        return false;
    }
    return true;
}

static bool verify_slots_decode_against_native(
    const char *name,
    const uint8_t *raw_input_blocks,
    uint32_t raw_input_count,
    const uint8_t *psram_ring,
    const uint32_t *slot_sequence,
    uint32_t frame_len,
    uint32_t slot_count)
{
    for (uint32_t slot = 0; slot < slot_count; slot++) {
        const uint32_t sequence = slot_sequence[slot];
        const uint8_t *actual = psram_ring + (size_t)slot * frame_len;
        if (sequence == 0U) {
            for (uint32_t i = 0; i < frame_len; i++) {
                if (actual[i] != 0U) {
                    printf("verify_failed name=%s slot=%" PRIu32
                           " expected_zero first_bad=%" PRIu32
                           " actual=0x%02x\n",
                           name, slot, i, actual[i]);
                    return false;
                }
            }
            continue;
        }

        const uint8_t *raw =
            raw_input_blocks +
            ((sequence - 1U) % raw_input_count) * BENCH_DMA_BLOCK_BYTES;
        if (!verify_frame_against_native_raw(name, slot, actual, frame_len,
                                             raw)) {
            return false;
        }
    }
    return true;
}

static const char *ppa_rotation_name(ppa_srm_rotation_angle_t rotation)
{
    switch (rotation) {
    case PPA_SRM_ROTATION_ANGLE_90:
        return "90ccw";
    case PPA_SRM_ROTATION_ANGLE_180:
        return "180";
    case PPA_SRM_ROTATION_ANGLE_270:
        return "270ccw";
    case PPA_SRM_ROTATION_ANGLE_0:
    default:
        return "0";
    }
}

static bool verify_pair_major_layout(const uint8_t *raw,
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

static bool verify_pair2_major_rgb565_layout(const uint8_t *raw,
                                             const uint8_t *pair2_major,
                                             uint32_t *bad_pair2,
                                             uint32_t *bad_group,
                                             uint16_t *actual,
                                             uint16_t *expected)
{
    for (uint32_t pair2 = 0; pair2 < BENCH_RGB565_PAIR2_COUNT; pair2++) {
        for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
            const uint32_t phase = group % BENCH_RGB565_GROUPS_PER_ROW;
            const uint32_t chunk = group / BENCH_RGB565_GROUPS_PER_ROW;
            const uint32_t row = phase * BENCH_RGB565_PAIR2_COUNT + pair2;
            const uint32_t out_off =
                (row * BENCH_RGB565_OUT_WIDTH + chunk) * 2U;
            const uint32_t in_off = group * BENCH_PAIR_COUNT + pair2 * 2U;
            const uint16_t a = (uint16_t)pair2_major[out_off] |
                               ((uint16_t)pair2_major[out_off + 1U] << 8U);
            const uint16_t e = (uint16_t)raw[in_off] |
                               ((uint16_t)raw[in_off + 1U] << 8U);
            if (a != e) {
                *bad_pair2 = pair2;
                *bad_group = group;
                *actual = a;
                *expected = e;
                return false;
            }
        }
    }
    return true;
}

static esp_err_t ppa_rgb565_native_to_pair2_major(
    ppa_client_handle_t client,
    const uint8_t *raw,
    uint8_t *pair2_major,
    ppa_srm_rotation_angle_t rotation,
    bool mirror_x,
    bool mirror_y,
    uint64_t *ppa_us)
{
    ppa_srm_oper_config_t config = {
        .in.buffer = raw,
        .in.pic_w = BENCH_RGB565_IN_WIDTH_PIXELS,
        .in.pic_h = BENCH_RGB565_IN_HEIGHT,
        .in.block_w = BENCH_RGB565_IN_WIDTH_PIXELS,
        .in.block_h = BENCH_RGB565_IN_HEIGHT,
        .in.block_offset_x = 0,
        .in.block_offset_y = 0,
        .in.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .out.buffer = pair2_major,
        .out.buffer_size = BENCH_DMA_BLOCK_BYTES,
        .out.pic_w = BENCH_RGB565_OUT_WIDTH,
        .out.pic_h = BENCH_RGB565_OUT_HEIGHT,
        .out.block_offset_x = 0,
        .out.block_offset_y = 0,
        .out.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .rotation_angle = rotation,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .mirror_x = mirror_x,
        .mirror_y = mirror_y,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };

    const int64_t start = esp_timer_get_time();
    const esp_err_t ret = ppa_do_scale_rotate_mirror(client, &config);
    *ppa_us = (uint64_t)(esp_timer_get_time() - start);
    return ret;
}

static esp_err_t ppa_rgb565_submit_native_to_pair2_major(
    ppa_client_handle_t client,
    const uint8_t *raw,
    uint8_t *pair2_major,
    const bench_ppa_transpose_result_t *ppa_config,
    bench_ppa_wait_ctx_t *wait_ctx,
    const bench_pipeline_markers_t *markers)
{
    if (client == NULL || raw == NULL || pair2_major == NULL ||
        ppa_config == NULL || wait_ctx == NULL || wait_ctx->done_sem == NULL ||
        !ppa_config->valid) {
        return ESP_ERR_INVALID_ARG;
    }

    ppa_srm_oper_config_t config = {
        .in.buffer = raw,
        .in.pic_w = BENCH_RGB565_IN_WIDTH_PIXELS,
        .in.pic_h = BENCH_RGB565_IN_HEIGHT,
        .in.block_w = BENCH_RGB565_IN_WIDTH_PIXELS,
        .in.block_h = BENCH_RGB565_IN_HEIGHT,
        .in.block_offset_x = 0,
        .in.block_offset_y = 0,
        .in.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .out.buffer = pair2_major,
        .out.buffer_size = BENCH_DMA_BLOCK_BYTES,
        .out.pic_w = BENCH_RGB565_OUT_WIDTH,
        .out.pic_h = BENCH_RGB565_OUT_HEIGHT,
        .out.block_offset_x = 0,
        .out.block_offset_y = 0,
        .out.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .rotation_angle = ppa_config->rotation,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .mirror_x = ppa_config->mirror_x,
        .mirror_y = ppa_config->mirror_y,
        .mode = PPA_TRANS_MODE_NON_BLOCKING,
        .user_data = wait_ctx,
    };

    bench_pipeline_marker_set(markers != NULL ? markers->ppa_mask : 0U);
    esp_err_t ret = ppa_do_scale_rotate_mirror(client, &config);
    if (ret != ESP_OK) {
        bench_pipeline_marker_clear(markers != NULL ? markers->ppa_mask : 0U);
    }
    return ret;
}

static esp_err_t ppa_rgb565_wait_pair2_major(
    uint8_t *pair2_major,
    bench_ppa_wait_ctx_t *wait_ctx,
    const bench_pipeline_markers_t *markers)
{
    if (pair2_major == NULL || wait_ctx == NULL || wait_ctx->done_sem == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(wait_ctx->done_sem, portMAX_DELAY) != pdTRUE) {
        bench_pipeline_marker_clear(markers != NULL ? markers->ppa_mask : 0U);
        return ESP_ERR_TIMEOUT;
    }
    bench_pipeline_marker_clear(markers != NULL ? markers->ppa_mask : 0U);
    return ESP_OK;
}

static esp_err_t ppa_rgb565_probe_native_to_pair2_major(
    const uint8_t *raw,
    uint8_t *pair2_major,
    bench_ppa_transpose_result_t *selected)
{
    static const struct {
        ppa_srm_rotation_angle_t rotation;
        bool mirror_x;
        bool mirror_y;
        const char *name;
    } variants[] = {
        {PPA_SRM_ROTATION_ANGLE_270, true, false, "cw_horizontal_mirror"},
        {PPA_SRM_ROTATION_ANGLE_270, false, true, "cw_vertical_mirror"},
        {PPA_SRM_ROTATION_ANGLE_90, true, false, "ccw_horizontal_mirror"},
        {PPA_SRM_ROTATION_ANGLE_90, false, true, "ccw_vertical_mirror"},
    };
    ppa_client_handle_t client = NULL;
    ppa_client_config_t client_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    esp_err_t ret = ppa_register_client(&client_config, &client);
    if (ret != ESP_OK) {
        return ret;
    }

    memset(selected, 0, sizeof(*selected));
    selected->ret = ESP_FAIL;
    for (uint32_t i = 0; i < sizeof(variants) / sizeof(variants[0]); i++) {
        uint64_t ppa_us = 0U;
        ret = ppa_rgb565_native_to_pair2_major(
            client, raw, pair2_major, variants[i].rotation,
            variants[i].mirror_x, variants[i].mirror_y, &ppa_us);

        uint32_t bad_pair2 = 0U;
        uint32_t bad_group = 0U;
        uint16_t actual = 0U;
        uint16_t expected = 0U;
        const bool ok =
            ret == ESP_OK &&
            verify_pair2_major_rgb565_layout(raw, pair2_major, &bad_pair2,
                                             &bad_group, &actual, &expected);
        printf("ppa_rgb565 variant=%s rotation=%s mirror_x=%u mirror_y=%u"
               " ret=0x%x us=%" PRIu64 " verify=%s"
               " bad_pair2=%" PRIu32 " bad_group=%" PRIu32
               " actual=0x%04x expected=0x%04x\n",
               variants[i].name, ppa_rotation_name(variants[i].rotation),
               variants[i].mirror_x, variants[i].mirror_y, (unsigned)ret,
               ppa_us, ok ? "ok" : "fail", bad_pair2, bad_group,
               actual, expected);

        if (ok) {
            selected->valid = true;
            selected->ret = ret;
            selected->rotation = variants[i].rotation;
            selected->mirror_x = variants[i].mirror_x;
            selected->mirror_y = variants[i].mirror_y;
            selected->ppa_us = ppa_us;
            break;
        }
    }

    (void)ppa_unregister_client(client);
    return selected->valid ? ESP_OK : selected->ret;
}

static esp_err_t ppa_gray8_native_to_pair_major(
    const uint8_t *raw,
    uint8_t *pair_major,
    bench_ppa_transpose_result_t *selected)
{
    static const struct {
        ppa_srm_rotation_angle_t rotation;
        bool mirror_x;
        bool mirror_y;
        const char *name;
    } variants[] = {
        {PPA_SRM_ROTATION_ANGLE_270, true, false, "cw_horizontal_mirror"},
        {PPA_SRM_ROTATION_ANGLE_270, false, true, "cw_vertical_mirror"},
        {PPA_SRM_ROTATION_ANGLE_90, true, false, "ccw_horizontal_mirror"},
        {PPA_SRM_ROTATION_ANGLE_90, false, true, "ccw_vertical_mirror"},
    };
    ppa_client_handle_t client = NULL;
    ppa_client_config_t client_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    esp_err_t ret = ppa_register_client(&client_config, &client);
    if (ret != ESP_OK) {
        return ret;
    }

    memset(selected, 0, sizeof(*selected));
    selected->ret = ESP_FAIL;
    for (uint32_t i = 0; i < sizeof(variants) / sizeof(variants[0]); i++) {
        memset(pair_major, 0, BENCH_DMA_BLOCK_BYTES);
        cache_msync_range(pair_major, BENCH_DMA_BLOCK_BYTES,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);

        ppa_srm_oper_config_t config = {
            .in.buffer = raw,
            .in.pic_w = BENCH_PAIR_COUNT,
            .in.pic_h = BENCH_GROUP_COUNT,
            .in.block_w = BENCH_PAIR_COUNT,
            .in.block_h = BENCH_GROUP_COUNT,
            .in.block_offset_x = 0,
            .in.block_offset_y = 0,
            .in.srm_cm = PPA_SRM_COLOR_MODE_GRAY8,
            .out.buffer = pair_major,
            .out.buffer_size = BENCH_DMA_BLOCK_BYTES,
            .out.pic_w = BENCH_GROUP_COUNT,
            .out.pic_h = BENCH_PAIR_COUNT,
            .out.block_offset_x = 0,
            .out.block_offset_y = 0,
            .out.srm_cm = PPA_SRM_COLOR_MODE_GRAY8,
            .rotation_angle = variants[i].rotation,
            .scale_x = 1.0f,
            .scale_y = 1.0f,
            .mirror_x = variants[i].mirror_x,
            .mirror_y = variants[i].mirror_y,
            .mode = PPA_TRANS_MODE_BLOCKING,
        };

        const int64_t start = esp_timer_get_time();
        ret = ppa_do_scale_rotate_mirror(client, &config);
        const uint64_t ppa_us = (uint64_t)(esp_timer_get_time() - start);
        cache_msync_range(pair_major, BENCH_DMA_BLOCK_BYTES,
                          ESP_CACHE_MSYNC_FLAG_DIR_M2C);

        uint32_t bad_pair = 0U;
        uint32_t bad_group = 0U;
        uint8_t actual = 0U;
        uint8_t expected = 0U;
        const bool ok =
            ret == ESP_OK &&
            verify_pair_major_layout(raw, pair_major, &bad_pair, &bad_group,
                                     &actual, &expected);
        printf("ppa_gray8 variant=%s rotation=%s mirror_x=%u mirror_y=%u"
               " ret=0x%x us=%" PRIu64 " verify=%s"
               " bad_pair=%" PRIu32 " bad_group=%" PRIu32
               " actual=0x%02x expected=0x%02x\n",
               variants[i].name, ppa_rotation_name(variants[i].rotation),
               variants[i].mirror_x, variants[i].mirror_y, (unsigned)ret,
               ppa_us, ok ? "ok" : "fail", bad_pair, bad_group,
               actual, expected);

        if (ok) {
            selected->valid = true;
            selected->ret = ret;
            selected->rotation = variants[i].rotation;
            selected->mirror_x = variants[i].mirror_x;
            selected->mirror_y = variants[i].mirror_y;
            selected->ppa_us = ppa_us;
            break;
        }
    }

    (void)ppa_unregister_client(client);
    return selected->valid ? ESP_OK : selected->ret;
}

static void fill_repacked_counter16(uint8_t *raw, uint32_t sample_base)
{
    memset(raw, 0, BENCH_DMA_BLOCK_BYTES);
    for (uint32_t sample = 0; sample < BENCH_SAMPLE_COUNT; sample++) {
        const uint16_t value = (uint16_t)(sample_base + sample);
        const uint32_t group = sample >> 2;
        const uint32_t phase = sample & 3U;

        for (uint32_t channel = 0; channel < BENCH_CHANNEL_COUNT; channel++) {
            if ((value & (uint16_t)(1U << channel)) == 0U) {
                continue;
            }
            const uint32_t pair = channel >> 1;
            const uint32_t shift = ((channel & 1U) != 0U) ? (phase + 4U) : phase;
            raw[group * BENCH_GROUP_BYTES + pair] |= (uint8_t)(1U << shift);
        }
    }
}

static inline uint32_t xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    *state = x;
    return x;
}

static void fill_repacked_random16(uint8_t *raw, uint32_t seed)
{
    uint32_t state = seed != 0U ? seed : 1U;

    memset(raw, 0, BENCH_DMA_BLOCK_BYTES);
    for (uint32_t sample = 0; sample < BENCH_SAMPLE_COUNT; sample++) {
        const uint16_t value = (uint16_t)xorshift32(&state);
        const uint32_t group = sample >> 2;
        const uint32_t phase = sample & 3U;

        for (uint32_t channel = 0; channel < BENCH_CHANNEL_COUNT; channel++) {
            if ((value & (uint16_t)(1U << channel)) == 0U) {
                continue;
            }
            const uint32_t pair = channel >> 1;
            const uint32_t shift = ((channel & 1U) != 0U) ? (phase + 4U) : phase;
            raw[group * BENCH_GROUP_BYTES + pair] |= (uint8_t)(1U << shift);
        }
    }
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE uint64_t
load_pair_word(const uint8_t *p)
{
    return (uint64_t)p[0U] |
           ((uint64_t)p[8U] << 8U) |
           ((uint64_t)p[16U] << 16U) |
           ((uint64_t)p[24U] << 24U) |
           ((uint64_t)p[32U] << 32U) |
           ((uint64_t)p[40U] << 40U) |
           ((uint64_t)p[48U] << 48U) |
           ((uint64_t)p[56U] << 56U);
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE uint64_t
load_pair_word_contiguous(const uint8_t *p)
{
    return (uint64_t)p[0U] |
           ((uint64_t)p[1U] << 8U) |
           ((uint64_t)p[2U] << 16U) |
           ((uint64_t)p[3U] << 24U) |
           ((uint64_t)p[4U] << 32U) |
           ((uint64_t)p[5U] << 40U) |
           ((uint64_t)p[6U] << 48U) |
           ((uint64_t)p[7U] << 56U);
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE uint64_t
load_pair_word_pair2_tiled16(const uint8_t *pair2_major,
                             uint32_t pair,
                             uint32_t word)
{
    const uint32_t pair2 = pair >> 1U;
    const uint32_t lane = pair & 1U;
    const uint32_t chunk = (word * BENCH_WORD_GROUPS) /
                           BENCH_RGB565_GROUPS_PER_ROW;
    const uint8_t *base = pair2_major + lane;
    const uint8_t *r0 = base + (0U * BENCH_RGB565_PAIR2_COUNT + pair2) *
                                   BENCH_RGB565_OUT_STRIDE_BYTES +
                        chunk * 2U;
    const uint8_t *r1 = base + (1U * BENCH_RGB565_PAIR2_COUNT + pair2) *
                                   BENCH_RGB565_OUT_STRIDE_BYTES +
                        chunk * 2U;
    const uint8_t *r2 = base + (2U * BENCH_RGB565_PAIR2_COUNT + pair2) *
                                   BENCH_RGB565_OUT_STRIDE_BYTES +
                        chunk * 2U;
    const uint8_t *r3 = base + (3U * BENCH_RGB565_PAIR2_COUNT + pair2) *
                                   BENCH_RGB565_OUT_STRIDE_BYTES +
                        chunk * 2U;

    return (uint64_t)r0[0U] |
           ((uint64_t)r1[0U] << 8U) |
           ((uint64_t)r2[0U] << 16U) |
           ((uint64_t)r3[0U] << 24U) |
           ((uint64_t)r0[2U] << 32U) |
           ((uint64_t)r1[2U] << 40U) |
           ((uint64_t)r2[2U] << 48U) |
           ((uint64_t)r3[2U] << 56U);
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE uint64_t
load_ppa_row_lane_word(const uint8_t *row, uint32_t lane, uint32_t word)
{
    const uint8_t *p = row + lane + word * BENCH_WORD_RLE_UNIT_BYTES * 2U;
    return (uint64_t)p[0U] |
           ((uint64_t)p[2U] << 8U) |
           ((uint64_t)p[4U] << 16U) |
           ((uint64_t)p[6U] << 24U) |
           ((uint64_t)p[8U] << 32U) |
           ((uint64_t)p[10U] << 40U) |
           ((uint64_t)p[12U] << 48U) |
           ((uint64_t)p[14U] << 56U);
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE void
varint_put_unchecked(uint8_t *dst, uint32_t *offset, uint32_t value)
{
    do {
        uint8_t byte = (uint8_t)(value & 0x7FU);
        value >>= 7U;
        if (value != 0U) {
            byte |= 0x80U;
        }
        dst[(*offset)++] = byte;
    } while (value != 0U);
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE void
put_u64_run(uint8_t *dst, uint32_t *offset, uint64_t value, uint32_t run)
{
    put_u64(dst + *offset, value);
    *offset += BENCH_WORD_RLE_UNIT_BYTES;
    if (run < 0x80U) {
        dst[(*offset)++] = (uint8_t)run;
        return;
    }
    varint_put_unchecked(dst, offset, run);
}

static void IRAM_ATTR emit_pair_word_rle(const uint8_t *raw,
                                         uint32_t pair,
                                         uint8_t *dst,
                                         uint32_t *encoded_len,
                                         uint8_t *initial_level,
                                         uint32_t *run_count,
                                         bool *aborted,
                                         bool *entropy_raw,
                                         uint64_t *loads)
{
    const uint32_t raw_pair_len = BENCH_GROUP_COUNT;
    const uint32_t sample_words =
        BENCH_WORD_COUNT > BENCH_ENTROPY_SAMPLE_WORDS ?
            BENCH_ENTROPY_SAMPLE_WORDS : BENCH_WORD_COUNT;
    const uint8_t *p = raw + pair;
    uint64_t current = load_pair_word(p);
    uint32_t run = 1U;
    uint32_t runs = 0U;
    uint32_t offset = 0U;
    uint32_t transitions = 0U;
    uint32_t word = 1U;
    uint64_t local_loads = 1U;

    *encoded_len = 0U;
    *initial_level = raw[pair] & 1U;
    *run_count = 0U;
    *aborted = false;
    *entropy_raw = false;
    p += 64U;

    for (; word + 1U < sample_words; p += 128U) {
        const uint64_t value0 = load_pair_word(p);
        const uint64_t value1 = load_pair_word(p + 64U);

        local_loads++;
        if (value0 != current) {
            transitions++;
        }
        if (value0 == current) {
            run++;
        } else {
            put_u64_run(dst, &offset, current, run);
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                goto rle_done;
            }
            current = value0;
            run = 1U;
        }
        word++;

        local_loads++;
        if (value1 != current) {
            transitions++;
        }
        if (value1 == current) {
            run++;
        } else {
            put_u64_run(dst, &offset, current, run);
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                goto rle_done;
            }
            current = value1;
            run = 1U;
        }
        word++;
    }

    for (; word < sample_words; p += 64U) {
        const uint64_t value = load_pair_word(p);
        local_loads++;
        if (value != current) {
            transitions++;
        }
        if (value == current) {
            run++;
        } else {
            put_u64_run(dst, &offset, current, run);
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                goto rle_done;
            }
            current = value;
            run = 1U;
        }
        word++;
    }

    if (sample_words >= 8U) {
        const uint32_t possible = sample_words - 1U;
        if (transitions * BENCH_ENTROPY_RAW_RATIO_DEN >=
            possible * BENCH_ENTROPY_RAW_RATIO_NUM) {
            *entropy_raw = true;
            *aborted = true;
            offset = 0U;
            runs = 0U;
            goto rle_done;
        }
    }

    for (; word + 1U < BENCH_WORD_COUNT; p += 128U) {
        const uint64_t value0 = load_pair_word(p);
        const uint64_t value1 = load_pair_word(p + 64U);

        local_loads++;
        if (value0 == current) {
            run++;
        } else {
            put_u64_run(dst, &offset, current, run);
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                goto rle_done;
            }
            current = value0;
            run = 1U;
        }
        word++;

        local_loads++;
        if (value1 == current) {
            run++;
        } else {
            put_u64_run(dst, &offset, current, run);
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                goto rle_done;
            }
            current = value1;
            run = 1U;
        }
        word++;
    }

    for (; word < BENCH_WORD_COUNT; p += 64U) {
        const uint64_t value = load_pair_word(p);
        local_loads++;
        if (value == current) {
            run++;
        } else {
            put_u64_run(dst, &offset, current, run);
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                goto rle_done;
            }
            current = value;
            run = 1U;
        }
        word++;
    }

    put_u64_run(dst, &offset, current, run);
    runs++;

rle_done:
    *loads += local_loads;
    *encoded_len = offset;
    *run_count = runs;
    if (offset >= raw_pair_len) {
        *aborted = true;
    }
}

static bool IRAM_ATTR emit_pair_token_mixed(const uint8_t *raw,
                                            uint32_t pair,
                                            uint8_t *dst,
                                            uint32_t capacity,
                                            uint32_t *encoded_len,
                                            uint8_t *initial_level,
                                            uint32_t *token_count,
                                            bool *has_raw,
                                            bool *has_run,
                                            uint64_t *loads)
{
    const uint8_t *p = raw + pair;
    uint64_t current = load_pair_word(p);
    uint32_t word = 0U;
    uint32_t offset = 0U;
    uint32_t tokens = 0U;
    uint64_t local_loads = 1U;
    bool local_has_raw = false;
    bool local_has_run = false;

    *encoded_len = 0U;
    *initial_level = raw[pair] & 1U;
    *token_count = 0U;
    *has_raw = false;
    *has_run = false;

    if (capacity < (2U + BENCH_WORD_COUNT * BENCH_WORD_RLE_UNIT_BYTES)) {
        return false;
    }

    while (word < BENCH_WORD_COUNT) {
        uint64_t next = 0U;
        bool has_next = false;

        if (word + 1U < BENCH_WORD_COUNT) {
            next = load_pair_word(p + 64U);
            local_loads++;
            has_next = true;
        }

        if (has_next && next == current) {
            uint32_t run = 2U;
            uint64_t run_next = 0U;
            bool run_has_next = false;
            word += 2U;
            p += 128U;

            while (word < BENCH_WORD_COUNT) {
                const uint64_t value = load_pair_word(p);
                local_loads++;
                if (value != current) {
                    run_next = value;
                    run_has_next = true;
                    break;
                }
                run++;
                word++;
                p += 64U;
            }

            if (offset + 10U > capacity) {
                return false;
            }
            put_u16(dst + offset, (uint16_t)(BENCH_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u64(dst + offset, current);
            offset += 8U;
            tokens++;
            local_has_run = true;

            if (word < BENCH_WORD_COUNT) {
                current = run_has_next ? run_next : load_pair_word(p);
                local_loads += run_has_next ? 0U : 1U;
            }
            continue;
        }

        const uint32_t raw_header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        tokens++;
        local_has_raw = true;

        put_u64(dst + offset, current);
        offset += 8U;
        raw_len++;
        word++;
        p += 64U;

        if (has_next) {
            current = next;
        }

        while (word < BENCH_WORD_COUNT) {
            if (word + 1U >= BENCH_WORD_COUNT) {
                if (offset + 8U > capacity) {
                    return false;
                }
                put_u64(dst + offset, current);
                offset += 8U;
                raw_len++;
                word++;
                p += 64U;
                break;
            }

            next = load_pair_word(p + 64U);
            local_loads++;
            if (next == current) {
                break;
            }

            if (offset + 8U > capacity) {
                return false;
            }
            put_u64(dst + offset, current);
            offset += 8U;
            raw_len++;
            word++;
            p += 64U;
            current = next;
        }

        put_u16(dst + raw_header, (uint16_t)raw_len);
    }

    *loads += local_loads;
    *encoded_len = offset;
    *token_count = tokens;
    *has_raw = local_has_raw;
    *has_run = local_has_run;
    return tokens != 0U && offset != 0U;
}

static bool IRAM_ATTR emit_pair_token_mixed_contiguous(
    const uint8_t *pair_major,
    uint32_t pair,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    uint8_t *initial_level,
    uint32_t *token_count,
    bool *has_raw,
    bool *has_run,
    uint64_t *loads)
{
    const uint8_t *p = pair_major + pair * BENCH_GROUP_COUNT;
    uint64_t current = load_pair_word_contiguous(p);
    uint32_t word = 0U;
    uint32_t offset = 0U;
    uint32_t tokens = 0U;
    uint64_t local_loads = 1U;
    bool local_has_raw = false;
    bool local_has_run = false;

    *encoded_len = 0U;
    *initial_level = p[0] & 1U;
    *token_count = 0U;
    *has_raw = false;
    *has_run = false;

    if (capacity < (2U + BENCH_WORD_COUNT * BENCH_WORD_RLE_UNIT_BYTES)) {
        return false;
    }

    while (word < BENCH_WORD_COUNT) {
        uint64_t next = 0U;
        bool has_next = false;

        if (word + 1U < BENCH_WORD_COUNT) {
            next = load_pair_word_contiguous(p + 8U);
            local_loads++;
            has_next = true;
        }

        if (has_next && next == current) {
            uint32_t run = 2U;
            uint64_t run_next = 0U;
            bool run_has_next = false;
            word += 2U;
            p += 16U;

            while (word < BENCH_WORD_COUNT) {
                const uint64_t value = load_pair_word_contiguous(p);
                local_loads++;
                if (value != current) {
                    run_next = value;
                    run_has_next = true;
                    break;
                }
                run++;
                word++;
                p += 8U;
            }

            if (offset + 10U > capacity) {
                return false;
            }
            put_u16(dst + offset, (uint16_t)(BENCH_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u64(dst + offset, current);
            offset += 8U;
            tokens++;
            local_has_run = true;

            if (word < BENCH_WORD_COUNT) {
                current = run_has_next ? run_next : load_pair_word_contiguous(p);
                local_loads += run_has_next ? 0U : 1U;
            }
            continue;
        }

        const uint32_t raw_header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        tokens++;
        local_has_raw = true;

        put_u64(dst + offset, current);
        offset += 8U;
        raw_len++;
        word++;
        p += 8U;

        if (has_next) {
            current = next;
        }

        while (word < BENCH_WORD_COUNT) {
            if (word + 1U >= BENCH_WORD_COUNT) {
                if (offset + 8U > capacity) {
                    return false;
                }
                put_u64(dst + offset, current);
                offset += 8U;
                raw_len++;
                word++;
                p += 8U;
                break;
            }

            next = load_pair_word_contiguous(p + 8U);
            local_loads++;
            if (next == current) {
                break;
            }

            if (offset + 8U > capacity) {
                return false;
            }
            put_u64(dst + offset, current);
            offset += 8U;
            raw_len++;
            word++;
            p += 8U;
            current = next;
        }

        put_u16(dst + raw_header, (uint16_t)raw_len);
    }

    *loads += local_loads;
    *encoded_len = offset;
    *token_count = tokens;
    *has_raw = local_has_raw;
    *has_run = local_has_run;
    return tokens != 0U && offset != 0U;
}

static bool IRAM_ATTR emit_pair_token_mixed_pair2_major16(
    const uint8_t *pair2_major,
    uint32_t pair,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    uint8_t *initial_level,
    uint32_t *token_count,
    bool *has_raw,
    bool *has_run,
    uint64_t *loads)
{
    uint64_t current = load_pair_word_pair2_tiled16(pair2_major, pair, 0U);
    uint32_t word = 0U;
    uint32_t offset = 0U;
    uint32_t tokens = 0U;
    uint64_t local_loads = 1U;
    bool local_has_raw = false;
    bool local_has_run = false;

    *encoded_len = 0U;
    *initial_level = (uint8_t)(current & 1U);
    *token_count = 0U;
    *has_raw = false;
    *has_run = false;

    if (capacity < (2U + BENCH_WORD_COUNT * BENCH_WORD_RLE_UNIT_BYTES)) {
        return false;
    }

    while (word < BENCH_WORD_COUNT) {
        uint64_t next = 0U;
        bool has_next = false;

        if (word + 1U < BENCH_WORD_COUNT) {
            next = load_pair_word_pair2_tiled16(pair2_major, pair, word + 1U);
            local_loads++;
            has_next = true;
        }

        if (has_next && next == current) {
            uint32_t run = 2U;
            uint64_t run_next = 0U;
            bool run_has_next = false;
            word += 2U;

            while (word < BENCH_WORD_COUNT) {
                const uint64_t value =
                    load_pair_word_pair2_tiled16(pair2_major, pair, word);
                local_loads++;
                if (value != current) {
                    run_next = value;
                    run_has_next = true;
                    break;
                }
                run++;
                word++;
            }

            if (offset + 10U > capacity) {
                return false;
            }
            put_u16(dst + offset, (uint16_t)(BENCH_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u64(dst + offset, current);
            offset += 8U;
            tokens++;
            local_has_run = true;

            if (word < BENCH_WORD_COUNT) {
                current =
                    run_has_next ? run_next :
                                   load_pair_word_pair2_tiled16(
                                       pair2_major, pair, word);
                local_loads += run_has_next ? 0U : 1U;
            }
            continue;
        }

        const uint32_t raw_header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        tokens++;
        local_has_raw = true;

        put_u64(dst + offset, current);
        offset += 8U;
        raw_len++;
        word++;

        if (has_next) {
            current = next;
        }

        while (word < BENCH_WORD_COUNT) {
            if (word + 1U >= BENCH_WORD_COUNT) {
                if (offset + 8U > capacity) {
                    return false;
                }
                put_u64(dst + offset, current);
                offset += 8U;
                raw_len++;
                word++;
                break;
            }

            next = load_pair_word_pair2_tiled16(pair2_major, pair, word + 1U);
            local_loads++;
            if (next == current) {
                break;
            }

            if (offset + 8U > capacity) {
                return false;
            }
            put_u64(dst + offset, current);
            offset += 8U;
            raw_len++;
            word++;
            current = next;
        }

        put_u16(dst + raw_header, (uint16_t)raw_len);
    }

    *loads += local_loads;
    *encoded_len = offset;
    *token_count = tokens;
    *has_raw = local_has_raw;
    *has_run = local_has_run;
    return tokens != 0U && offset != 0U;
}

static bool IRAM_ATTR emit_pair_token_mixed_ppa_row_lane(
    const uint8_t *row,
    uint32_t lane,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    uint8_t *initial_level,
    uint32_t *token_count,
    bool *has_raw,
    bool *has_run,
    uint64_t *loads)
{
    uint64_t current = load_ppa_row_lane_word(row, lane, 0U);
    uint32_t word = 0U;
    uint32_t offset = 0U;
    uint32_t tokens = 0U;
    uint64_t local_loads = 1U;
    bool local_has_raw = false;
    bool local_has_run = false;

    *encoded_len = 0U;
    *initial_level = (uint8_t)(current & 1U);
    *token_count = 0U;
    *has_raw = false;
    *has_run = false;

    if (capacity < (2U + BENCH_PPA_ROW_WORD_COUNT *
                              BENCH_WORD_RLE_UNIT_BYTES)) {
        return false;
    }

    while (word < BENCH_PPA_ROW_WORD_COUNT) {
        uint64_t next = 0U;
        bool has_next = false;

        if (word + 1U < BENCH_PPA_ROW_WORD_COUNT) {
            next = load_ppa_row_lane_word(row, lane, word + 1U);
            local_loads++;
            has_next = true;
        }

        if (has_next && next == current) {
            uint32_t run = 2U;
            uint64_t run_next = 0U;
            bool run_has_next = false;
            word += 2U;

            while (word < BENCH_PPA_ROW_WORD_COUNT) {
                const uint64_t value =
                    load_ppa_row_lane_word(row, lane, word);
                local_loads++;
                if (value != current) {
                    run_next = value;
                    run_has_next = true;
                    break;
                }
                run++;
                word++;
            }

            if (offset + 10U > capacity) {
                return false;
            }
            put_u16(dst + offset, (uint16_t)(BENCH_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u64(dst + offset, current);
            offset += 8U;
            tokens++;
            local_has_run = true;

            if (word < BENCH_PPA_ROW_WORD_COUNT) {
                current =
                    run_has_next ? run_next :
                                   load_ppa_row_lane_word(row, lane, word);
                local_loads += run_has_next ? 0U : 1U;
            }
            continue;
        }

        const uint32_t raw_header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        tokens++;
        local_has_raw = true;

        put_u64(dst + offset, current);
        offset += 8U;
        raw_len++;
        word++;

        if (has_next) {
            current = next;
        }

        while (word < BENCH_PPA_ROW_WORD_COUNT) {
            if (word + 1U >= BENCH_PPA_ROW_WORD_COUNT) {
                if (offset + 8U > capacity) {
                    return false;
                }
                put_u64(dst + offset, current);
                offset += 8U;
                raw_len++;
                word++;
                break;
            }

            next = load_ppa_row_lane_word(row, lane, word + 1U);
            local_loads++;
            if (next == current) {
                break;
            }

            if (offset + 8U > capacity) {
                return false;
            }
            put_u64(dst + offset, current);
            offset += 8U;
            raw_len++;
            word++;
            current = next;
        }

        put_u16(dst + raw_header, (uint16_t)raw_len);
    }

    *loads += local_loads;
    *encoded_len = offset;
    *token_count = tokens;
    *has_raw = local_has_raw;
    *has_run = local_has_run;
    return tokens != 0U && offset != 0U;
}

static bool emit_pair_raw(const uint8_t *raw,
                          uint32_t pair,
                          uint8_t *dst,
                          uint32_t capacity,
                          uint32_t *encoded_len,
                          uint8_t *initial_level)
{
    if (capacity < BENCH_GROUP_COUNT) {
        return false;
    }
    const uint8_t *src = raw + pair;
    *initial_level = src[0] & 1U;
    for (uint32_t group = 0; group < BENCH_GROUP_COUNT; group++) {
        dst[group] = src[group * BENCH_PAIR_COUNT];
    }
    *encoded_len = BENCH_GROUP_COUNT;
    return true;
}

static void write_pair_header(uint8_t *dst,
                              uint8_t pair,
                              uint8_t encoding,
                              uint8_t initial_level,
                              uint8_t aux,
                              uint32_t encoded_len,
                              uint32_t run_count)
{
    dst[0] = pair;
    dst[1] = encoding;
    dst[2] = initial_level;
    dst[3] = aux;
    put_u32(dst + 4U, encoded_len);
    put_u32(dst + 8U, run_count);
}

static bool IRAM_ATTR encode_prle_frame(const uint8_t * restrict raw,
                                        uint8_t * restrict dst,
                                        uint32_t capacity,
                                        uint32_t sequence,
                                        uint32_t * restrict frame_len,
                                        uint32_t * restrict rle_mask,
                                        uint32_t * restrict raw_mask,
                                        uint32_t * restrict entropy_raw_mask,
                                        uint64_t * restrict loads)
{
    if (capacity < BENCH_FRAME_HEADER_BYTES) {
        return false;
    }

    *frame_len = 0U;
    *rle_mask = 0U;
    *raw_mask = 0U;
    *entropy_raw_mask = 0U;

    uint32_t off = BENCH_FRAME_HEADER_BYTES;
    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        if (off + BENCH_PAIR_HEADER_BYTES > capacity) {
            return false;
        }
        uint8_t *pair_header = dst + off;
        off += BENCH_PAIR_HEADER_BYTES;

        bool use_raw = false;
        bool aborted = false;
        bool entropy_raw = false;
        bool has_token_raw = false;
        bool has_token_run = false;
        uint32_t encoded_len = 0U;
        uint8_t initial_level = 0U;
        uint32_t run_count = 0U;

#if BENCH_ENCODER_TOKEN_MIXED
        if (!emit_pair_token_mixed(raw, pair, dst + off, capacity - off,
                                   &encoded_len, &initial_level, &run_count,
                                   &has_token_raw, &has_token_run, loads)) {
            return false;
        }
        if (has_token_raw) {
            *raw_mask |= (1UL << pair);
        }
        if (has_token_run) {
            *rle_mask |= (1UL << pair);
        }
        write_pair_header(pair_header, (uint8_t)pair,
                          BENCH_ENCODING_TOKEN_MIXED, initial_level,
                          BENCH_WORD_RLE_UNIT_BYTES, encoded_len, run_count);
#else
        emit_pair_word_rle(raw, pair, dst + off, &encoded_len, &initial_level,
                           &run_count, &aborted, &entropy_raw, loads);
        if (entropy_raw) {
            *entropy_raw_mask |= (1UL << pair);
            use_raw = true;
        } else if (aborted || encoded_len >= BENCH_GROUP_COUNT) {
            use_raw = true;
        }

        if (use_raw) {
            encoded_len = 0U;
            run_count = 0U;
            if (!emit_pair_raw(raw, pair, dst + off, capacity - off,
                               &encoded_len, &initial_level)) {
                return false;
            }
            write_pair_header(pair_header, (uint8_t)pair, BENCH_ENCODING_RAW,
                              initial_level, 0U, encoded_len, 0U);
            *raw_mask |= (1UL << pair);
        } else {
            write_pair_header(pair_header, (uint8_t)pair,
                              BENCH_ENCODING_WORD_RLE, initial_level,
                              BENCH_WORD_RLE_UNIT_BYTES, encoded_len,
                              run_count);
            *rle_mask |= (1UL << pair);
        }
#endif

        if (encoded_len == 0U || encoded_len > capacity - off) {
            return false;
        }
        off += encoded_len;
    }

    put_u32(dst + 0U, BENCH_FRAME_MAGIC);
    put_u16(dst + 4U, 1U);
    put_u16(dst + 6U, BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 8U, sequence);
    put_u32(dst + 12U, 40000000U);
    put_u32(dst + 16U, 0xFFU);
    put_u32(dst + 20U, BENCH_SAMPLE_COUNT);
    put_u32(dst + 24U, off - BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 28U, BENCH_FRAME_FLAG_PAIR_LAYOUT);
    put_u32(dst + 32U, BENCH_DMA_BLOCK_BYTES);
    put_u32(dst + 36U, 0U);
    put_u64(dst + 40U, (uint64_t)sequence * BENCH_DMA_BLOCK_BYTES);

    *frame_len = off;
    return true;
}

static bool IRAM_ATTR encode_prle_frame_pair_major(
    const uint8_t * restrict pair_major,
    uint8_t * restrict dst,
    uint32_t capacity,
    uint32_t sequence,
    uint32_t * restrict frame_len,
    uint32_t * restrict rle_mask,
    uint32_t * restrict raw_mask,
    uint32_t * restrict entropy_raw_mask,
    uint64_t * restrict loads)
{
    if (capacity < BENCH_FRAME_HEADER_BYTES) {
        return false;
    }

    *frame_len = 0U;
    *rle_mask = 0U;
    *raw_mask = 0U;
    *entropy_raw_mask = 0U;

    uint32_t off = BENCH_FRAME_HEADER_BYTES;
    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        if (off + BENCH_PAIR_HEADER_BYTES > capacity) {
            return false;
        }
        uint8_t *pair_header = dst + off;
        off += BENCH_PAIR_HEADER_BYTES;

        bool has_token_raw = false;
        bool has_token_run = false;
        uint32_t encoded_len = 0U;
        uint8_t initial_level = 0U;
        uint32_t run_count = 0U;

#if BENCH_ENCODER_TOKEN_MIXED
        if (!emit_pair_token_mixed_contiguous(
                pair_major, pair, dst + off, capacity - off, &encoded_len,
                &initial_level, &run_count, &has_token_raw, &has_token_run,
                loads)) {
            return false;
        }
        if (has_token_raw) {
            *raw_mask |= (1UL << pair);
        }
        if (has_token_run) {
            *rle_mask |= (1UL << pair);
        }
        write_pair_header(pair_header, (uint8_t)pair,
                          BENCH_ENCODING_TOKEN_MIXED, initial_level,
                          BENCH_WORD_RLE_UNIT_BYTES, encoded_len, run_count);
#else
        (void)pair_major;
        return false;
#endif

        if (encoded_len == 0U || encoded_len > capacity - off) {
            return false;
        }
        off += encoded_len;
    }

    put_u32(dst + 0U, BENCH_FRAME_MAGIC);
    put_u16(dst + 4U, 1U);
    put_u16(dst + 6U, BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 8U, sequence);
    put_u32(dst + 12U, 40000000U);
    put_u32(dst + 16U, 0xFFU);
    put_u32(dst + 20U, BENCH_SAMPLE_COUNT);
    put_u32(dst + 24U, off - BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 28U, BENCH_FRAME_FLAG_PAIR_LAYOUT);
    put_u32(dst + 32U, BENCH_DMA_BLOCK_BYTES);
    put_u32(dst + 36U, 0U);
    put_u64(dst + 40U, (uint64_t)sequence * BENCH_DMA_BLOCK_BYTES);

    *frame_len = off;
    return true;
}

static bool IRAM_ATTR encode_prle_frame_pair2_major16(
    const uint8_t * restrict pair2_major,
    uint8_t * restrict dst,
    uint32_t capacity,
    uint32_t sequence,
    uint32_t * restrict frame_len,
    uint32_t * restrict rle_mask,
    uint32_t * restrict raw_mask,
    uint32_t * restrict entropy_raw_mask,
    uint64_t * restrict loads)
{
    if (capacity < BENCH_FRAME_HEADER_BYTES) {
        return false;
    }

    *frame_len = 0U;
    *rle_mask = 0U;
    *raw_mask = 0U;
    *entropy_raw_mask = 0U;

    uint32_t off = BENCH_FRAME_HEADER_BYTES;
    for (uint32_t pair = 0; pair < BENCH_PAIR_COUNT; pair++) {
        if (off + BENCH_PAIR_HEADER_BYTES > capacity) {
            return false;
        }
        uint8_t *pair_header = dst + off;
        off += BENCH_PAIR_HEADER_BYTES;

        bool has_token_raw = false;
        bool has_token_run = false;
        uint32_t encoded_len = 0U;
        uint8_t initial_level = 0U;
        uint32_t run_count = 0U;

#if BENCH_ENCODER_TOKEN_MIXED
        if (!emit_pair_token_mixed_pair2_major16(
                pair2_major, pair, dst + off, capacity - off, &encoded_len,
                &initial_level, &run_count, &has_token_raw, &has_token_run,
                loads)) {
            return false;
        }
        if (has_token_raw) {
            *raw_mask |= (1UL << pair);
        }
        if (has_token_run) {
            *rle_mask |= (1UL << pair);
        }
        write_pair_header(pair_header, (uint8_t)pair,
                          BENCH_ENCODING_TOKEN_MIXED, initial_level,
                          BENCH_WORD_RLE_UNIT_BYTES, encoded_len, run_count);
#else
        (void)pair2_major;
        return false;
#endif

        if (encoded_len == 0U || encoded_len > capacity - off) {
            return false;
        }
        off += encoded_len;
    }

    put_u32(dst + 0U, BENCH_FRAME_MAGIC);
    put_u16(dst + 4U, 1U);
    put_u16(dst + 6U, BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 8U, sequence);
    put_u32(dst + 12U, 40000000U);
    put_u32(dst + 16U, 0xFFU);
    put_u32(dst + 20U, BENCH_SAMPLE_COUNT);
    put_u32(dst + 24U, off - BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 28U, BENCH_FRAME_FLAG_PAIR_LAYOUT);
    put_u32(dst + 32U, BENCH_DMA_BLOCK_BYTES);
    put_u32(dst + 36U, 0U);
    put_u64(dst + 40U, (uint64_t)sequence * BENCH_DMA_BLOCK_BYTES);

    *frame_len = off;
    return true;
}

static bool IRAM_ATTR encode_prle_frame_ppa_row_lanes(
    const uint8_t * restrict ppa_rows,
    uint8_t * restrict dst,
    uint32_t capacity,
    uint32_t sequence,
    uint32_t * restrict frame_len,
    uint32_t * restrict rle_mask,
    uint32_t * restrict raw_mask,
    uint32_t * restrict entropy_raw_mask,
    uint64_t * restrict loads)
{
    if (capacity < BENCH_FRAME_HEADER_BYTES ||
        (BENCH_RGB565_OUT_WIDTH % BENCH_WORD_RLE_UNIT_BYTES) != 0U ||
        BENCH_PPA_ROW_LANE_COUNT > 1024U) {
        return false;
    }

    *frame_len = 0U;
    *rle_mask = 0U;
    *raw_mask = 0U;
    *entropy_raw_mask = 0U;

    uint32_t off = BENCH_FRAME_HEADER_BYTES;
    for (uint32_t stream = 0; stream < BENCH_PPA_ROW_LANE_COUNT; stream++) {
        if (off + BENCH_PAIR_HEADER_BYTES > capacity) {
            return false;
        }
        uint8_t *pair_header = dst + off;
        off += BENCH_PAIR_HEADER_BYTES;

        const uint32_t row = stream >> 1U;
        const uint32_t lane = stream & 1U;
        const uint8_t *row_base =
            ppa_rows + row * BENCH_RGB565_OUT_STRIDE_BYTES;
        bool has_token_raw = false;
        bool has_token_run = false;
        uint32_t encoded_len = 0U;
        uint8_t initial_level = 0U;
        uint32_t run_count = 0U;

        if (!emit_pair_token_mixed_ppa_row_lane(
                row_base, lane, dst + off, capacity - off, &encoded_len,
                &initial_level, &run_count, &has_token_raw, &has_token_run,
                loads)) {
            return false;
        }
        if (stream < 32U) {
            if (has_token_raw) {
                *raw_mask |= (1UL << stream);
            }
            if (has_token_run) {
                *rle_mask |= (1UL << stream);
            }
        }
        write_pair_header(pair_header, (uint8_t)stream,
                          BENCH_ENCODING_TOKEN_MIXED, initial_level,
                          (uint8_t)(stream >> 8U), encoded_len, run_count);

        if (encoded_len == 0U || encoded_len > capacity - off) {
            return false;
        }
        off += encoded_len;
    }

    put_u32(dst + 0U, BENCH_FRAME_MAGIC);
    put_u16(dst + 4U, 1U);
    put_u16(dst + 6U, BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 8U, sequence);
    put_u32(dst + 12U, 40000000U);
    put_u32(dst + 16U, 0xFFU);
    put_u32(dst + 20U, BENCH_SAMPLE_COUNT);
    put_u32(dst + 24U, off - BENCH_FRAME_HEADER_BYTES);
    put_u32(dst + 28U,
            BENCH_FRAME_FLAG_PAIR_LAYOUT | BENCH_FRAME_FLAG_PPA_ROW_LANES);
    put_u32(dst + 32U, BENCH_DMA_BLOCK_BYTES);
    put_u32(dst + 36U, BENCH_RGB565_GROUPS_PER_ROW);
    put_u64(dst + 40U, (uint64_t)sequence * BENCH_DMA_BLOCK_BYTES);

    *frame_len = off;
    return true;
}

static bool IRAM_ATTR encode_prle_frame_layout(
    const uint8_t * restrict raw,
    bench_raw_layout_t raw_layout,
    uint8_t * restrict dst,
    uint32_t capacity,
    uint32_t sequence,
    uint32_t * restrict frame_len,
    uint32_t * restrict rle_mask,
    uint32_t * restrict raw_mask,
    uint32_t * restrict entropy_raw_mask,
    uint64_t * restrict loads)
{
    switch (raw_layout) {
    case BENCH_RAW_LAYOUT_PAIR_MAJOR8:
        return encode_prle_frame_pair_major(raw, dst, capacity, sequence,
                                            frame_len, rle_mask, raw_mask,
                                            entropy_raw_mask, loads);
    case BENCH_RAW_LAYOUT_PAIR2_MAJOR16:
        return encode_prle_frame_pair2_major16(raw, dst, capacity, sequence,
                                               frame_len, rle_mask, raw_mask,
                                               entropy_raw_mask, loads);
    case BENCH_RAW_LAYOUT_PPA_ROW_LANES:
        return encode_prle_frame_ppa_row_lanes(raw, dst, capacity, sequence,
                                               frame_len, rle_mask, raw_mask,
                                               entropy_raw_mask, loads);
    case BENCH_RAW_LAYOUT_NATIVE:
    default:
        return encode_prle_frame(raw, dst, capacity, sequence, frame_len,
                                 rle_mask, raw_mask, entropy_raw_mask, loads);
    }
}

static bool IRAM_ATTR dma2d_done_cb(dma2d_channel_handle_t dma2d_chan,
                                    dma2d_event_data_t *event_data,
                                    void *user_data)
{
    (void)dma2d_chan;
    (void)event_data;
    bench_dma2d_transaction_t *transaction =
        (bench_dma2d_transaction_t *)user_data;
    BaseType_t hp_task_woken = pdFALSE;
    if (transaction != NULL && transaction->config.wait_ctx != NULL &&
        transaction->config.wait_ctx->done_sem != NULL) {
        xSemaphoreGiveFromISR(transaction->config.wait_ctx->done_sem,
                              &hp_task_woken);
    }
    return hp_task_woken == pdTRUE;
}

static bool dma2d_on_picked(uint32_t channel_num,
                            const dma2d_trans_channel_info_t *dma2d_chans,
                            void *user_config)
{
    if (channel_num != 2U || dma2d_chans == NULL || user_config == NULL) {
        return false;
    }

    bench_dma2d_transaction_t *transaction =
        (bench_dma2d_transaction_t *)user_config;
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
        .on_recv_eof = dma2d_done_cb,
    };
    (void)dma2d_register_rx_event_callbacks(rx_chan, &rx_callbacks, transaction);
    (void)dma2d_set_desc_addr(tx_chan, transaction->config.tx_desc_base_addr);
    (void)dma2d_set_desc_addr(rx_chan, transaction->config.rx_desc_base_addr);
    (void)dma2d_start(tx_chan);
    (void)dma2d_start(rx_chan);
    return false;
}

static dma2d_descriptor_t *dma2d_desc_at(uint8_t *base)
{
    return (dma2d_descriptor_t *)(void *)base;
}

static void dma2d_init_desc_linear(dma2d_descriptor_t *desc,
                                   void *buffer,
                                   uint32_t length,
                                   bool tx_eof)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = length & 0x3FFFU;
    desc->hb_length = length & 0x3FFFU;
    desc->va_size = (length >> 14U) & 0x3FFFU;
    desc->ha_length = (length >> 14U) & 0x3FFFU;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->suc_eof = tx_eof ? 1U : 0U;
    desc->dma2d_en = 0U;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = buffer;
    desc->next = NULL;
}

static void dma2d_prepare_copy_transaction(bench_dma2d_transaction_t *transaction,
                                           SemaphoreHandle_t done_sem)
{
    memset(transaction, 0, sizeof(*transaction) + SIZEOF_DMA2D_TRANS_T);
    transaction->wait_ctx.done_sem = done_sem;
    transaction->config.ability = (dma2d_transfer_ability_t) {
        .desc_burst_en = true,
        .data_burst_length = 128,
        .access_ext_mem = true,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    transaction->config.wait_ctx = &transaction->wait_ctx;
    transaction->transaction = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .on_job_picked = dma2d_on_picked,
        .user_config = transaction,
    };
}

static esp_err_t dma2d_copy_blocking(dma2d_pool_handle_t pool,
                                     uint8_t *tx_desc_base,
                                     uint8_t *rx_desc_base,
                                     bench_dma2d_transaction_t *transaction,
                                     SemaphoreHandle_t done_sem,
                                     const void *src,
                                     void *dst,
                                     uint32_t len)
{
    if (pool == NULL || tx_desc_base == NULL || rx_desc_base == NULL ||
        transaction == NULL || done_sem == NULL || src == NULL || dst == NULL ||
        len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    dma2d_descriptor_t *tx = dma2d_desc_at(tx_desc_base);
    dma2d_descriptor_t *rx = dma2d_desc_at(rx_desc_base);
    dma2d_init_desc_linear(tx, (void *)src, len, true);
    dma2d_init_desc_linear(rx, dst, len, false);

    cache_msync_range(src, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
#if BENCH_DMA2D_SYNC_DST_BEFORE_COPY
    cache_msync_range(dst, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
#endif
    cache_msync_range(tx_desc_base, BENCH_CACHE_LINE_SIZE,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    cache_msync_range(rx_desc_base, BENCH_CACHE_LINE_SIZE,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    while (xSemaphoreTake(done_sem, 0) == pdTRUE) {
    }
    transaction->config.tx_desc_base_addr = (intptr_t)tx;
    transaction->config.rx_desc_base_addr = (intptr_t)rx;

    esp_err_t ret = dma2d_enqueue(pool, &transaction->transaction,
                                  (dma2d_trans_t *)transaction->transaction_placeholder);
    if (ret == ESP_OK &&
        xSemaphoreTake(done_sem, pdMS_TO_TICKS(2000)) != pdTRUE) {
        bool need_yield = false;
        (void)dma2d_force_end((dma2d_trans_t *)transaction->transaction_placeholder,
                              &need_yield);
        ret = ESP_ERR_TIMEOUT;
    }
    return ret;
}

static bool verify_slots(const char *name,
                         const uint8_t *raw,
                         bench_raw_layout_t raw_layout,
                         uint8_t *stage,
                         const uint8_t *psram_ring,
                         const uint32_t *slot_sequence,
                         uint32_t frame_len,
                         uint32_t slot_count)
{
    for (uint32_t slot = 0; slot < slot_count; slot++) {
        const uint32_t sequence = slot_sequence[slot];
        const uint8_t *actual = psram_ring + (size_t)slot * frame_len;
        if (sequence == 0U) {
            for (uint32_t i = 0; i < frame_len; i++) {
                if (actual[i] != 0U) {
                    printf("verify_failed name=%s slot=%" PRIu32
                           " expected_zero first_bad=%" PRIu32
                           " actual=0x%02x\n",
                           name, slot, i, actual[i]);
                    return false;
                }
            }
            continue;
        }

        uint64_t loads = 0U;
        uint32_t expected_len = 0U;
        uint32_t rle_mask = 0U;
        uint32_t raw_mask = 0U;
        uint32_t entropy_raw_mask = 0U;
        const bool encoded =
            encode_prle_frame_layout(raw, raw_layout, stage, BENCH_STAGE_BYTES,
                                     sequence, &expected_len, &rle_mask,
                                     &raw_mask, &entropy_raw_mask, &loads);
        if (!encoded ||
            expected_len != frame_len) {
            printf("verify_failed name=%s slot=%" PRIu32
                   " sequence=%" PRIu32 " rebuild_len=%" PRIu32
                   " frame_len=%" PRIu32 "\n",
                   name, slot, sequence, expected_len, frame_len);
            return false;
        }
        if (memcmp(actual, stage, frame_len) != 0) {
            uint32_t first_bad = UINT32_MAX;
            for (uint32_t i = 0; i < frame_len; i++) {
                if (actual[i] != stage[i]) {
                    first_bad = i;
                    break;
                }
            }
            printf("verify_failed name=%s slot=%" PRIu32
                   " sequence=%" PRIu32 " first_bad=%" PRIu32
                   " actual=0x%02x expected=0x%02x\n",
                   name, slot, sequence, first_bad,
                   first_bad != UINT32_MAX ? actual[first_bad] : 0U,
                   first_bad != UINT32_MAX ? stage[first_bad] : 0U);
            return false;
        }
    }
    return true;
}

static esp_err_t run_1s(const char *name,
                        dma2d_pool_handle_t pool,
                        uint8_t *tx_desc,
                        uint8_t *rx_desc,
                        bench_dma2d_transaction_t *transaction,
                        SemaphoreHandle_t done_sem,
                        const uint8_t *raw,
                        bench_raw_layout_t raw_layout,
                        uint8_t *stage,
                        uint8_t *psram_ring,
                        uint32_t *slot_sequence,
                        uint32_t slot_count,
                        bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = name;
    memset(psram_ring, 0, BENCH_PSRAM_RING_BYTES);
    cache_msync_range(psram_ring, BENCH_PSRAM_RING_BYTES,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    memset(slot_sequence, 0, (size_t)slot_count * sizeof(slot_sequence[0]));

    uint32_t frame_len = 0U;
    uint32_t slot = 0U;
    uint32_t sequence = 1U;
    bench_marker_t encode_marker = {0};
    bench_marker_t dma_marker = {0};
    esp_err_t marker_ret =
        bench_marker_init(BENCH_WORKER0_ENCODE_GPIO, &encode_marker);
    if (marker_ret != ESP_OK) {
        printf("marker_init_failed gpio=%d err=0x%x\n",
               BENCH_WORKER0_ENCODE_GPIO, (unsigned)marker_ret);
    }
    marker_ret = bench_marker_init(BENCH_WORKER0_DMA_GPIO, &dma_marker);
    if (marker_ret != ESP_OK) {
        printf("marker_init_failed gpio=%d err=0x%x\n",
               BENCH_WORKER0_DMA_GPIO, (unsigned)marker_ret);
    }
    printf("run_1s_markers worker0_encode_gpio=%d mask=0x%08" PRIx32
           " worker0_dma_gpio=%d mask=0x%08" PRIx32 "\n",
           BENCH_WORKER0_ENCODE_GPIO, encode_marker.mask,
           BENCH_WORKER0_DMA_GPIO, dma_marker.mask);
    const int64_t total_start = esp_timer_get_time();

    for (uint32_t frame_index = 0; frame_index < BENCH_TEST_FRAME_COUNT;
         frame_index++) {
        uint64_t loads = 0U;
        uint32_t rle_mask = 0U;
        uint32_t raw_mask = 0U;
        uint32_t entropy_raw_mask = 0U;
#if BENCH_MEASURE_PHASE_TIMING
        const int64_t encode_start = esp_timer_get_time();
#endif
        bench_marker_set(&encode_marker);
        const bool encoded =
            encode_prle_frame_layout(raw, raw_layout, stage, BENCH_STAGE_BYTES,
                                     sequence, &frame_len, &rle_mask,
                                     &raw_mask, &entropy_raw_mask, &loads);
        bench_marker_clear(&encode_marker);
#if BENCH_MEASURE_PHASE_TIMING
        result->encode_us +=
            (uint64_t)(esp_timer_get_time() - encode_start);
#endif
        if (!encoded || frame_len == 0U ||
            frame_len > BENCH_STAGE_BYTES ||
            frame_len > BENCH_PSRAM_RING_BYTES / 2U) {
            bench_marker_release(&dma_marker);
            bench_marker_release(&encode_marker);
            return ESP_ERR_INVALID_SIZE;
        }

        if (slot >= slot_count) {
            slot = 0U;
            result->wraps++;
        }
        const uint32_t write_offset = slot * frame_len;
#if BENCH_MEASURE_PHASE_TIMING
        const int64_t dma_start = esp_timer_get_time();
#endif
        bench_marker_set(&dma_marker);
        esp_err_t ret = dma2d_copy_blocking(pool, tx_desc, rx_desc, transaction,
                                            done_sem, stage,
                                            psram_ring + write_offset,
                                            frame_len);
        bench_marker_clear(&dma_marker);
#if BENCH_MEASURE_PHASE_TIMING
        result->dma_us += (uint64_t)(esp_timer_get_time() - dma_start);
#endif
        if (ret != ESP_OK) {
            bench_marker_release(&dma_marker);
            bench_marker_release(&encode_marker);
            return ret;
        }

        slot_sequence[slot] = sequence;
        slot++;
        result->frames++;
        result->loads += loads;
        result->bytes_written += frame_len;
        result->last_rle_mask = rle_mask;
        result->last_raw_mask = raw_mask;
        result->last_entropy_raw_mask = entropy_raw_mask;
        sequence++;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    bench_marker_release(&dma_marker);
    bench_marker_release(&encode_marker);

    cache_msync_range(psram_ring, BENCH_PSRAM_RING_BYTES,
                      ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    result->checksum = checksum32(psram_ring, BENCH_PSRAM_RING_BYTES);
    result->verify_failed = verify_slots(name, raw, raw_layout, stage,
                                         psram_ring,
                                         slot_sequence, frame_len,
                                         slot_count) ? 0U : 1U;
    return ESP_OK;
}

static esp_err_t run_1s_ppa_rgb565_single_core(
    const char *name,
    dma2d_pool_handle_t pool,
    uint8_t *tx_desc,
    uint8_t *rx_desc,
    bench_dma2d_transaction_t *transaction,
    SemaphoreHandle_t done_sem,
    ppa_client_handle_t ppa_client,
    const bench_ppa_transpose_result_t *ppa_config,
    const uint8_t *raw_input_blocks,
    uint32_t raw_input_count,
    uint8_t *raw_sample_2pair_block,
    uint8_t *stage,
    uint8_t *psram_ring,
    uint32_t *slot_sequence,
    uint32_t slot_count,
    bench_result_t *result)
{
    if (raw_input_count == 0U || ppa_client == NULL || ppa_config == NULL ||
        !ppa_config->valid) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = name;
    memset(psram_ring, 0, BENCH_PSRAM_RING_BYTES);
    cache_msync_range(psram_ring, BENCH_PSRAM_RING_BYTES,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    memset(slot_sequence, 0, (size_t)slot_count * sizeof(slot_sequence[0]));

    uint32_t frame_len = 0U;
    uint32_t slot = 0U;
    uint32_t sequence = 1U;
    bench_marker_t encode_marker = {0};
    bench_marker_t dma_marker = {0};
    esp_err_t marker_ret =
        bench_marker_init(BENCH_WORKER0_ENCODE_GPIO, &encode_marker);
    if (marker_ret != ESP_OK) {
        printf("marker_init_failed gpio=%d err=0x%x\n",
               BENCH_WORKER0_ENCODE_GPIO, (unsigned)marker_ret);
    }
    marker_ret = bench_marker_init(BENCH_WORKER0_DMA_GPIO, &dma_marker);
    if (marker_ret != ESP_OK) {
        printf("marker_init_failed gpio=%d err=0x%x\n",
               BENCH_WORKER0_DMA_GPIO, (unsigned)marker_ret);
    }
    printf("run_1s_ppa_rgb565_markers worker0_encode_gpio=%d mask=0x%08"
           PRIx32 " worker0_dma_gpio=%d mask=0x%08" PRIx32 "\n",
           BENCH_WORKER0_ENCODE_GPIO, encode_marker.mask,
           BENCH_WORKER0_DMA_GPIO, dma_marker.mask);

    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame_index = 0; frame_index < BENCH_TEST_FRAME_COUNT;
         frame_index++) {
        const uint8_t *raw =
            raw_input_blocks +
            (frame_index % raw_input_count) * BENCH_DMA_BLOCK_BYTES;
        uint64_t loads = 0U;
        uint32_t rle_mask = 0U;
        uint32_t raw_mask = 0U;
        uint32_t entropy_raw_mask = 0U;

        uint64_t ppa_us = 0U;
        esp_err_t ret = ppa_rgb565_native_to_pair2_major(
            ppa_client, raw, raw_sample_2pair_block, ppa_config->rotation,
            ppa_config->mirror_x, ppa_config->mirror_y, &ppa_us);
        result->ppa_us += ppa_us;
        if (ret != ESP_OK) {
            bench_marker_release(&dma_marker);
            bench_marker_release(&encode_marker);
            return ret;
        }

#if BENCH_MEASURE_PHASE_TIMING
        const int64_t encode_start = esp_timer_get_time();
#endif
        bench_marker_set(&encode_marker);
        const bool encoded =
            encode_prle_frame_layout(raw_sample_2pair_block,
                                     BENCH_RAW_LAYOUT_PPA_ROW_LANES, stage,
                                     BENCH_STAGE_BYTES, sequence, &frame_len,
                                     &rle_mask, &raw_mask, &entropy_raw_mask,
                                     &loads);
        bench_marker_clear(&encode_marker);
#if BENCH_MEASURE_PHASE_TIMING
        result->encode_us +=
            (uint64_t)(esp_timer_get_time() - encode_start);
#endif
        if (!encoded || frame_len == 0U ||
            frame_len > BENCH_STAGE_BYTES ||
            frame_len > BENCH_PSRAM_RING_BYTES / 2U) {
            bench_marker_release(&dma_marker);
            bench_marker_release(&encode_marker);
            return ESP_ERR_INVALID_SIZE;
        }

        if (slot >= slot_count) {
            slot = 0U;
            result->wraps++;
        }
        const uint32_t write_offset = slot * frame_len;
#if BENCH_MEASURE_PHASE_TIMING
        const int64_t dma_start = esp_timer_get_time();
#endif
        bench_marker_set(&dma_marker);
        ret = dma2d_copy_blocking(pool, tx_desc, rx_desc, transaction,
                                  done_sem, stage, psram_ring + write_offset,
                                  frame_len);
        bench_marker_clear(&dma_marker);
#if BENCH_MEASURE_PHASE_TIMING
        result->dma_us += (uint64_t)(esp_timer_get_time() - dma_start);
#endif
        if (ret != ESP_OK) {
            bench_marker_release(&dma_marker);
            bench_marker_release(&encode_marker);
            return ret;
        }

        slot_sequence[slot] = sequence;
        slot++;
        result->frames++;
        result->loads += loads;
        result->bytes_written += frame_len;
        result->last_rle_mask = rle_mask;
        result->last_raw_mask = raw_mask;
        result->last_entropy_raw_mask = entropy_raw_mask;
        sequence++;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    bench_marker_release(&dma_marker);
    bench_marker_release(&encode_marker);

    cache_msync_range(psram_ring, BENCH_PSRAM_RING_BYTES,
                      ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    result->checksum = checksum32(psram_ring, BENCH_PSRAM_RING_BYTES);
    result->verify_failed =
        verify_slots_decode_against_native(name, raw_input_blocks,
                                           raw_input_count, psram_ring,
                                           slot_sequence, frame_len,
                                           slot_count) ?
            0U :
            1U;
    return ESP_OK;
}

static esp_err_t run_1s_ppa_rgb565_pipeline_single_task(
    const char *name,
    dma2d_pool_handle_t pool,
    uint8_t *tx_desc,
    uint8_t *rx_desc,
    bench_dma2d_transaction_t *transaction,
    SemaphoreHandle_t dma_done_sem,
    ppa_client_handle_t ppa_client,
    bench_ppa_wait_ctx_t *ppa_wait_ctx,
    const bench_ppa_transpose_result_t *ppa_config,
    const uint8_t *raw_input_blocks,
    uint32_t raw_input_count,
    uint8_t *ppa_output0,
    uint8_t *ppa_output1,
    uint8_t *stage,
    uint8_t *psram_ring,
    uint32_t *slot_sequence,
    uint32_t slot_count,
    bench_result_t *result)
{
    if (raw_input_count == 0U || ppa_client == NULL || ppa_wait_ctx == NULL ||
        ppa_config == NULL || !ppa_config->valid || ppa_output0 == NULL ||
        ppa_output1 == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = name;
    memset(psram_ring, 0, BENCH_PSRAM_RING_BYTES);
    cache_msync_range(psram_ring, BENCH_PSRAM_RING_BYTES,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    memset(slot_sequence, 0, (size_t)slot_count * sizeof(slot_sequence[0]));

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("pipeline_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    }
    printf("run_1s_ppa_rgb565_pipeline_markers ppa_gpio=%d mask=0x%08"
           PRIx32 " cache_gpio=%d mask=0x%08" PRIx32
           " encode_gpio=%d mask=0x%08" PRIx32
           " dma_gpio=%d mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("pipeline_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    uint8_t *ppa_outputs[2] = {
        ppa_output0,
        ppa_output1,
    };
    uint32_t frame_len = 0U;
    uint32_t slot = 0U;
    uint32_t sequence = 1U;
    esp_err_t ret = ESP_OK;

    const int64_t total_start = esp_timer_get_time();
#if BENCH_MEASURE_PHASE_TIMING
    int64_t ppa_phase_start = esp_timer_get_time();
#endif
    ret = ppa_rgb565_submit_native_to_pair2_major(
        ppa_client, raw_input_blocks, ppa_outputs[0], ppa_config,
        ppa_wait_ctx, &markers);
#if BENCH_MEASURE_PHASE_TIMING
    result->ppa_us += (uint64_t)(esp_timer_get_time() - ppa_phase_start);
#endif
    if (ret != ESP_OK) {
        goto out;
    }
#if BENCH_MEASURE_PHASE_TIMING
    ppa_phase_start = esp_timer_get_time();
#endif
    ret = ppa_rgb565_wait_pair2_major(ppa_outputs[0], ppa_wait_ctx, &markers);
#if BENCH_MEASURE_PHASE_TIMING
    result->ppa_us += (uint64_t)(esp_timer_get_time() - ppa_phase_start);
#endif
    if (ret != ESP_OK) {
        goto out;
    }

    uint32_t current_buf = 0U;
    for (uint32_t frame_index = 0; frame_index < BENCH_TEST_FRAME_COUNT;
         frame_index++) {
        const bool has_next = frame_index + 1U < BENCH_TEST_FRAME_COUNT;
        const uint32_t next_buf = current_buf ^ 1U;
        if (has_next) {
            const uint8_t *next_raw =
                raw_input_blocks +
                ((frame_index + 1U) % raw_input_count) *
                    BENCH_DMA_BLOCK_BYTES;
#if BENCH_MEASURE_PHASE_TIMING
            ppa_phase_start = esp_timer_get_time();
#endif
            ret = ppa_rgb565_submit_native_to_pair2_major(
                ppa_client, next_raw, ppa_outputs[next_buf], ppa_config,
                ppa_wait_ctx, &markers);
#if BENCH_MEASURE_PHASE_TIMING
            result->ppa_us +=
                (uint64_t)(esp_timer_get_time() - ppa_phase_start);
#endif
            if (ret != ESP_OK) {
                goto out;
            }
        }

        uint64_t loads = 0U;
        uint32_t rle_mask = 0U;
        uint32_t raw_mask = 0U;
        uint32_t entropy_raw_mask = 0U;

#if BENCH_MEASURE_PHASE_TIMING
        const int64_t encode_start = esp_timer_get_time();
#endif
        bench_pipeline_marker_set(markers.encode_mask);
        const bool encoded =
            encode_prle_frame_layout(ppa_outputs[current_buf],
                                     BENCH_RAW_LAYOUT_PPA_ROW_LANES, stage,
                                     BENCH_STAGE_BYTES, sequence, &frame_len,
                                     &rle_mask, &raw_mask, &entropy_raw_mask,
                                     &loads);
        bench_pipeline_marker_clear(markers.encode_mask);
#if BENCH_MEASURE_PHASE_TIMING
        result->encode_us +=
            (uint64_t)(esp_timer_get_time() - encode_start);
#endif
        if (!encoded || frame_len == 0U ||
            frame_len > BENCH_STAGE_BYTES ||
            frame_len > BENCH_PSRAM_RING_BYTES / 2U) {
            ret = ESP_ERR_INVALID_SIZE;
            goto out;
        }

        if (slot >= slot_count) {
            slot = 0U;
            result->wraps++;
        }
        const uint32_t write_offset = slot * frame_len;
#if BENCH_MEASURE_PHASE_TIMING
        const int64_t dma_start = esp_timer_get_time();
#endif
        bench_pipeline_marker_set(markers.dma_mask);
        ret = dma2d_copy_blocking(pool, tx_desc, rx_desc, transaction,
                                  dma_done_sem, stage,
                                  psram_ring + write_offset, frame_len);
        bench_pipeline_marker_clear(markers.dma_mask);
#if BENCH_MEASURE_PHASE_TIMING
        result->dma_us += (uint64_t)(esp_timer_get_time() - dma_start);
#endif
        if (ret != ESP_OK) {
            goto out;
        }

        slot_sequence[slot] = sequence;
        slot++;
        result->frames++;
        result->loads += loads;
        result->bytes_written += frame_len;
        result->last_rle_mask = rle_mask;
        result->last_raw_mask = raw_mask;
        result->last_entropy_raw_mask = entropy_raw_mask;
        sequence++;

        if (has_next) {
#if BENCH_MEASURE_PHASE_TIMING
            ppa_phase_start = esp_timer_get_time();
#endif
            ret = ppa_rgb565_wait_pair2_major(ppa_outputs[next_buf],
                                              ppa_wait_ctx, &markers);
#if BENCH_MEASURE_PHASE_TIMING
            result->ppa_us +=
                (uint64_t)(esp_timer_get_time() - ppa_phase_start);
#endif
            if (ret != ESP_OK) {
                goto out;
            }
            current_buf = next_buf;
        }
    }

    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    cache_msync_range_marked(psram_ring, BENCH_PSRAM_RING_BYTES,
                             ESP_CACHE_MSYNC_FLAG_DIR_M2C, &markers);
    result->checksum = checksum32(psram_ring, BENCH_PSRAM_RING_BYTES);
    result->verify_failed =
        verify_slots_decode_against_native(name, raw_input_blocks,
                                           raw_input_count, psram_ring,
                                           slot_sequence, frame_len,
                                           slot_count) ? 0U : 1U;

out:
    bench_pipeline_markers_release(&markers);
    return ret;
}

static esp_err_t run_1s_ppa_rgb565_only(
    const char *name,
    ppa_client_handle_t ppa_client,
    bench_ppa_wait_ctx_t *ppa_wait_ctx,
    const bench_ppa_transpose_result_t *ppa_config,
    const uint8_t *raw_input_blocks,
    uint32_t raw_input_count,
    uint8_t *ppa_output0,
    uint8_t *ppa_output1,
    bench_result_t *result)
{
    if (raw_input_count == 0U || ppa_client == NULL || ppa_wait_ctx == NULL ||
        ppa_config == NULL || !ppa_config->valid || ppa_output0 == NULL ||
        ppa_output1 == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = name;

    bench_pipeline_markers_t markers = {0};
    esp_err_t marker_ret = bench_pipeline_markers_init(&markers);
    if (marker_ret != ESP_OK) {
        printf("ppa_only_marker_init_failed err=0x%x\n",
               (unsigned)marker_ret);
    }
    printf("run_1s_ppa_rgb565_only_markers ppa_gpio=%d mask=0x%08"
           PRIx32 " cache_gpio=%d mask=0x%08" PRIx32
           " encode_gpio=%d mask=0x%08" PRIx32
           " dma_gpio=%d mask=0x%08" PRIx32 "\n",
           BENCH_PPA_MARKER_GPIO, markers.ppa_mask,
           BENCH_CACHE_MARKER_GPIO, markers.cache_mask,
           BENCH_WORKER0_ENCODE_GPIO, markers.encode_mask,
           BENCH_WORKER0_DMA_GPIO, markers.dma_mask);
    printf("pipeline_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5\n");
    bench_pipeline_markers_selftest(&markers);

    uint8_t *ppa_outputs[2] = {
        ppa_output0,
        ppa_output1,
    };
    const uint8_t *last_raw = raw_input_blocks;
    uint8_t *last_output = ppa_outputs[0];
    esp_err_t ret = ESP_OK;

    while (xSemaphoreTake(ppa_wait_ctx->done_sem, 0) == pdTRUE) {
    }

    const int64_t total_start = esp_timer_get_time();
    const int64_t ppa_start = total_start;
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
            if (pending_count == 0U) {
                bench_pipeline_marker_set(markers.ppa_mask);
            }
            ret = ppa_rgb565_submit_native_to_pair2_major(
                ppa_client, raw, out, ppa_config, ppa_wait_ctx, NULL);
            if (ret != ESP_OK) {
                if (pending_count == 0U) {
                    bench_pipeline_marker_clear(markers.ppa_mask);
                }
                goto out;
            }
            pending_raw[pending_tail] = raw;
            pending_output[pending_tail] = out;
            pending_count++;
            submitted++;
        }

        ret = ppa_rgb565_wait_pair2_major(pending_output[pending_head],
                                          ppa_wait_ctx, NULL);
        if (ret != ESP_OK) {
            bench_pipeline_marker_clear(markers.ppa_mask);
            goto out;
        }

        last_raw = pending_raw[pending_head];
        last_output = pending_output[pending_head];
        pending_head = (pending_head + 1U) % BENCH_PPA_QUEUE_DEPTH;
        pending_count--;
        if (pending_count == 0U) {
            bench_pipeline_marker_clear(markers.ppa_mask);
        }

        result->frames++;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
        completed++;
    }
    result->ppa_us = (uint64_t)(esp_timer_get_time() - ppa_start);
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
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
        printf("ppa_only_verify_failed bad_pair2=%" PRIu32
               " bad_group=%" PRIu32 " actual=0x%04x expected=0x%04x\n",
               bad_pair2, bad_group, actual, expected);
    }

out:
    bench_pipeline_markers_release(&markers);
    return ret;
}

static void dual_worker_main(void *arg)
{
    dual_worker_ctx_t *ctx = (dual_worker_ctx_t *)arg;
    bench_result_t *result = ctx->result;
    bench_worker_markers_t markers = {0};
    uint32_t slot = 0U;
    uint32_t frame_len = 0U;
    uint32_t sequence = ctx->first_sequence;

    memset(result, 0, sizeof(*result));
    result->name = ctx->name;
    memset(ctx->slot_sequence, 0,
           (size_t)ctx->slot_count * sizeof(ctx->slot_sequence[0]));

    esp_err_t marker_ret =
        bench_worker_markers_init(bench_worker_encode_gpio(ctx->worker),
                                  bench_worker_dma_gpio(ctx->worker),
                                  &markers);
    if (marker_ret != ESP_OK) {
        printf("dual_marker_init_failed worker=%" PRIu32
               " encode_gpio=%d dma_gpio=%d err=0x%x\n",
               ctx->worker, bench_worker_encode_gpio(ctx->worker),
               bench_worker_dma_gpio(ctx->worker), (unsigned)marker_ret);
    } else {
        printf("dual_markers worker=%" PRIu32 " core=%" PRIu32
               " encode_gpio=%d encode_mask=0x%08" PRIx32
               " dma_gpio=%d dma_mask=0x%08" PRIx32 "\n",
               ctx->worker, ctx->core, bench_worker_encode_gpio(ctx->worker),
               markers.encode_mask, bench_worker_dma_gpio(ctx->worker),
               markers.dma_mask);
    }

    if (xSemaphoreTake(ctx->start_sem, portMAX_DELAY) != pdTRUE) {
        ctx->status = ESP_FAIL;
        bench_worker_markers_release(&markers);
        xSemaphoreGive(ctx->worker_done_sem);
        vTaskDelete(NULL);
        return;
    }

    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame_index = 0; frame_index < ctx->frame_count;
         frame_index++) {
        uint64_t loads = 0U;
        uint32_t rle_mask = 0U;
        uint32_t raw_mask = 0U;
        uint32_t entropy_raw_mask = 0U;

#if BENCH_MEASURE_PHASE_TIMING
        const int64_t encode_start = esp_timer_get_time();
#endif
        bench_worker_encode_set(&markers);
        const bool encoded =
            encode_prle_frame_layout(ctx->raw, ctx->raw_layout, ctx->stage,
                                     BENCH_STAGE_BYTES, sequence, &frame_len,
                                     &rle_mask, &raw_mask, &entropy_raw_mask,
                                     &loads);
        bench_worker_encode_clear(&markers);
#if BENCH_MEASURE_PHASE_TIMING
        result->encode_us +=
            (uint64_t)(esp_timer_get_time() - encode_start);
#endif
        if (!encoded || frame_len == 0U || frame_len > BENCH_STAGE_BYTES ||
            frame_len > ctx->psram_bytes / 2U) {
            ctx->status = ESP_ERR_INVALID_SIZE;
            break;
        }

        if (slot >= ctx->slot_count) {
            slot = 0U;
            result->wraps++;
        }
        const uint32_t write_offset = slot * frame_len;

#if BENCH_MEASURE_PHASE_TIMING
        const int64_t dma_start = esp_timer_get_time();
#endif
        bench_worker_dma_set(&markers);
        esp_err_t ret =
            dma2d_copy_blocking(ctx->pool, ctx->tx_desc, ctx->rx_desc,
                                ctx->transaction, ctx->dma_done_sem,
                                ctx->stage, ctx->psram_base + write_offset,
                                frame_len);
        bench_worker_dma_clear(&markers);
#if BENCH_MEASURE_PHASE_TIMING
        result->dma_us += (uint64_t)(esp_timer_get_time() - dma_start);
#endif
        if (ret != ESP_OK) {
            ctx->status = ret;
            break;
        }

        ctx->slot_sequence[slot] = sequence;
        slot++;
        result->frames++;
        result->loads += loads;
        result->bytes_written += frame_len;
        result->last_rle_mask = rle_mask;
        result->last_raw_mask = raw_mask;
        result->last_entropy_raw_mask = entropy_raw_mask;
        sequence++;
    }

    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    bench_worker_markers_release(&markers);
    xSemaphoreGive(ctx->worker_done_sem);
    vTaskDelete(NULL);
}

static esp_err_t run_1s_dual_worker(
    const char *name,
    dma2d_pool_handle_t pool,
    uint8_t *tx_desc0,
    uint8_t *rx_desc0,
    bench_dma2d_transaction_t *transaction0,
    SemaphoreHandle_t dma_done_sem0,
    uint8_t *tx_desc1,
    uint8_t *rx_desc1,
    bench_dma2d_transaction_t *transaction1,
    SemaphoreHandle_t dma_done_sem1,
    const uint8_t *raw,
    bench_raw_layout_t raw_layout,
    uint8_t *stage0,
    uint8_t *stage1,
    uint8_t *verify_stage,
    uint8_t *psram_ring,
    uint32_t frame_len,
    bench_result_t results[2],
    uint64_t *total_us,
    uint32_t *verify_failed)
{
    const uint32_t half_ring_bytes = BENCH_PSRAM_RING_BYTES / 2U;
    const uint32_t slot_count = half_ring_bytes / frame_len;
    const uint32_t worker0_frames = (BENCH_TEST_FRAME_COUNT + 1U) / 2U;
    const uint32_t worker1_frames = BENCH_TEST_FRAME_COUNT - worker0_frames;
    uint32_t *slot_sequence0 =
        heap_caps_calloc(slot_count, sizeof(uint32_t),
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint32_t *slot_sequence1 =
        heap_caps_calloc(slot_count, sizeof(uint32_t),
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    SemaphoreHandle_t start_sem = xSemaphoreCreateCounting(2, 0);
    SemaphoreHandle_t worker_done_sem = xSemaphoreCreateCounting(2, 0);

    *total_us = 0U;
    *verify_failed = 1U;
    memset(results, 0, sizeof(results[0]) * 2U);
    memset(psram_ring, 0, BENCH_PSRAM_RING_BYTES);
    cache_msync_range(psram_ring, BENCH_PSRAM_RING_BYTES,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    if (slot_sequence0 == NULL || slot_sequence1 == NULL ||
        start_sem == NULL || worker_done_sem == NULL) {
        if (slot_sequence0 != NULL) {
            heap_caps_free(slot_sequence0);
        }
        if (slot_sequence1 != NULL) {
            heap_caps_free(slot_sequence1);
        }
        if (start_sem != NULL) {
            vSemaphoreDelete(start_sem);
        }
        if (worker_done_sem != NULL) {
            vSemaphoreDelete(worker_done_sem);
        }
        return ESP_ERR_NO_MEM;
    }

    dual_worker_ctx_t ctx[2] = {
        {
            .name = "dual_w0",
            .pool = pool,
            .tx_desc = tx_desc0,
            .rx_desc = rx_desc0,
            .transaction = transaction0,
            .dma_done_sem = dma_done_sem0,
            .start_sem = start_sem,
            .worker_done_sem = worker_done_sem,
            .raw = raw,
            .raw_layout = raw_layout,
            .stage = stage0,
            .psram_base = psram_ring,
            .psram_bytes = half_ring_bytes,
            .slot_sequence = slot_sequence0,
            .slot_count = slot_count,
            .first_sequence = 1U,
            .frame_count = worker0_frames,
            .worker = 0U,
            .core = 0U,
            .result = &results[0],
            .status = ESP_OK,
        },
        {
            .name = "dual_w1",
            .pool = pool,
            .tx_desc = tx_desc1,
            .rx_desc = rx_desc1,
            .transaction = transaction1,
            .dma_done_sem = dma_done_sem1,
            .start_sem = start_sem,
            .worker_done_sem = worker_done_sem,
            .raw = raw,
            .raw_layout = raw_layout,
            .stage = stage1,
            .psram_base = psram_ring + half_ring_bytes,
            .psram_bytes = half_ring_bytes,
            .slot_sequence = slot_sequence1,
            .slot_count = slot_count,
            .first_sequence = worker0_frames + 1U,
            .frame_count = worker1_frames,
            .worker = 1U,
            .core = 1U,
            .result = &results[1],
            .status = ESP_OK,
        },
    };

    dma2d_prepare_copy_transaction(transaction0, dma_done_sem0);
    dma2d_prepare_copy_transaction(transaction1, dma_done_sem1);

    BaseType_t ok0 = xTaskCreatePinnedToCore(
        dual_worker_main, "la_1s_w0", 4096, &ctx[0], 20, NULL, 0);
    BaseType_t ok1 = xTaskCreatePinnedToCore(
        dual_worker_main, "la_1s_w1", 4096, &ctx[1], 20, NULL, 1);
    if (ok0 != pdPASS || ok1 != pdPASS) {
        heap_caps_free(slot_sequence1);
        heap_caps_free(slot_sequence0);
        vSemaphoreDelete(worker_done_sem);
        vSemaphoreDelete(start_sem);
        return ESP_ERR_NO_MEM;
    }

    const int64_t start = esp_timer_get_time();
    xSemaphoreGive(start_sem);
    xSemaphoreGive(start_sem);
    if (xSemaphoreTake(worker_done_sem, portMAX_DELAY) != pdTRUE ||
        xSemaphoreTake(worker_done_sem, portMAX_DELAY) != pdTRUE) {
        heap_caps_free(slot_sequence1);
        heap_caps_free(slot_sequence0);
        vSemaphoreDelete(worker_done_sem);
        vSemaphoreDelete(start_sem);
        return ESP_FAIL;
    }
    *total_us = (uint64_t)(esp_timer_get_time() - start);

    cache_msync_range(psram_ring, BENCH_PSRAM_RING_BYTES,
                      ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    results[0].checksum = checksum32(psram_ring, half_ring_bytes);
    results[1].checksum = checksum32(psram_ring + half_ring_bytes,
                                     half_ring_bytes);
    const bool verify0 = verify_slots(name, raw, raw_layout, verify_stage,
                                      psram_ring,
                                      slot_sequence0, frame_len, slot_count);
    const bool verify1 =
        verify_slots(name, raw, raw_layout, verify_stage,
                     psram_ring + half_ring_bytes,
                     slot_sequence1, frame_len, slot_count);
    results[0].verify_failed = verify0 ? 0U : 1U;
    results[1].verify_failed = verify1 ? 0U : 1U;
    *verify_failed = (verify0 && verify1 &&
                      ctx[0].status == ESP_OK && ctx[1].status == ESP_OK) ?
                         0U :
                         1U;

    esp_err_t ret = ctx[0].status != ESP_OK ? ctx[0].status : ctx[1].status;
    heap_caps_free(slot_sequence1);
    heap_caps_free(slot_sequence0);
    vSemaphoreDelete(worker_done_sem);
    vSemaphoreDelete(start_sem);
    return ret;
}

static void print_result(const bench_result_t *r)
{
    const double mib = (double)r->bytes_written / (1024.0 * 1024.0);
    const double total_s = (double)r->total_us / 1000000.0;
    const double mib_s = total_s > 0.0 ? mib / total_s : 0.0;

    printf("result name=%s duration_us=%u ring_bytes=%u frames=%" PRIu32
           " wraps=%" PRIu32 " bytes=%" PRIu64 " loads=%" PRIu64
           " total_us=%" PRIu64 " ppa_us=%" PRIu64
           " encode_us=%" PRIu64
           " dma_us=%" PRIu64 " total_mib_s=%.3f"
           " last_rle_mask=0x%02" PRIx32 " last_raw_mask=0x%02" PRIx32
           " entropy_raw_mask=0x%02" PRIx32
           " checksum=0x%08" PRIx32 " verify=%s\n",
           r->name, (unsigned)BENCH_TEST_DURATION_US, BENCH_PSRAM_RING_BYTES,
           r->frames, r->wraps, r->bytes_written, r->loads, r->total_us,
           r->ppa_us, r->encode_us, r->dma_us, mib_s, r->last_rle_mask,
           r->last_raw_mask, r->last_entropy_raw_mask, r->checksum,
           r->verify_failed ? "fail" : "ok");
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
    SemaphoreHandle_t ppa_done_sem =
        xSemaphoreCreateCounting(BENCH_PPA_QUEUE_DEPTH, 0);

    printf("la_encoder_p4_rgb565_ppa_only duration_us=%u frame_count=%u"
           " block_bytes=%u raw_blocks=%u input_blocks=%u"
           " output_blocks=%u/%u groups=%u words_per_pair=%u"
           " rgb565_groups_per_row=%u ppa_out=%ux%u row_lanes=%u"
           " row_words=%u ppa_queue_depth=%u"
           " speed_opt=1 phase_timing=%u input=%s seed=0x%08x"
           " token_mixed=%u\n",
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

    if (raw_sample_blocks == NULL || ppa_done_sem == NULL) {
        printf("alloc_failed raw_blocks=%p ppa_sem=%p\n",
               raw_sample_blocks, ppa_done_sem);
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
        .on_trans_done = ppa_done_callback,
    };
    ret = ppa_client_register_event_callbacks(ppa_client, &ppa_callbacks);
    if (ret != ESP_OK) {
        printf("ppa_callback_register_failed err=0x%x\n", (unsigned)ret);
        return;
    }
    bench_ppa_wait_ctx_t ppa_wait_ctx = {
        .done_sem = ppa_done_sem,
    };

    bench_result_t ppa_result_stats;
    ret = run_1s_ppa_rgb565_only(
        "ppa_rgb565_only", ppa_client, &ppa_wait_ctx, &ppa_result,
        raw_input_blocks, BENCH_PPA_INPUT_BLOCK_COUNT, raw_sample_2pair_block0,
        raw_sample_2pair_block1, &ppa_result_stats);
    printf("run_done name=ppa_rgb565_only err=0x%x\n", (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&ppa_result_stats);
    }

    printf("complete=%s verify=%" PRIu32
           " sink=0x%016" PRIx64 "\n",
           (ret == ESP_OK && ppa_result_stats.verify_failed == 0U) ? "ok" :
                                                                      "fail",
           ppa_result_stats.verify_failed, s_sink);

    (void)ppa_unregister_client(ppa_client);
    vSemaphoreDelete(ppa_done_sem);
    heap_caps_free(raw_sample_blocks);
}
