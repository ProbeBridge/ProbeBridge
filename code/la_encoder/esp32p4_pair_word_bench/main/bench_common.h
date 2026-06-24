#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/dedic_gpio.h"
#include "driver/ppa.h"
#include "esp_err.h"
#include "esp_private/dma2d.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hal/dma2d_types.h"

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

extern volatile uint64_t s_sink;

void board_power_init(void);
void fill_repacked_counter16(uint8_t *raw, uint32_t sample_base);
void fill_repacked_random16(uint8_t *raw, uint32_t seed);
uint32_t checksum32(const uint8_t *data, uint32_t len);
void print_result(const bench_result_t *r);
const char *ppa_rotation_name(ppa_srm_rotation_angle_t rotation);

esp_err_t bench_pipeline_markers_init(bench_pipeline_markers_t *markers);
void bench_pipeline_marker_set(uint32_t mask);
void bench_pipeline_marker_clear(uint32_t mask);
void bench_pipeline_markers_release(bench_pipeline_markers_t *markers);
void bench_pipeline_markers_selftest(
    const bench_pipeline_markers_t *markers);

bool verify_pair2_major_rgb565_layout(const uint8_t *raw,
                                      const uint8_t *pair2_major,
                                      uint32_t *bad_pair2,
                                      uint32_t *bad_group,
                                      uint16_t *actual,
                                      uint16_t *expected);

esp_err_t ppa_rgb565_submit_native_to_pair2_major(
    ppa_client_handle_t client,
    const uint8_t *raw,
    uint8_t *pair2_major,
    const bench_ppa_transpose_result_t *ppa_config,
    bench_ppa_wait_ctx_t *wait_ctx,
    const bench_pipeline_markers_t *markers);

esp_err_t ppa_rgb565_submit_native_to_pair2_major_user_data(
    ppa_client_handle_t client,
    const uint8_t *raw,
    uint8_t *pair2_major,
    const bench_ppa_transpose_result_t *ppa_config,
    void *user_data,
    const bench_pipeline_markers_t *markers);

esp_err_t ppa_rgb565_wait_pair2_major(
    uint8_t *pair2_major,
    bench_ppa_wait_ctx_t *wait_ctx,
    const bench_pipeline_markers_t *markers);

esp_err_t ppa_rgb565_probe_native_to_pair2_major(
    const uint8_t *raw,
    uint8_t *pair2_major,
    bench_ppa_transpose_result_t *selected);

bool ppa_done_callback(ppa_client_handle_t ppa_client,
                       ppa_event_data_t *event_data,
                       void *user_data);
