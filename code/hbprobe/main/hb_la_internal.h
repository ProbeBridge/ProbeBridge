#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hbprobe_usb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HB_LA_VERSION 1U
#define HB_LA_CHANNEL_COUNT 16U
#define HB_LA_PAIR_COUNT (HB_LA_CHANNEL_COUNT / 2U)
#define HB_LA_DEFAULT_SAMPLE_RATE_HZ (10U * 1000U * 1000U)
#define HB_LA_DEFAULT_CHANNEL_MASK 0x0000FFFFU
#define HB_LA_RAW_BLOCK_BYTES 32256U
#define HB_LA_RAW_BLOCK_COUNT 5U
#define HB_LA_RAW_BLOCK_MIN_COUNT 2U
#define HB_LA_CACHE_LINE_BYTES 64U
#define HB_LA_FRAME_HEADER_BYTES 48U
#define HB_LA_CHANNEL_HEADER_BYTES 12U
#define HB_LA_WORD_RLE_UNIT_BYTES 8U
#define HB_LA_WORD_RLE_MAX_VARINT_BYTES 5U
#define HB_LA_PRLE_PAIR_FRAME_MAGIC 0x3150525AU
#define HB_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT 0x00000002U
#define HB_LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S 0x00000004U
#define HB_LA_PRLE_BENCH_MAGIC 0x4C415052U
#define HB_LA_PRLE_CHANNEL_MAP_MAGIC 0x504D414CU
#define HB_LA_PRLE_PSRAM_BLOCK_MAGIC 0x424C5250U
#define HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES 64U
#define HB_LA_PRLE_PSRAM_BLOCK_BYTES 65024U
#define HB_LA_PRLE_PSRAM_BLOCK_PAYLOAD_BYTES \
    (HB_LA_PRLE_PSRAM_BLOCK_BYTES - HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES)
#define HB_LA_PRLE_PAIR_RAW_FRAME_BYTES \
    (HB_LA_FRAME_HEADER_BYTES + \
     (HB_LA_PAIR_COUNT * \
      (HB_LA_CHANNEL_HEADER_BYTES + (HB_LA_RAW_BLOCK_BYTES / HB_LA_PAIR_COUNT))))
#define HB_LA_PRLE_STAGE_BYTES \
    (HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + HB_LA_PRLE_PAIR_RAW_FRAME_BYTES)
#define HB_LA_PRLE_DEFAULT_PSRAM_BYTES (4U * 1024U * 1024U)
#define HB_LA_PRLE_WORKER_COUNT 2U
#define HB_LA_PRLE_WORKER_PRIORITY 13U
#define HB_LA_PRLE_STOP_TASK_PRIORITY 15U
#define HB_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK 2U
#define HB_LA_PRLE_BENCH_MODE_PARLIO_RLE_PSRAM 7U
#define HB_LA_PRLE_ENTROPY_SAMPLE_WORDS 64U
#define HB_LA_PRLE_ENTROPY_RAW_RATIO_NUM 3U
#define HB_LA_PRLE_ENTROPY_RAW_RATIO_DEN 4U
#define HB_LA_PRLE_DIRECT_WARMUP_RINGS 2ULL
#define HB_LA_PRLE_FULL_STOP_REASON_NONE 0U
#define HB_LA_PRLE_FULL_STOP_REASON_PSRAM_LOW_FREE 1U
#define HB_LA_PRLE_FULL_STOP_REASON_RAW_RING_PRESSURE 2U
#define HB_LA_PRLE_FULL_STOP_REASON_PSRAM_NO_FREE 3U
#define HB_LA_RX_CLOCK_INTERNAL 0U
#define HB_LA_RX_CLOCK_EXTERNAL 1U
#define HB_LA_RX_SAMPLE_EDGE_NEG 0U
#define HB_LA_RX_SAMPLE_EDGE_POS 1U
#ifndef HB_LA_PINMAP_WINDOWS
#define HB_LA_PINMAP_WINDOWS 0
#endif
#if HB_LA_PINMAP_WINDOWS
#define HB_LA_DEFAULT_RX_CLOCK_MODE HB_LA_RX_CLOCK_EXTERNAL
#define HB_LA_DEFAULT_RX_CLK_IN_GPIO 47
#else
#define HB_LA_DEFAULT_RX_CLOCK_MODE HB_LA_RX_CLOCK_INTERNAL
#define HB_LA_DEFAULT_RX_CLK_IN_GPIO 16
#endif

typedef enum {
    HB_LA_ENCODING_RAW = 0,
    HB_LA_ENCODING_RLE = 1,
    HB_LA_ENCODING_WORD_RLE = 2,
} hb_la_encoding_t;

typedef struct {
    uint32_t sample_rate_hz;
    uint32_t requested_active_channels;
    uint32_t active_channels;
    uint32_t psram_bytes;
    uint32_t direct_payload_bytes;
    uint64_t target_bytes;
    uint32_t requested_pair_raw_mask;
    uint32_t raw_pair_mask;
    uint32_t requested_enabled_mask;
    uint32_t requested_raw_mask;
    uint32_t resolved_enabled_mask;
    uint32_t resolved_raw_mask;
    uint32_t valid_logical_mask;
    uint32_t padding_logical_mask;
    uint32_t map_version;
    uint32_t map_error;
    uint32_t rx_clock_mode;
    uint32_t rx_clk_gpio;
    uint32_t rx_sample_edge;
    bool physical_config_valid;
    bool force_group_raw;
    bool profile_enabled;
    uint8_t logical_to_physical[HB_LA_CHANNEL_COUNT];
    uint8_t physical_to_logical[HB_LA_CHANNEL_COUNT];
} hb_la_config_t;

typedef struct {
    uint32_t idx;
    uint32_t sequence;
    const uint8_t *data;
    uint32_t len;
} hb_la_raw_work_item_t;

typedef struct {
    uint64_t bytes_observed;
    uint32_t partial_callback_count;
    uint32_t partial_min_bytes;
    uint32_t partial_max_bytes;
    uint64_t partial_total_bytes;
    uint32_t raw_overflow;
    uint32_t direct_completed_blocks;
    uint32_t direct_overwrite_risk_count;
    uint32_t direct_edata_out_of_range_count;
    uint32_t direct_origin_valid;
    uint32_t direct_origin_offset;
    uint32_t direct_last_submit_offset;
    uint32_t direct_payload_bytes;
    uint32_t direct_block_count;
    uint32_t raw_queue_high_watermark;
    uint32_t full_stop_reason;
    uint32_t full_stop_threshold_blocks;
    uint32_t full_stop_pending_blocks;
    bool stop_requested;
} hb_la_input_stats_t;

void hb_la_put_u16(uint8_t *dst, uint16_t value);
void hb_la_put_u32(uint8_t *dst, uint32_t value);
void hb_la_put_u64(uint8_t *dst, uint64_t value);
uint32_t hb_la_cache_sync_len(uint32_t len);
uint32_t hb_la_rate_u32(uint64_t bytes, uint64_t elapsed_us);

esp_err_t hb_la_input_init(void);
esp_err_t hb_la_input_start(const hb_la_config_t *config);
esp_err_t hb_la_input_debug_start(const hb_la_config_t *config,
                                  uint32_t target_bytes);
esp_err_t hb_la_input_submit_debug_start(const hb_la_config_t *config,
                                         uint32_t target_blocks,
                                         uint32_t bytes_per_block);
void hb_la_input_set_stop_notify_task(TaskHandle_t task);
void hb_la_input_stop(void);
void hb_la_input_release(void);
void hb_la_input_get_stats(hb_la_input_stats_t *stats);
bool hb_la_input_stop_requested(void);
void hb_la_input_get_debug_capture_info(hbprobe_la_debug_capture_info_t *info);
uint32_t hb_la_input_read_debug_capture(uint32_t offset, uint8_t *dst,
                                        uint32_t len);
void hb_la_input_get_submit_debug_info(hbprobe_la_submit_debug_info_t *info);
uint32_t hb_la_input_read_submit_debug_capture(uint32_t offset, uint8_t *dst,
                                               uint32_t len);

esp_err_t hb_la_parlio_raw_debug_config(uint32_t selector, uint32_t value);
esp_err_t hb_la_parlio_raw_debug_start(uint32_t sample_rate_hz);
void hb_la_parlio_raw_debug_stop(void);
void hb_la_parlio_raw_debug_get_info(hbprobe_la_parlio_raw_debug_info_t *info);
uint32_t hb_la_parlio_raw_debug_read(uint32_t offset, uint8_t *dst,
                                     uint32_t len);

esp_err_t hb_la_bs_verify_config(uint32_t selector, uint32_t value);
esp_err_t hb_la_bs_verify_start(uint32_t sample_rate_hz);
void hb_la_bs_verify_stop(void);
void hb_la_bs_verify_get_info(hbprobe_la_bs_verify_info_t *info);
uint32_t hb_la_bs_verify_read(uint32_t offset, uint8_t *dst, uint32_t len);

esp_err_t hb_la_bss_standalone_debug_config(uint32_t selector,
                                            uint32_t value);
esp_err_t hb_la_bss_standalone_debug_start(uint32_t sample_rate_hz);
void hb_la_bss_standalone_debug_stop(void);
void hb_la_bss_standalone_debug_get_info(
    hbprobe_la_bs_standalone_debug_info_t *info);
uint32_t hb_la_bss_standalone_debug_read(uint32_t offset, uint8_t *dst,
                                         uint32_t len);

esp_err_t hb_la_encoder_init(void);
esp_err_t hb_la_encoder_config(const hb_la_config_t *config);
esp_err_t hb_la_encoder_start(const hb_la_config_t *config);
void hb_la_encoder_stop(uint32_t timeout_ms);
void hb_la_encoder_release_capture(void);
bool hb_la_encoder_submit_block_from_isr(const hb_la_raw_work_item_t *item,
                                         BaseType_t *hp_task_woken);
bool hb_la_encoder_submit_block(const hb_la_raw_work_item_t *item,
                                uint32_t timeout_ms);
uint32_t hb_la_encoder_completed_blocks(void);
bool hb_la_encoder_stop_requested(void);
uint32_t hb_la_encoder_psram_free_blocks(void);
void hb_la_encoder_get_info(hbprobe_la_prle_bench_info_t *info,
                            const hb_la_input_stats_t *input_stats);
uint32_t hb_la_encoder_read_psram(uint32_t offset, uint8_t *dst, uint32_t len);
void hb_la_encoder_note_capture_done(uint64_t elapsed_us);
esp_err_t hb_la_encoder_usb_stream_start(uint32_t ep_count);
void hb_la_encoder_usb_stream_stop(void);
void hb_la_encoder_usb_stream_reset(void);
bool hb_la_encoder_usb_in_complete(uint8_t ep_addr, uint32_t xferred_bytes);

#ifdef __cplusplus
}
#endif
