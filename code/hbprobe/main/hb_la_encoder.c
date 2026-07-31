#include "hb_la_internal.h"
#include "hbprobe_usb_stream_owner.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/dma2d.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/dma2d_types.h"
#include "tusb.h"
#include "device/usbd_pvt.h"
#include "soc/dma2d_channel.h"

static const char *TAG = "hb_la_encoder";

#define HB_LA_PSRAM_BLOCK_FLAG_FINAL 0x00000001U
#define HB_LA_PSRAM_BLOCK_FLAG_STOP  0x00000002U
#define HB_LA_PSRAM_BLOCK_FLAG_WRAP  0x00000004U

typedef enum {
    HB_LA_PSRAM_BLOCK_FREE = 0,
    HB_LA_PSRAM_BLOCK_FILLING = 1,
    HB_LA_PSRAM_BLOCK_READY = 2,
    HB_LA_PSRAM_BLOCK_IN_FLIGHT = 3,
} hb_la_psram_block_state_t;

typedef struct {
    SemaphoreHandle_t done_sem;
} hb_la_dma2d_wait_ctx_t;

typedef struct {
    intptr_t tx_desc_base_addr;
    intptr_t rx_desc_base_addr;
    dma2d_transfer_ability_t ability;
    hb_la_dma2d_wait_ctx_t *wait_ctx;
} hb_la_dma2d_m2m_config_t;

typedef struct hb_la_dma2d_transaction {
    hb_la_dma2d_m2m_config_t config;
    dma2d_trans_config_t transaction;
    uint8_t transaction_placeholder[];
} hb_la_dma2d_transaction_t;

typedef struct {
    uint32_t entropy_raw_mask;
    uint32_t user_raw_mask;
    uint32_t entropy_precheck_count;
    uint32_t entropy_precheck_raw_forced_count;
    uint32_t entropy_precheck_rle_allowed_count;
    uint32_t entropy_precheck_us;
    uint32_t profile_pair_rle_emit_count;
    uint64_t profile_pair_rle_emit_total_us;
    uint32_t profile_pair_rle_emit_max_us;
    uint32_t profile_pair_rle_abort_count;
    uint32_t profile_pair_raw_emit_count;
    uint64_t profile_pair_raw_emit_total_us;
    uint32_t profile_pair_raw_emit_max_us;
    uint32_t profile_pair_raw_entropy_count;
    uint32_t profile_group_raw_fast_count;
} hb_la_encode_profile_t;

static hb_la_config_t s_config = {
    .sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ,
    .requested_active_channels = HB_LA_CHANNEL_COUNT,
    .active_channels = HB_LA_CHANNEL_COUNT,
    .psram_bytes = HB_LA_PRLE_DEFAULT_PSRAM_BYTES,
    .target_bytes = 0ULL,
    .requested_pair_raw_mask = 0U,
    .raw_pair_mask = 0U,
    .requested_enabled_mask = HB_LA_DEFAULT_CHANNEL_MASK,
    .requested_raw_mask = 0U,
    .force_group_raw = false,
    .profile_enabled = false,
};
static QueueHandle_t s_worker_q[HB_LA_PRLE_WORKER_COUNT];
static TaskHandle_t s_worker_task[HB_LA_PRLE_WORKER_COUNT];
static uint8_t *s_worker_stage[HB_LA_PRLE_WORKER_COUNT];
static uint8_t *s_dma2d_tx_desc[HB_LA_PRLE_WORKER_COUNT];
static uint8_t *s_dma2d_rx_desc[HB_LA_PRLE_WORKER_COUNT];
static hb_la_dma2d_transaction_t *s_dma2d_transaction[HB_LA_PRLE_WORKER_COUNT];
static hb_la_dma2d_wait_ctx_t s_dma2d_wait_ctx[HB_LA_PRLE_WORKER_COUNT];
static SemaphoreHandle_t s_dma2d_done_sem[HB_LA_PRLE_WORKER_COUNT];
static dma2d_pool_handle_t s_dma2d_pool;
static SemaphoreHandle_t s_state_lock;
static uint8_t *s_psram;
static uint32_t s_psram_bytes;
static uint32_t s_psram_block_count;
static uint32_t s_psram_write_index;
static uint8_t *s_psram_block_state;
static uint64_t *s_psram_block_sequence;
static uint32_t *s_psram_block_xfer_len;
static uint32_t s_worker_block_start[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_block_count[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_write_index[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_open_block[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_payload_offset[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_frame_count[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_block_flags[HB_LA_PRLE_WORKER_COUNT];
static bool s_worker_block_open[HB_LA_PRLE_WORKER_COUNT];
static volatile bool s_active;
static volatile bool s_worker_stop;
static volatile bool s_stop_requested;
static volatile uint32_t s_raw_released_blocks;
static volatile uint32_t s_completed_blocks;
static uint32_t s_workers_active;
static uint64_t s_start_us;
static uint64_t s_capture_elapsed_us;
static uint32_t s_last_error;
static uint32_t s_last_rle_mask;
static uint32_t s_last_raw_mask;
static uint32_t s_last_frame_bytes;
static uint32_t s_min_frame_bytes;
static uint32_t s_max_frame_bytes;
static uint64_t s_frame_bytes_total;
static uint32_t s_frame_count;
static uint32_t s_rle_frame_count;
static uint32_t s_raw_frame_count;
static uint32_t s_encode_overflow;
static uint32_t s_psram_overflow;
static uint64_t s_raw_bytes_encoded;
static uint64_t s_bytes_written;
static uint64_t s_encode_total_us;
static uint32_t s_encode_max_us;
static uint64_t s_total_total_us;
static uint32_t s_total_max_us;
static uint64_t s_psram_total_us;
static uint32_t s_psram_max_us;
static uint32_t s_dma2d_write_count;
static uint32_t s_dma2d_last_error;
static uint32_t s_psram_wrap_count;
static uint32_t s_psram_block_ready_count;
static uint32_t s_psram_block_filling_count;
static uint32_t s_psram_block_finalized_count;
static uint32_t s_psram_block_header_write_count;
static uint32_t s_psram_block_header_error_count;
static uint32_t s_psram_block_frame_split_count;
static uint32_t s_psram_block_padding_bytes;
static uint32_t s_psram_block_overflow_count;
static uint32_t s_psram_block_last_sequence_low;
static uint32_t s_psram_block_last_payload_bytes;
static uint32_t s_psram_full_stop_requested;
static uint32_t s_psram_full_stop_reason;
static uint32_t s_psram_full_stop_threshold_blocks;
static uint32_t s_psram_full_stop_free_count;
static uint32_t s_psram_full_stop_ready_count;
static uint32_t s_psram_full_stop_inflight_count;
static uint32_t s_psram_full_stop_sequence_low;
static uint32_t s_psram_full_stop_block_index;
static uint64_t s_psram_next_sequence;
static bool s_usb_stream_active;
static uint32_t s_usb_stream_ep_count;
static bool s_usb_stream_ep_in_flight[2];
static uint32_t s_usb_stream_inflight_block[2];
static uint64_t s_usb_stream_inflight_sequence[2];
static uint32_t s_usb_stream_inflight_len[2];
static uint32_t s_usb_stream_current_block;
static uint32_t s_usb_stream_submit_count;
static uint32_t s_usb_stream_complete_count;
static uint32_t s_usb_stream_claim_fail_count;
static uint32_t s_usb_stream_xfer_fail_count;
static uint32_t s_usb_stream_stale_complete_count;
static uint32_t s_usb_stream_cache_sync_count;
static uint64_t s_usb_stream_cache_sync_total_us;
static uint32_t s_usb_stream_cache_sync_max_us;
static uint32_t s_usb_stream_last_error;
static uint64_t s_usb_stream_bytes_submitted;
static uint64_t s_usb_stream_bytes_completed;
static uint64_t s_usb_stream_start_us;
static uint64_t s_usb_stream_first_submit_us;
static uint32_t s_worker_blocks[HB_LA_PRLE_WORKER_COUNT];
static uint64_t s_worker_total_us[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_max_us[HB_LA_PRLE_WORKER_COUNT];
static uint64_t s_worker_encode_us[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_encode_max_us[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_route_count[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_consumed_count[HB_LA_PRLE_WORKER_COUNT];
static uint32_t s_worker_queue_high_watermark[HB_LA_PRLE_WORKER_COUNT];
static uint64_t s_msync_total_us;
static uint32_t s_msync_max_us;
static uint32_t s_msync_count;
static uint32_t s_last_entropy_raw_mask;
static uint32_t s_last_user_raw_mask;
static uint32_t s_entropy_precheck_count;
static uint32_t s_entropy_precheck_raw_forced_count;
static uint32_t s_entropy_precheck_rle_allowed_count;
static uint64_t s_entropy_precheck_total_us;
static uint32_t s_entropy_precheck_max_us;
static uint32_t s_profile_pair_rle_emit_count;
static uint64_t s_profile_pair_rle_emit_total_us;
static uint32_t s_profile_pair_rle_emit_max_us;
static uint32_t s_profile_pair_rle_abort_count;
static uint32_t s_profile_pair_raw_emit_count;
static uint64_t s_profile_pair_raw_emit_total_us;
static uint32_t s_profile_pair_raw_emit_max_us;
static uint32_t s_profile_pair_raw_entropy_count;
static uint32_t s_profile_group_raw_fast_count;

FORCE_INLINE_ATTR void hb_la_store_u16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

FORCE_INLINE_ATTR void hb_la_store_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

FORCE_INLINE_ATTR void hb_la_store_u64(uint8_t *dst, uint64_t value)
{
    hb_la_store_u32(dst, (uint32_t)value);
    hb_la_store_u32(dst + 4, (uint32_t)(value >> 32));
}

FORCE_INLINE_ATTR uint64_t hb_la_load_pair_u64(const uint8_t *p)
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

FORCE_INLINE_ATTR bool hb_la_varint_put(uint8_t *dst, size_t capacity,
                                        size_t *offset, uint32_t value)
{
    do {
        if (*offset >= capacity) {
            return false;
        }
        uint8_t byte = (uint8_t)(value & 0x7FU);
        value >>= 7U;
        if (value != 0U) {
            byte |= 0x80U;
        }
        dst[(*offset)++] = byte;
    } while (value != 0U);
    return true;
}

FORCE_INLINE_ATTR bool hb_la_word_rle_put_u64_run(uint8_t *dst,
                                                  size_t capacity,
                                                  size_t *offset,
                                                  uint64_t value,
                                                  uint32_t run)
{
    if (*offset + HB_LA_WORD_RLE_UNIT_BYTES > capacity) {
        return false;
    }
    hb_la_store_u64(dst + *offset, value);
    *offset += HB_LA_WORD_RLE_UNIT_BYTES;
    return hb_la_varint_put(dst, capacity, offset, run);
}

static bool IRAM_ATTR hb_la_word_rle_emit_16x4_pair_u64(
    const uint8_t *raw, uint32_t group_count, uint32_t pair,
    uint8_t *dst, size_t capacity, size_t *encoded_len,
    uint8_t *initial_level, uint32_t *run_count, bool *aborted)
{
    if (raw == NULL || dst == NULL || encoded_len == NULL ||
        initial_level == NULL || run_count == NULL || aborted == NULL ||
        (group_count & 7U) != 0U || group_count == 0U ||
        pair >= HB_LA_PAIR_COUNT) {
        return false;
    }

    const uint32_t raw_pair_len = group_count;
    const uint32_t word_count = group_count / 8U;
    size_t offset = 0U;
    uint32_t run = 1U;
    uint32_t runs = 0U;
    const uint8_t *p = raw + pair;
    uint64_t current = hb_la_load_pair_u64(p);

    *encoded_len = 0U;
    *initial_level = raw[pair] & 1U;
    *run_count = 0U;
    *aborted = false;
    p += 64U;

    for (uint32_t word = 1U; word < word_count; word++, p += 64U) {
        const uint64_t value = hb_la_load_pair_u64(p);
        if (value == current && run < UINT32_MAX) {
            run++;
        } else {
            if (!hb_la_word_rle_put_u64_run(dst, capacity, &offset,
                                            current, run)) {
                return false;
            }
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                *encoded_len = offset;
                *run_count = runs;
                return true;
            }
            current = value;
            run = 1U;
        }
    }

    if (!hb_la_word_rle_put_u64_run(dst, capacity, &offset, current, run)) {
        return false;
    }
    runs++;
    *encoded_len = offset;
    *run_count = runs;
    if (offset >= raw_pair_len) {
        *aborted = true;
    }
    return true;
}

static bool IRAM_ATTR hb_la_emit_16x4_pair_raw(const uint8_t *raw,
                                               uint32_t group_count,
                                               uint32_t pair, uint8_t *dst,
                                               size_t capacity,
                                               size_t *encoded_len,
                                               uint8_t *initial_level)
{
    if (raw == NULL || dst == NULL || encoded_len == NULL ||
        initial_level == NULL || group_count == 0U ||
        pair >= HB_LA_PAIR_COUNT || capacity < group_count) {
        return false;
    }
    const uint8_t *src = raw + pair;
    *initial_level = src[0] & 1U;
    uint32_t group = 0U;
    for (; group + 7U < group_count; group += 8U) {
        const uint8_t *p = src + group * HB_LA_PAIR_COUNT;
        dst[group + 0U] = p[0U];
        dst[group + 1U] = p[8U];
        dst[group + 2U] = p[16U];
        dst[group + 3U] = p[24U];
        dst[group + 4U] = p[32U];
        dst[group + 5U] = p[40U];
        dst[group + 6U] = p[48U];
        dst[group + 7U] = p[56U];
    }
    for (; group < group_count; group++) {
        dst[group] = src[group * HB_LA_PAIR_COUNT];
    }
    *encoded_len = group_count;
    return true;
}

static uint32_t IRAM_ATTR hb_la_entropy_force_mask(const uint8_t *raw,
                                                   uint32_t group_count,
                                                   uint32_t active_pairs)
{
    uint32_t mask = 0U;
    if (raw == NULL || (group_count & 7U) != 0U || group_count == 0U) {
        return 0U;
    }
    if (active_pairs > HB_LA_PAIR_COUNT) {
        active_pairs = HB_LA_PAIR_COUNT;
    }
    uint32_t sample_words = group_count / 8U;
    if (sample_words > HB_LA_PRLE_ENTROPY_SAMPLE_WORDS) {
        sample_words = HB_LA_PRLE_ENTROPY_SAMPLE_WORDS;
    }
    if (sample_words < 8U || active_pairs == 0U) {
        return 0U;
    }

    uint64_t current[HB_LA_PAIR_COUNT] = { 0 };
    uint32_t transitions[HB_LA_PAIR_COUNT] = { 0 };
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        current[pair] = hb_la_load_pair_u64(raw + pair);
    }
    for (uint32_t word = 1U; word < sample_words; word++) {
        const uint8_t *tile = raw + word * 64U;
        for (uint32_t pair = 0; pair < active_pairs; pair++) {
            const uint64_t value = hb_la_load_pair_u64(tile + pair);
            if (value != current[pair]) {
                transitions[pair]++;
                current[pair] = value;
            }
        }
    }

    const uint32_t possible = sample_words - 1U;
    const uint32_t threshold =
        possible * HB_LA_PRLE_ENTROPY_RAW_RATIO_NUM;
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        if (transitions[pair] * HB_LA_PRLE_ENTROPY_RAW_RATIO_DEN >=
            threshold) {
            mask |= 1UL << pair;
        }
    }
    return mask;
}

FORCE_INLINE_ATTR bool hb_la_pair_layout_info(uint32_t raw_len,
                                              uint32_t active_channels,
                                              uint32_t *group_count,
                                              uint32_t *sample_count,
                                              uint32_t *active_pairs,
                                              uint32_t *all_pairs_mask)
{
    if (raw_len == 0U || (raw_len & 63U) != 0U ||
        active_channels < 2U || active_channels > HB_LA_CHANNEL_COUNT) {
        return false;
    }
    const uint32_t groups = raw_len / HB_LA_PAIR_COUNT;
    const uint32_t pairs = (active_channels + 1U) / 2U;
    const uint32_t mask = pairs >= HB_LA_PAIR_COUNT ?
        ((1UL << HB_LA_PAIR_COUNT) - 1UL) : ((1UL << pairs) - 1UL);
    if (group_count != NULL) {
        *group_count = groups;
    }
    if (sample_count != NULL) {
        *sample_count = groups * 4U;
    }
    if (active_pairs != NULL) {
        *active_pairs = pairs;
    }
    if (all_pairs_mask != NULL) {
        *all_pairs_mask = mask;
    }
    return pairs != 0U;
}

FORCE_INLINE_ATTR void hb_la_write_channel_header(uint8_t *dst,
                                                  uint8_t channel,
                                                  uint8_t encoding,
                                                  uint8_t initial_level,
                                                  uint8_t aux,
                                                  uint32_t encoded_len,
                                                  uint32_t run_count)
{
    dst[0] = channel;
    dst[1] = encoding;
    dst[2] = initial_level;
    dst[3] = aux;
    hb_la_store_u32(dst + 4, encoded_len);
    hb_la_store_u32(dst + 8, run_count);
}

FORCE_INLINE_ATTR void hb_la_write_pair_frame_header(uint8_t *dst,
                                                     uint32_t sequence,
                                                     uint32_t sample_count,
                                                     uint32_t pair_mask,
                                                     uint32_t payload_len,
                                                     uint32_t raw_len,
                                                     uint32_t flags,
                                                     uint64_t bytes_observed)
{
    hb_la_store_u32(dst + 0, HB_LA_PRLE_PAIR_FRAME_MAGIC);
    hb_la_store_u16(dst + 4, HB_LA_VERSION);
    hb_la_store_u16(dst + 6, HB_LA_FRAME_HEADER_BYTES);
    hb_la_store_u32(dst + 8, sequence);
    hb_la_store_u32(dst + 12, s_config.sample_rate_hz);
    hb_la_store_u32(dst + 16, pair_mask);
    hb_la_store_u32(dst + 20, sample_count);
    hb_la_store_u32(dst + 24, payload_len);
    hb_la_store_u32(dst + 28, flags);
    hb_la_store_u32(dst + 32, raw_len);
    hb_la_store_u32(dst + 36, 0U);
    hb_la_store_u64(dst + 40, bytes_observed);
}

static bool IRAM_ATTR hb_la_encode_pair_word_rle_frame(const uint8_t *raw,
                                                       uint32_t raw_len,
                                                       uint8_t *dst,
                                                       uint32_t capacity,
                                                       uint32_t sequence,
                                                       uint64_t bytes_observed,
                                                       uint32_t *frame_len,
                                                       uint32_t *rle_mask_out,
                                                       uint32_t *raw_mask_out,
                                                       hb_la_encode_profile_t *profile)
{
    if (profile != NULL) {
        memset(profile, 0, sizeof(*profile));
    }
    if (frame_len != NULL) {
        *frame_len = 0U;
    }
    if (rle_mask_out != NULL) {
        *rle_mask_out = 0U;
    }
    if (raw_mask_out != NULL) {
        *raw_mask_out = 0U;
    }
    if (raw == NULL || dst == NULL || capacity < HB_LA_FRAME_HEADER_BYTES) {
        return false;
    }

    uint32_t group_count = 0U;
    uint32_t sample_count = 0U;
    uint32_t active_pairs = 0U;
    uint32_t all_pairs_mask = 0U;
    if (!hb_la_pair_layout_info(raw_len, s_config.active_channels,
                                &group_count, &sample_count, &active_pairs,
                                &all_pairs_mask)) {
        return false;
    }

    const uint32_t user_raw_mask = s_config.raw_pair_mask & all_pairs_mask;
    uint32_t entropy_only_mask = 0U;
    uint32_t entropy_us = 0U;
    if (s_config.force_group_raw) {
        entropy_only_mask = all_pairs_mask;
    } else {
        const int64_t entropy_start =
            profile != NULL ? esp_timer_get_time() : 0;
        entropy_only_mask = hb_la_entropy_force_mask(raw, group_count,
                                                     active_pairs);
        if (profile != NULL) {
            entropy_us = (uint32_t)(esp_timer_get_time() - entropy_start);
        }
    }
    uint32_t entropy_raw_mask = entropy_only_mask | user_raw_mask;
    if (profile != NULL) {
        const uint32_t forced_pairs =
            (uint32_t)__builtin_popcount(entropy_only_mask);
        const uint32_t raw_pairs =
            (uint32_t)__builtin_popcount(entropy_raw_mask);
        profile->entropy_raw_mask = entropy_only_mask;
        profile->user_raw_mask = user_raw_mask;
        profile->entropy_precheck_count = 1U;
        profile->entropy_precheck_raw_forced_count = forced_pairs;
        profile->entropy_precheck_rle_allowed_count =
            active_pairs > raw_pairs ? active_pairs - raw_pairs : 0U;
        profile->entropy_precheck_us = entropy_us;
        profile->profile_pair_raw_entropy_count = forced_pairs;
    }

    if (entropy_raw_mask == all_pairs_mask) {
        if (capacity < HB_LA_FRAME_HEADER_BYTES + raw_len) {
            return false;
        }
        hb_la_write_pair_frame_header(
            dst, sequence, sample_count, all_pairs_mask, raw_len, raw_len,
            HB_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT |
            HB_LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S,
            bytes_observed);
        memcpy(dst + HB_LA_FRAME_HEADER_BYTES, raw, raw_len);
        if (frame_len != NULL) {
            *frame_len = HB_LA_FRAME_HEADER_BYTES + raw_len;
        }
        if (raw_mask_out != NULL) {
            *raw_mask_out = all_pairs_mask;
        }
        if (profile != NULL) {
            profile->profile_group_raw_fast_count = 1U;
        }
        return true;
    }

    size_t off = HB_LA_FRAME_HEADER_BYTES;
    uint32_t rle_mask = 0U;
    uint32_t raw_mask = 0U;
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        if (off + HB_LA_CHANNEL_HEADER_BYTES > capacity) {
            return false;
        }
        uint8_t *channel_header = dst + off;
        off += HB_LA_CHANNEL_HEADER_BYTES;

        bool use_raw = (entropy_raw_mask & (1UL << pair)) != 0U;
        bool rle_ok = false;
        bool aborted = false;
        size_t encoded_len = 0U;
        uint8_t initial_level = 0U;
        uint32_t run_count = 0U;
        if (!use_raw) {
            const int64_t rle_start =
                profile != NULL ? esp_timer_get_time() : 0;
            rle_ok = hb_la_word_rle_emit_16x4_pair_u64(
                raw, group_count, pair, dst + off, capacity - off,
                &encoded_len, &initial_level, &run_count, &aborted);
            if (profile != NULL) {
                uint32_t rle_us =
                    (uint32_t)(esp_timer_get_time() - rle_start);
                profile->profile_pair_rle_emit_count++;
                profile->profile_pair_rle_emit_total_us += rle_us;
                if (rle_us > profile->profile_pair_rle_emit_max_us) {
                    profile->profile_pair_rle_emit_max_us = rle_us;
                }
            }
            if (!rle_ok || aborted || encoded_len >= group_count) {
                if (profile != NULL) {
                    profile->profile_pair_rle_abort_count++;
                }
                use_raw = true;
            }
        }
        if (use_raw) {
            encoded_len = 0U;
            run_count = 0U;
            const int64_t raw_start =
                profile != NULL ? esp_timer_get_time() : 0;
            if (!hb_la_emit_16x4_pair_raw(raw, group_count, pair,
                                          dst + off, capacity - off,
                                          &encoded_len, &initial_level)) {
                return false;
            }
            if (profile != NULL) {
                uint32_t raw_us =
                    (uint32_t)(esp_timer_get_time() - raw_start);
                profile->profile_pair_raw_emit_count++;
                profile->profile_pair_raw_emit_total_us += raw_us;
                if (raw_us > profile->profile_pair_raw_emit_max_us) {
                    profile->profile_pair_raw_emit_max_us = raw_us;
                }
            }
            hb_la_write_channel_header(channel_header, (uint8_t)pair,
                                       HB_LA_ENCODING_RAW, initial_level, 0U,
                                       (uint32_t)encoded_len, 0U);
            raw_mask |= 1UL << pair;
        } else {
            hb_la_write_channel_header(channel_header, (uint8_t)pair,
                                       HB_LA_ENCODING_WORD_RLE,
                                       initial_level,
                                       HB_LA_WORD_RLE_UNIT_BYTES,
                                       (uint32_t)encoded_len, run_count);
            rle_mask |= 1UL << pair;
        }
        if (encoded_len == 0U || encoded_len > capacity - off) {
            return false;
        }
        off += encoded_len;
    }

    hb_la_write_pair_frame_header(
        dst, sequence, sample_count, all_pairs_mask,
        (uint32_t)(off - HB_LA_FRAME_HEADER_BYTES), raw_len,
        HB_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT, bytes_observed);
    if (frame_len != NULL) {
        *frame_len = (uint32_t)off;
    }
    if (rle_mask_out != NULL) {
        *rle_mask_out = rle_mask;
    }
    if (raw_mask_out != NULL) {
        *raw_mask_out = raw_mask;
    }
    return true;
}

static bool IRAM_ATTR hb_la_dma2d_done_cb(dma2d_channel_handle_t dma2d_chan,
                                          dma2d_event_data_t *event_data,
                                          void *user_data)
{
    (void)dma2d_chan;
    (void)event_data;
    hb_la_dma2d_transaction_t *transaction =
        (hb_la_dma2d_transaction_t *)user_data;
    BaseType_t hp_task_woken = pdFALSE;
    if (transaction != NULL && transaction->config.wait_ctx != NULL &&
        transaction->config.wait_ctx->done_sem != NULL) {
        xSemaphoreGiveFromISR(transaction->config.wait_ctx->done_sem,
                              &hp_task_woken);
    }
    return hp_task_woken == pdTRUE;
}

static bool hb_la_dma2d_on_picked(uint32_t channel_num,
                                  const dma2d_trans_channel_info_t *dma2d_chans,
                                  void *user_config)
{
    if (channel_num != 2U || dma2d_chans == NULL || user_config == NULL) {
        return false;
    }

    hb_la_dma2d_transaction_t *transaction =
        (hb_la_dma2d_transaction_t *)user_config;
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
        .on_recv_eof = hb_la_dma2d_done_cb,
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

static dma2d_descriptor_t *hb_la_dma2d_desc_at(uint8_t *base, uint32_t index)
{
    return (dma2d_descriptor_t *)(void *)(base + index * HB_LA_CACHE_LINE_BYTES);
}

static void hb_la_dma2d_init_desc_linear(dma2d_descriptor_t *desc,
                                         dma2d_descriptor_t *next,
                                         void *buffer, uint32_t length,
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
    desc->next = next;
}

static esp_err_t hb_la_dma2d_copy_linear(uint32_t worker, const void *src,
                                         void *dst, uint32_t len,
                                         uint32_t *elapsed_us)
{
    if (elapsed_us != NULL) {
        *elapsed_us = 0U;
    }
    if (worker >= HB_LA_PRLE_WORKER_COUNT || src == NULL || dst == NULL ||
        len == 0U || s_dma2d_pool == NULL || s_dma2d_tx_desc[worker] == NULL ||
        s_dma2d_rx_desc[worker] == NULL || s_dma2d_transaction[worker] == NULL ||
        s_dma2d_done_sem[worker] == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    dma2d_descriptor_t *tx = hb_la_dma2d_desc_at(s_dma2d_tx_desc[worker], 0);
    dma2d_descriptor_t *rx = hb_la_dma2d_desc_at(s_dma2d_rx_desc[worker], 0);
    hb_la_dma2d_init_desc_linear(tx, NULL, (void *)src, len, true);
    hb_la_dma2d_init_desc_linear(rx, NULL, dst, len, false);

    (void)esp_cache_msync((void *)src, hb_la_cache_sync_len(len),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(dst, hb_la_cache_sync_len(len),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(s_dma2d_tx_desc[worker], HB_LA_CACHE_LINE_BYTES,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(s_dma2d_rx_desc[worker], HB_LA_CACHE_LINE_BYTES,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    while (xSemaphoreTake(s_dma2d_done_sem[worker], 0) == pdTRUE) {
    }

    hb_la_dma2d_transaction_t *transaction = s_dma2d_transaction[worker];
    memset(transaction, 0, sizeof(*transaction) + SIZEOF_DMA2D_TRANS_T);
    s_dma2d_wait_ctx[worker].done_sem = s_dma2d_done_sem[worker];
    transaction->config.tx_desc_base_addr = (intptr_t)tx;
    transaction->config.rx_desc_base_addr = (intptr_t)rx;
    transaction->config.ability = (dma2d_transfer_ability_t) {
        .desc_burst_en = true,
        .data_burst_length = 128,
        .access_ext_mem = true,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    transaction->config.wait_ctx = &s_dma2d_wait_ctx[worker];
    transaction->transaction = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .on_job_picked = hb_la_dma2d_on_picked,
        .user_config = transaction,
    };

    const int64_t start = esp_timer_get_time();
    esp_err_t ret = dma2d_enqueue(s_dma2d_pool, &transaction->transaction,
                                  (dma2d_trans_t *)transaction->transaction_placeholder);
    if (ret == ESP_OK &&
        xSemaphoreTake(s_dma2d_done_sem[worker], pdMS_TO_TICKS(2000)) != pdTRUE) {
        bool need_yield = false;
        (void)dma2d_force_end((dma2d_trans_t *)transaction->transaction_placeholder,
                              &need_yield);
        ret = ESP_ERR_TIMEOUT;
    }
    uint32_t us = (uint32_t)(esp_timer_get_time() - start);
    if (elapsed_us != NULL) {
        *elapsed_us = us;
    }
    if (ret == ESP_OK) {
        (void)esp_cache_msync(dst, hb_la_cache_sync_len(len),
                              ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                              ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
    return ret;
}

static void hb_la_fill_psram_block_header(uint8_t *dst, uint32_t block_idx,
                                          uint32_t payload_bytes,
                                          uint32_t frame_count,
                                          uint32_t flags,
                                          uint64_t sequence,
                                          uint64_t bytes_observed)
{
    memset(dst, 0, HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES);
    hb_la_store_u32(dst + 0, HB_LA_PRLE_PSRAM_BLOCK_MAGIC);
    hb_la_store_u16(dst + 4, HB_LA_VERSION);
    hb_la_store_u16(dst + 6, HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES);
    hb_la_store_u32(dst + 8, flags);
    hb_la_store_u32(dst + 12, HB_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK);
    hb_la_store_u64(dst + 16, sequence);
    hb_la_store_u32(dst + 24, block_idx);
    hb_la_store_u32(dst + 28, HB_LA_PRLE_PSRAM_BLOCK_BYTES);
    hb_la_store_u32(dst + 32, payload_bytes);
    hb_la_store_u32(dst + 36, frame_count);
    hb_la_store_u32(dst + 40, s_config.sample_rate_hz);
    hb_la_store_u32(dst + 44, s_config.active_channels >= HB_LA_CHANNEL_COUNT ?
                    HB_LA_DEFAULT_CHANNEL_MASK :
                    ((1UL << s_config.active_channels) - 1UL));
    hb_la_store_u64(dst + 48, bytes_observed);
    hb_la_store_u64(dst + 56, s_raw_bytes_encoded);
}

static void hb_la_usb_stream_kick(void);

static uint32_t hb_la_worker_open_count_locked(void)
{
    uint32_t count = 0U;
    for (uint32_t i = 0; i < HB_LA_PRLE_WORKER_COUNT; i++) {
        if (s_worker_block_open[i]) {
            count++;
        }
    }
    return count;
}

static uint32_t hb_la_usb_stream_inflight_count_locked(void)
{
    uint32_t count = 0U;
    for (uint32_t i = 0; i < 2U; i++) {
        if (s_usb_stream_ep_in_flight[i]) {
            count++;
        }
    }
    return count;
}

static uint32_t hb_la_psram_full_stop_threshold_locked(void)
{
    uint32_t threshold = HB_LA_RAW_BLOCK_COUNT + HB_LA_PRLE_WORKER_COUNT + 1U;
    if (s_psram_block_count > 1U && threshold >= s_psram_block_count) {
        threshold = s_psram_block_count - 1U;
    }
    return threshold;
}

static uint32_t hb_la_psram_free_blocks_locked(uint32_t *ready_count,
                                               uint32_t *inflight_count)
{
    const uint32_t ready = s_psram_block_ready_count;
    const uint32_t inflight = hb_la_usb_stream_inflight_count_locked();
    const uint32_t occupied = ready + s_psram_block_filling_count + inflight;
    if (ready_count != NULL) {
        *ready_count = ready;
    }
    if (inflight_count != NULL) {
        *inflight_count = inflight;
    }
    return s_psram_block_count > occupied ? s_psram_block_count - occupied : 0U;
}

static void hb_la_note_full_stop_locked(uint32_t reason,
                                        uint32_t threshold_blocks,
                                        uint32_t free_blocks,
                                        uint32_t ready_blocks,
                                        uint32_t inflight_blocks,
                                        uint32_t block_index)
{
    if (s_psram_full_stop_requested == 0U) {
        s_psram_full_stop_requested = 1U;
        s_psram_full_stop_reason = reason;
        s_psram_full_stop_threshold_blocks = threshold_blocks;
        s_psram_full_stop_free_count = free_blocks;
        s_psram_full_stop_ready_count = ready_blocks;
        s_psram_full_stop_inflight_count = inflight_blocks;
        s_psram_full_stop_sequence_low = (uint32_t)s_psram_next_sequence;
        s_psram_full_stop_block_index = block_index;
    }
    s_stop_requested = true;
}

static uint32_t hb_la_usb_stream_inflight_mask_locked(void)
{
    uint32_t mask = 0U;
    for (uint32_t i = 0; i < 2U; i++) {
        if (s_usb_stream_ep_in_flight[i]) {
            mask |= 1UL << i;
        }
    }
    return mask;
}

static uint8_t *hb_la_psram_block_ptr(uint32_t block_idx)
{
    if (s_psram == NULL || block_idx >= s_psram_block_count) {
        return NULL;
    }
    return s_psram + block_idx * HB_LA_PRLE_PSRAM_BLOCK_BYTES;
}

static bool hb_la_worker_open_block(uint32_t worker)
{
    if (worker >= HB_LA_PRLE_WORKER_COUNT || s_psram_block_state == NULL ||
        s_worker_block_count[worker] == 0U) {
        return false;
    }

    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (s_worker_block_open[worker]) {
        xSemaphoreGive(s_state_lock);
        return true;
    }

    const uint32_t start = s_worker_block_start[worker];
    const uint32_t count = s_worker_block_count[worker];
    bool wrap = false;
    for (uint32_t attempt = 0; attempt < count; attempt++) {
        uint32_t local = s_worker_write_index[worker];
        uint32_t block = start + local;
        s_worker_write_index[worker]++;
        if (s_worker_write_index[worker] >= count) {
            s_worker_write_index[worker] = 0U;
            s_psram_wrap_count++;
            wrap = true;
        }
        if (block < s_psram_block_count &&
            s_psram_block_state[block] == HB_LA_PSRAM_BLOCK_FREE) {
            s_psram_block_state[block] = HB_LA_PSRAM_BLOCK_FILLING;
            s_psram_block_sequence[block] = UINT64_MAX;
            s_psram_block_xfer_len[block] = 0U;
            s_worker_open_block[worker] = block;
            s_worker_payload_offset[worker] = 0U;
            s_worker_frame_count[worker] = 0U;
            s_worker_block_flags[worker] = wrap ? HB_LA_PSRAM_BLOCK_FLAG_WRAP : 0U;
            s_worker_block_open[worker] = true;
            s_psram_block_filling_count = hb_la_worker_open_count_locked();
            s_psram_write_index = block;
            xSemaphoreGive(s_state_lock);
            return true;
        }
    }

    s_psram_overflow++;
    s_psram_block_overflow_count++;
    uint32_t ready = 0U;
    uint32_t inflight = 0U;
    uint32_t free_blocks = hb_la_psram_free_blocks_locked(&ready, &inflight);
    hb_la_note_full_stop_locked(HB_LA_PRLE_FULL_STOP_REASON_PSRAM_NO_FREE,
                                hb_la_psram_full_stop_threshold_locked(),
                                free_blocks, ready, inflight, UINT32_MAX);
    xSemaphoreGive(s_state_lock);
    return false;
}

static esp_err_t hb_la_worker_finalize_block(uint32_t worker, uint32_t extra_flags,
                                             uint32_t *elapsed_us)
{
    if (elapsed_us != NULL) {
        *elapsed_us = 0U;
    }
    if (worker >= HB_LA_PRLE_WORKER_COUNT || s_psram_block_state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (!s_worker_block_open[worker]) {
        xSemaphoreGive(s_state_lock);
        return ESP_OK;
    }
    const uint32_t block = s_worker_open_block[worker];
    const uint32_t payload = s_worker_payload_offset[worker];
    const uint32_t frames = s_worker_frame_count[worker];
    const uint32_t flags = s_worker_block_flags[worker] |
                           HB_LA_PSRAM_BLOCK_FLAG_FINAL | extra_flags;
    const uint64_t sequence = s_psram_next_sequence++;
    s_worker_block_open[worker] = false;
    s_worker_open_block[worker] = UINT32_MAX;
    s_worker_payload_offset[worker] = 0U;
    s_worker_frame_count[worker] = 0U;
    s_worker_block_flags[worker] = 0U;
    s_psram_block_filling_count = hb_la_worker_open_count_locked();
    if (block >= s_psram_block_count ||
        s_psram_block_state[block] != HB_LA_PSRAM_BLOCK_FILLING ||
        frames == 0U || payload == 0U) {
        s_psram_block_header_error_count++;
        xSemaphoreGive(s_state_lock);
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(s_state_lock);

    uint8_t header[HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES];
    hb_la_fill_psram_block_header(header, block, payload, frames, flags,
                                  sequence, sequence * (uint64_t)HB_LA_RAW_BLOCK_BYTES);
    uint8_t *dst = hb_la_psram_block_ptr(block);
    if (dst == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const int64_t start = esp_timer_get_time();
    memcpy(dst, header, sizeof(header));
    (void)esp_cache_msync(dst, HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES,
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    uint32_t us = (uint32_t)(esp_timer_get_time() - start);
    if (elapsed_us != NULL) {
        *elapsed_us = us;
    }

    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (s_psram_block_state[block] == HB_LA_PSRAM_BLOCK_FILLING) {
        s_psram_block_sequence[block] = sequence;
        s_psram_block_state[block] = HB_LA_PSRAM_BLOCK_READY;
        s_psram_block_xfer_len[block] = HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + payload;
        s_psram_block_ready_count++;
        s_psram_block_finalized_count++;
        s_psram_block_header_write_count++;
        s_psram_block_padding_bytes += HB_LA_PRLE_PSRAM_BLOCK_PAYLOAD_BYTES - payload;
        s_psram_block_last_sequence_low = (uint32_t)sequence;
        s_psram_block_last_payload_bytes = payload;
        s_bytes_written += HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
        uint32_t ready = 0U;
        uint32_t inflight = 0U;
        uint32_t free_blocks = hb_la_psram_free_blocks_locked(&ready, &inflight);
        uint32_t threshold = hb_la_psram_full_stop_threshold_locked();
        if (threshold != 0U && free_blocks <= threshold) {
            hb_la_note_full_stop_locked(
                HB_LA_PRLE_FULL_STOP_REASON_PSRAM_LOW_FREE, threshold,
                free_blocks, ready, inflight, block);
        }
    } else {
        s_psram_block_header_error_count++;
        us = 0U;
    }
    xSemaphoreGive(s_state_lock);

    if (us != 0U) {
        hb_la_usb_stream_kick();
    }
    return us != 0U ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t hb_la_worker_append_frame(uint32_t worker, const uint8_t *frame,
                                           uint32_t frame_len,
                                           uint32_t *psram_us)
{
    if (psram_us != NULL) {
        *psram_us = 0U;
    }
    if (worker >= HB_LA_PRLE_WORKER_COUNT || frame == NULL || frame_len == 0U ||
        frame_len > HB_LA_PRLE_PSRAM_BLOCK_PAYLOAD_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!hb_la_worker_open_block(worker)) {
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    uint32_t payload = s_worker_payload_offset[worker];
    xSemaphoreGive(s_state_lock);
    if (payload != 0U && payload + frame_len > HB_LA_PRLE_PSRAM_BLOCK_PAYLOAD_BYTES) {
        uint32_t flush_us = 0U;
        esp_err_t ret = hb_la_worker_finalize_block(worker, 0U, &flush_us);
        if (psram_us != NULL) {
            *psram_us += flush_us;
        }
        if (ret != ESP_OK) {
            return ret;
        }
        xSemaphoreTake(s_state_lock, portMAX_DELAY);
        s_psram_block_frame_split_count++;
        xSemaphoreGive(s_state_lock);
        if (!hb_la_worker_open_block(worker)) {
            return ESP_ERR_NO_MEM;
        }
    }

    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    const uint32_t block = s_worker_open_block[worker];
    payload = s_worker_payload_offset[worker];
    if (!s_worker_block_open[worker] || block >= s_psram_block_count ||
        s_psram_block_state[block] != HB_LA_PSRAM_BLOCK_FILLING ||
        payload + frame_len > HB_LA_PRLE_PSRAM_BLOCK_PAYLOAD_BYTES) {
        s_psram_block_header_error_count++;
        xSemaphoreGive(s_state_lock);
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t *dst = hb_la_psram_block_ptr(block) +
                   HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + payload;
    s_worker_payload_offset[worker] = payload + frame_len;
    s_worker_frame_count[worker]++;
    xSemaphoreGive(s_state_lock);

    uint32_t copy_us = 0U;
    esp_err_t ret = hb_la_dma2d_copy_linear(worker, frame, dst, frame_len, &copy_us);
    if (psram_us != NULL) {
        *psram_us += copy_us;
    }
    if (ret != ESP_OK) {
        xSemaphoreTake(s_state_lock, portMAX_DELAY);
        s_psram_block_header_error_count++;
        xSemaphoreGive(s_state_lock);
    }
    return ret;
}

static void hb_la_note_frame_result(uint32_t worker, uint32_t frame_len,
                                    uint32_t raw_len, uint32_t rle_mask,
                                    uint32_t raw_mask, uint32_t encode_us,
                                    uint32_t psram_us, uint32_t total_us,
                                    esp_err_t dma_ret,
                                    const hb_la_encode_profile_t *profile)
{
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_completed_blocks++;
    s_raw_bytes_encoded += raw_len;
    if (dma_ret == ESP_OK) {
        s_bytes_written += frame_len;
        s_frame_count++;
        if (rle_mask != 0U) {
            s_rle_frame_count++;
        }
        if (raw_mask != 0U) {
            s_raw_frame_count++;
        }
        s_last_rle_mask = rle_mask;
        s_last_raw_mask = raw_mask;
        s_last_frame_bytes = frame_len;
        if (s_min_frame_bytes == 0U || frame_len < s_min_frame_bytes) {
            s_min_frame_bytes = frame_len;
        }
        if (frame_len > s_max_frame_bytes) {
            s_max_frame_bytes = frame_len;
        }
        s_frame_bytes_total += frame_len;
        s_encode_total_us += encode_us;
        if (encode_us > s_encode_max_us) {
            s_encode_max_us = encode_us;
        }
        s_psram_total_us += psram_us;
        if (psram_us > s_psram_max_us) {
            s_psram_max_us = psram_us;
        }
        s_total_total_us += total_us;
        if (total_us > s_total_max_us) {
            s_total_max_us = total_us;
        }
        s_dma2d_write_count++;
        if (profile != NULL) {
            s_last_entropy_raw_mask = profile->entropy_raw_mask;
            s_last_user_raw_mask = profile->user_raw_mask;
            s_entropy_precheck_count += profile->entropy_precheck_count;
            s_entropy_precheck_raw_forced_count +=
                profile->entropy_precheck_raw_forced_count;
            s_entropy_precheck_rle_allowed_count +=
                profile->entropy_precheck_rle_allowed_count;
            s_entropy_precheck_total_us += profile->entropy_precheck_us;
            if (profile->entropy_precheck_us > s_entropy_precheck_max_us) {
                s_entropy_precheck_max_us = profile->entropy_precheck_us;
            }
            s_profile_pair_rle_emit_count +=
                profile->profile_pair_rle_emit_count;
            s_profile_pair_rle_emit_total_us +=
                profile->profile_pair_rle_emit_total_us;
            if (profile->profile_pair_rle_emit_max_us >
                s_profile_pair_rle_emit_max_us) {
                s_profile_pair_rle_emit_max_us =
                    profile->profile_pair_rle_emit_max_us;
            }
            s_profile_pair_rle_abort_count +=
                profile->profile_pair_rle_abort_count;
            s_profile_pair_raw_emit_count +=
                profile->profile_pair_raw_emit_count;
            s_profile_pair_raw_emit_total_us +=
                profile->profile_pair_raw_emit_total_us;
            if (profile->profile_pair_raw_emit_max_us >
                s_profile_pair_raw_emit_max_us) {
                s_profile_pair_raw_emit_max_us =
                    profile->profile_pair_raw_emit_max_us;
            }
            s_profile_pair_raw_entropy_count +=
                profile->profile_pair_raw_entropy_count;
            s_profile_group_raw_fast_count +=
                profile->profile_group_raw_fast_count;
        }
    } else {
        s_psram_overflow++;
        s_psram_block_overflow_count++;
        s_last_error = (uint32_t)dma_ret;
    }
    s_dma2d_last_error = (uint32_t)dma_ret;
    if (worker < HB_LA_PRLE_WORKER_COUNT) {
        s_worker_blocks[worker]++;
        s_worker_total_us[worker] += total_us;
        if (total_us > s_worker_max_us[worker]) {
            s_worker_max_us[worker] = total_us;
        }
        s_worker_encode_us[worker] += encode_us;
        if (encode_us > s_worker_encode_max_us[worker]) {
            s_worker_encode_max_us[worker] = encode_us;
        }
        s_worker_consumed_count[worker]++;
    }
    if (s_config.target_bytes != 0ULL &&
        s_raw_bytes_encoded >= s_config.target_bytes) {
        s_stop_requested = true;
    }
    xSemaphoreGive(s_state_lock);
}

static void hb_la_note_raw_released(void)
{
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_raw_released_blocks++;
    xSemaphoreGive(s_state_lock);
}

static void hb_la_encoder_worker(void *arg)
{
    const uint32_t worker = (uint32_t)(uintptr_t)arg;
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_workers_active++;
    xSemaphoreGive(s_state_lock);

    while (true) {
        hb_la_raw_work_item_t item = { 0 };
        if (xQueueReceive(s_worker_q[worker], &item, pdMS_TO_TICKS(1)) != pdTRUE) {
            if (s_worker_stop) {
                break;
            }
            continue;
        }

        const int64_t total_start = esp_timer_get_time();
        if (item.data == NULL || item.len != HB_LA_RAW_BLOCK_BYTES ||
            s_worker_stage[worker] == NULL || s_psram == NULL) {
            xSemaphoreTake(s_state_lock, portMAX_DELAY);
            s_raw_released_blocks++;
            s_completed_blocks++;
            s_encode_overflow++;
            s_last_error = (uint32_t)ESP_ERR_INVALID_STATE;
            xSemaphoreGive(s_state_lock);
            continue;
        }

        const int64_t msync_start = esp_timer_get_time();
        (void)esp_cache_msync((void *)item.data, hb_la_cache_sync_len(item.len),
                              ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        const uint32_t msync_us = (uint32_t)(esp_timer_get_time() - msync_start);
        xSemaphoreTake(s_state_lock, portMAX_DELAY);
        s_msync_count++;
        s_msync_total_us += msync_us;
        if (msync_us > s_msync_max_us) {
            s_msync_max_us = msync_us;
        }
        xSemaphoreGive(s_state_lock);

        uint8_t *stage = s_worker_stage[worker];
        uint8_t *frame = stage + HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
        uint32_t frame_len = 0U;
        uint32_t rle_mask = 0U;
        uint32_t raw_mask = 0U;
        hb_la_encode_profile_t profile;
        hb_la_encode_profile_t *profile_ptr =
            s_config.profile_enabled ? &profile : NULL;
        const int64_t encode_start = esp_timer_get_time();
        bool ok = hb_la_encode_pair_word_rle_frame(
            item.data, item.len, frame, HB_LA_PRLE_PAIR_RAW_FRAME_BYTES,
            item.sequence, item.sequence * (uint64_t)item.len,
            &frame_len, &rle_mask, &raw_mask, profile_ptr);
        const uint32_t encode_us =
            (uint32_t)(esp_timer_get_time() - encode_start);
        if (!ok || frame_len == 0U ||
            frame_len > HB_LA_PRLE_PAIR_RAW_FRAME_BYTES) {
            xSemaphoreTake(s_state_lock, portMAX_DELAY);
            s_raw_released_blocks++;
            s_completed_blocks++;
            s_encode_overflow++;
            s_last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
            if (worker < HB_LA_PRLE_WORKER_COUNT) {
                s_worker_consumed_count[worker]++;
            }
            xSemaphoreGive(s_state_lock);
            continue;
        }
        hb_la_note_raw_released();
        uint32_t psram_us = 0U;
        esp_err_t dma_ret = hb_la_worker_append_frame(worker, frame,
                                                      frame_len, &psram_us);
        const uint32_t total_us =
            (uint32_t)(esp_timer_get_time() - total_start);
        hb_la_note_frame_result(worker, frame_len, item.len, rle_mask, raw_mask,
                                encode_us, psram_us, total_us, dma_ret,
                                profile_ptr);
    }
    uint32_t flush_us = 0U;
    (void)hb_la_worker_finalize_block(worker, HB_LA_PSRAM_BLOCK_FLAG_STOP,
                                      &flush_us);

    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (s_workers_active > 0U) {
        s_workers_active--;
    }
    s_worker_task[worker] = NULL;
    xSemaphoreGive(s_state_lock);
    vTaskDelete(NULL);
}

static void hb_la_encoder_reset_stats(void)
{
    s_stop_requested = false;
    s_raw_released_blocks = 0U;
    s_completed_blocks = 0U;
    s_workers_active = 0U;
    s_capture_elapsed_us = 0ULL;
    s_last_error = ESP_OK;
    s_last_rle_mask = 0U;
    s_last_raw_mask = 0U;
    s_last_frame_bytes = 0U;
    s_min_frame_bytes = 0U;
    s_max_frame_bytes = 0U;
    s_frame_bytes_total = 0ULL;
    s_frame_count = 0U;
    s_rle_frame_count = 0U;
    s_raw_frame_count = 0U;
    s_encode_overflow = 0U;
    s_psram_overflow = 0U;
    s_raw_bytes_encoded = 0ULL;
    s_bytes_written = 0ULL;
    s_encode_total_us = 0ULL;
    s_encode_max_us = 0U;
    s_total_total_us = 0ULL;
    s_total_max_us = 0U;
    s_psram_total_us = 0ULL;
    s_psram_max_us = 0U;
    s_dma2d_write_count = 0U;
    s_dma2d_last_error = 0U;
    s_psram_wrap_count = 0U;
    s_psram_write_index = 0U;
    s_psram_block_ready_count = 0U;
    s_psram_block_filling_count = 0U;
    s_psram_block_finalized_count = 0U;
    s_psram_block_header_write_count = 0U;
    s_psram_block_header_error_count = 0U;
    s_psram_block_frame_split_count = 0U;
    s_psram_block_padding_bytes = 0U;
    s_psram_block_overflow_count = 0U;
    s_psram_block_last_sequence_low = 0U;
    s_psram_block_last_payload_bytes = 0U;
    s_psram_full_stop_requested = 0U;
    s_psram_full_stop_reason = HB_LA_PRLE_FULL_STOP_REASON_NONE;
    s_psram_full_stop_threshold_blocks = 0U;
    s_psram_full_stop_free_count = 0U;
    s_psram_full_stop_ready_count = 0U;
    s_psram_full_stop_inflight_count = 0U;
    s_psram_full_stop_sequence_low = 0U;
    s_psram_full_stop_block_index = 0U;
    s_psram_next_sequence = 0ULL;
    s_usb_stream_active = false;
    s_usb_stream_ep_count = 0U;
    s_usb_stream_current_block = 0U;
    s_usb_stream_submit_count = 0U;
    s_usb_stream_complete_count = 0U;
    s_usb_stream_claim_fail_count = 0U;
    s_usb_stream_xfer_fail_count = 0U;
    s_usb_stream_stale_complete_count = 0U;
    s_usb_stream_cache_sync_count = 0U;
    s_usb_stream_cache_sync_total_us = 0ULL;
    s_usb_stream_cache_sync_max_us = 0U;
    s_usb_stream_last_error = 0U;
    s_usb_stream_bytes_submitted = 0ULL;
    s_usb_stream_bytes_completed = 0ULL;
    s_usb_stream_start_us = 0ULL;
    s_usb_stream_first_submit_us = 0ULL;
    memset(s_usb_stream_ep_in_flight, 0, sizeof(s_usb_stream_ep_in_flight));
    for (uint32_t i = 0; i < 2U; i++) {
        s_usb_stream_inflight_block[i] = UINT32_MAX;
        s_usb_stream_inflight_sequence[i] = UINT64_MAX;
        s_usb_stream_inflight_len[i] = 0U;
    }
    memset(s_worker_write_index, 0, sizeof(s_worker_write_index));
    memset(s_worker_payload_offset, 0, sizeof(s_worker_payload_offset));
    memset(s_worker_frame_count, 0, sizeof(s_worker_frame_count));
    memset(s_worker_block_flags, 0, sizeof(s_worker_block_flags));
    memset(s_worker_block_open, 0, sizeof(s_worker_block_open));
    for (uint32_t i = 0; i < HB_LA_PRLE_WORKER_COUNT; i++) {
        s_worker_open_block[i] = UINT32_MAX;
    }
    if (s_psram_block_state != NULL) {
        memset(s_psram_block_state, HB_LA_PSRAM_BLOCK_FREE, s_psram_block_count);
    }
    if (s_psram_block_sequence != NULL) {
        memset(s_psram_block_sequence, 0, sizeof(uint64_t) * s_psram_block_count);
    }
    if (s_psram_block_xfer_len != NULL) {
        memset(s_psram_block_xfer_len, 0, sizeof(uint32_t) * s_psram_block_count);
    }
    s_msync_total_us = 0ULL;
    s_msync_max_us = 0U;
    s_msync_count = 0U;
    s_last_entropy_raw_mask = 0U;
    s_last_user_raw_mask = 0U;
    s_entropy_precheck_count = 0U;
    s_entropy_precheck_raw_forced_count = 0U;
    s_entropy_precheck_rle_allowed_count = 0U;
    s_entropy_precheck_total_us = 0ULL;
    s_entropy_precheck_max_us = 0U;
    s_profile_pair_rle_emit_count = 0U;
    s_profile_pair_rle_emit_total_us = 0ULL;
    s_profile_pair_rle_emit_max_us = 0U;
    s_profile_pair_rle_abort_count = 0U;
    s_profile_pair_raw_emit_count = 0U;
    s_profile_pair_raw_emit_total_us = 0ULL;
    s_profile_pair_raw_emit_max_us = 0U;
    s_profile_pair_raw_entropy_count = 0U;
    s_profile_group_raw_fast_count = 0U;
    memset(s_worker_blocks, 0, sizeof(s_worker_blocks));
    memset(s_worker_total_us, 0, sizeof(s_worker_total_us));
    memset(s_worker_max_us, 0, sizeof(s_worker_max_us));
    memset(s_worker_encode_us, 0, sizeof(s_worker_encode_us));
    memset(s_worker_encode_max_us, 0, sizeof(s_worker_encode_max_us));
    memset(s_worker_route_count, 0, sizeof(s_worker_route_count));
    memset(s_worker_consumed_count, 0, sizeof(s_worker_consumed_count));
    memset(s_worker_queue_high_watermark, 0, sizeof(s_worker_queue_high_watermark));
}

static esp_err_t hb_la_encoder_alloc(void)
{
    for (uint32_t i = 0; i < HB_LA_PRLE_WORKER_COUNT; i++) {
        if (s_worker_q[i] == NULL) {
            s_worker_q[i] = xQueueCreate(HB_LA_RAW_BLOCK_COUNT,
                                         sizeof(hb_la_raw_work_item_t));
            ESP_RETURN_ON_FALSE(s_worker_q[i] != NULL, ESP_ERR_NO_MEM, TAG,
                                "no worker queue memory");
        }
        xQueueReset(s_worker_q[i]);
        if (s_worker_stage[i] == NULL) {
            s_worker_stage[i] =
                heap_caps_aligned_calloc(HB_LA_CACHE_LINE_BYTES, 1,
                                         HB_LA_PRLE_STAGE_BYTES,
                                         MALLOC_CAP_INTERNAL |
                                         MALLOC_CAP_DMA |
                                         MALLOC_CAP_8BIT);
            ESP_RETURN_ON_FALSE(s_worker_stage[i] != NULL, ESP_ERR_NO_MEM,
                                TAG, "no worker stage memory");
        }
        if (s_dma2d_tx_desc[i] == NULL) {
            s_dma2d_tx_desc[i] =
                heap_caps_aligned_calloc(HB_LA_CACHE_LINE_BYTES, 1,
                                         HB_LA_CACHE_LINE_BYTES,
                                         MALLOC_CAP_INTERNAL |
                                         MALLOC_CAP_DMA |
                                         MALLOC_CAP_8BIT);
        }
        if (s_dma2d_rx_desc[i] == NULL) {
            s_dma2d_rx_desc[i] =
                heap_caps_aligned_calloc(HB_LA_CACHE_LINE_BYTES, 1,
                                         HB_LA_CACHE_LINE_BYTES,
                                         MALLOC_CAP_INTERNAL |
                                         MALLOC_CAP_DMA |
                                         MALLOC_CAP_8BIT);
        }
        if (s_dma2d_transaction[i] == NULL) {
            s_dma2d_transaction[i] =
                heap_caps_calloc(1, sizeof(*s_dma2d_transaction[i]) +
                                 SIZEOF_DMA2D_TRANS_T,
                                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
        if (s_dma2d_done_sem[i] == NULL) {
            s_dma2d_done_sem[i] = xSemaphoreCreateBinary();
        }
        ESP_RETURN_ON_FALSE(s_dma2d_tx_desc[i] != NULL &&
                            s_dma2d_rx_desc[i] != NULL &&
                            s_dma2d_transaction[i] != NULL &&
                            s_dma2d_done_sem[i] != NULL,
                            ESP_ERR_NO_MEM, TAG,
                            "no worker DMA2D memory");
    }

    if (s_dma2d_pool == NULL) {
        dma2d_pool_config_t pool_config = {
            .pool_id = 0,
            .intr_priority = 0,
        };
        ESP_RETURN_ON_ERROR(dma2d_acquire_pool(&pool_config, &s_dma2d_pool),
                            TAG, "acquire DMA2D pool failed");
    }

    uint32_t psram_bytes = s_config.psram_bytes;
    if (psram_bytes == 0U) {
        psram_bytes = HB_LA_PRLE_DEFAULT_PSRAM_BYTES;
    }
    psram_bytes = hb_la_cache_sync_len(psram_bytes);
    uint32_t block_count = psram_bytes / HB_LA_PRLE_PSRAM_BLOCK_BYTES;
    ESP_RETURN_ON_FALSE(block_count >= HB_LA_PRLE_WORKER_COUNT, ESP_ERR_INVALID_ARG, TAG,
                        "PSRAM buffer too small");
    psram_bytes = block_count * HB_LA_PRLE_PSRAM_BLOCK_BYTES;
    if (s_psram == NULL || s_psram_bytes != psram_bytes) {
        heap_caps_free(s_psram);
        s_psram = heap_caps_aligned_alloc(HB_LA_CACHE_LINE_BYTES, psram_bytes,
                                          MALLOC_CAP_SPIRAM |
                                          MALLOC_CAP_8BIT);
        ESP_RETURN_ON_FALSE(s_psram != NULL, ESP_ERR_NO_MEM, TAG,
                            "no LA PSRAM ring memory");
        s_psram_bytes = psram_bytes;
    }
    if (s_psram_block_count != block_count) {
        heap_caps_free(s_psram_block_state);
        heap_caps_free(s_psram_block_sequence);
        heap_caps_free(s_psram_block_xfer_len);
        s_psram_block_state = NULL;
        s_psram_block_sequence = NULL;
        s_psram_block_xfer_len = NULL;
    }
    if (s_psram_block_state == NULL) {
        s_psram_block_state = heap_caps_calloc(block_count, sizeof(uint8_t),
                                               MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (s_psram_block_sequence == NULL) {
        s_psram_block_sequence = heap_caps_calloc(block_count, sizeof(uint64_t),
                                                  MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (s_psram_block_xfer_len == NULL) {
        s_psram_block_xfer_len = heap_caps_calloc(block_count, sizeof(uint32_t),
                                                  MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    ESP_RETURN_ON_FALSE(s_psram_block_state != NULL &&
                        s_psram_block_sequence != NULL &&
                        s_psram_block_xfer_len != NULL,
                        ESP_ERR_NO_MEM, TAG, "no LA PSRAM block state memory");
    s_psram_block_count = block_count;
    uint32_t base = 0U;
    uint32_t remaining = block_count;
    for (uint32_t i = 0; i < HB_LA_PRLE_WORKER_COUNT; i++) {
        uint32_t share = remaining / (HB_LA_PRLE_WORKER_COUNT - i);
        s_worker_block_start[i] = base;
        s_worker_block_count[i] = share;
        base += share;
        remaining -= share;
    }
    memset(s_psram, 0, s_psram_bytes);
    (void)esp_cache_msync(s_psram, s_psram_bytes,
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    return ESP_OK;
}

esp_err_t hb_la_encoder_init(void)
{
    if (s_state_lock == NULL) {
        s_state_lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s_state_lock != NULL, ESP_ERR_NO_MEM, TAG,
                            "no encoder mutex memory");
    }
    return ESP_OK;
}

esp_err_t hb_la_encoder_config(const hb_la_config_t *config)
{
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (config->active_channels < 2U ||
        config->active_channels > HB_LA_CHANNEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->map_error != 0U) {
        return (esp_err_t)config->map_error;
    }
    s_config = *config;
    if (s_config.sample_rate_hz == 0U) {
        s_config.sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (s_config.psram_bytes == 0U) {
        s_config.psram_bytes = HB_LA_PRLE_DEFAULT_PSRAM_BYTES;
    }
    s_config.raw_pair_mask &= (1UL << HB_LA_PAIR_COUNT) - 1UL;
    return ESP_OK;
}

esp_err_t hb_la_encoder_start(const hb_la_config_t *config)
{
    ESP_RETURN_ON_ERROR(hb_la_encoder_init(), TAG, "init encoder failed");
    if (config != NULL) {
        ESP_RETURN_ON_ERROR(hb_la_encoder_config(config), TAG,
                            "config encoder failed");
    }
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_RETURN_ON_ERROR(hb_la_encoder_alloc(), TAG, "alloc encoder failed");
    hb_la_encoder_reset_stats();
    s_worker_stop = false;
    s_active = true;
    s_start_us = (uint64_t)esp_timer_get_time();

    for (uint32_t i = 0; i < HB_LA_PRLE_WORKER_COUNT; i++) {
        char name[16];
        snprintf(name, sizeof(name), "la_enc%u", (unsigned)i);
        BaseType_t ok = xTaskCreatePinnedToCore(
            hb_la_encoder_worker, name, 8192, (void *)(uintptr_t)i,
            HB_LA_PRLE_WORKER_PRIORITY, &s_worker_task[i], (BaseType_t)(i & 1U));
        if (ok != pdPASS) {
            s_last_error = (uint32_t)ESP_ERR_NO_MEM;
            s_worker_stop = true;
            hb_la_encoder_stop(1000U);
            return ESP_ERR_NO_MEM;
        }
    }

    ESP_LOGI(TAG, "encoder started psram=%" PRIu32 " blocks=%" PRIu32
             " stage=%u", s_psram_bytes, s_psram_block_count,
             HB_LA_PRLE_STAGE_BYTES);
    return ESP_OK;
}

void hb_la_encoder_stop(uint32_t timeout_ms)
{
    s_active = false;
    s_worker_stop = true;
    uint32_t waited = 0U;
    while (waited < timeout_ms) {
        bool any = false;
        for (uint32_t i = 0; i < HB_LA_PRLE_WORKER_COUNT; i++) {
            if (s_worker_task[i] != NULL) {
                any = true;
                break;
            }
        }
        if (!any) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        waited++;
    }
    if (s_capture_elapsed_us == 0ULL && s_start_us != 0ULL) {
        uint64_t now = (uint64_t)esp_timer_get_time();
        if (now > s_start_us) {
            s_capture_elapsed_us = now - s_start_us;
        }
    }
}

void hb_la_encoder_release_capture(void)
{
    hb_la_encoder_stop(1000U);
    if (s_dma2d_pool != NULL) {
        (void)dma2d_release_pool(s_dma2d_pool);
        s_dma2d_pool = NULL;
    }
    for (uint32_t i = 0; i < HB_LA_PRLE_WORKER_COUNT; i++) {
        heap_caps_free(s_worker_stage[i]);
        s_worker_stage[i] = NULL;
        heap_caps_free(s_dma2d_tx_desc[i]);
        s_dma2d_tx_desc[i] = NULL;
        heap_caps_free(s_dma2d_rx_desc[i]);
        s_dma2d_rx_desc[i] = NULL;
        heap_caps_free(s_dma2d_transaction[i]);
        s_dma2d_transaction[i] = NULL;
        if (s_dma2d_done_sem[i] != NULL) {
            vSemaphoreDelete(s_dma2d_done_sem[i]);
            s_dma2d_done_sem[i] = NULL;
        }
        if (s_worker_q[i] != NULL) {
            vQueueDelete(s_worker_q[i]);
            s_worker_q[i] = NULL;
        }
    }
    heap_caps_free(s_psram);
    s_psram = NULL;
    s_psram_bytes = 0U;
    s_psram_block_count = 0U;
}

bool hb_la_encoder_submit_block_from_isr(const hb_la_raw_work_item_t *item,
                                         BaseType_t *hp_task_woken)
{
    if (item == NULL || item->data == NULL || item->len == 0U ||
        !s_active || s_stop_requested) {
        return false;
    }
    const uint32_t worker = item->sequence % HB_LA_PRLE_WORKER_COUNT;
    if (s_worker_q[worker] == NULL) {
        return false;
    }
    if (xQueueSendFromISR(s_worker_q[worker], item, hp_task_woken) != pdTRUE) {
        return false;
    }
    s_worker_route_count[worker]++;
    uint32_t pending = s_worker_route_count[worker] -
                       s_worker_consumed_count[worker];
    if (pending > s_worker_queue_high_watermark[worker]) {
        s_worker_queue_high_watermark[worker] = pending;
    }
    return true;
}

bool hb_la_encoder_submit_block(const hb_la_raw_work_item_t *item,
                                uint32_t timeout_ms)
{
    if (item == NULL || item->data == NULL || item->len == 0U ||
        !s_active || s_stop_requested) {
        return false;
    }
    const uint32_t worker = item->sequence % HB_LA_PRLE_WORKER_COUNT;
    if (s_worker_q[worker] == NULL) {
        return false;
    }
    if (xQueueSend(s_worker_q[worker], item, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return false;
    }
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_worker_route_count[worker]++;
    uint32_t pending = s_worker_route_count[worker] -
                       s_worker_consumed_count[worker];
    if (pending > s_worker_queue_high_watermark[worker]) {
        s_worker_queue_high_watermark[worker] = pending;
    }
    xSemaphoreGive(s_state_lock);
    return true;
}

uint32_t hb_la_encoder_completed_blocks(void)
{
    return s_raw_released_blocks;
}

bool hb_la_encoder_stop_requested(void)
{
    return s_stop_requested;
}

uint32_t hb_la_encoder_psram_free_blocks(void)
{
    if (s_state_lock == NULL) {
        return 0U;
    }
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    uint32_t occupied = s_psram_block_ready_count + s_psram_block_filling_count +
                        hb_la_usb_stream_inflight_count_locked();
    uint32_t free_blocks = s_psram_block_count > occupied ?
        s_psram_block_count - occupied : 0U;
    xSemaphoreGive(s_state_lock);
    return free_blocks;
}
void hb_la_encoder_note_capture_done(uint64_t elapsed_us)
{
    s_capture_elapsed_us = elapsed_us;
}

static uint8_t hb_la_usb_stream_ep_addr(uint32_t slot)
{
    return slot == 0U ? HBPROBE_LA_EP_IN0 : HBPROBE_LA_EP_IN1;
}

static int hb_la_usb_stream_ep_slot(uint8_t ep_addr)
{
    if (ep_addr == HBPROBE_LA_EP_IN0) {
        return 0;
    }
    if (ep_addr == HBPROBE_LA_EP_IN1) {
        return 1;
    }
    return -1;
}

static bool hb_la_usb_stream_take_ready(uint32_t slot, uint32_t *block_out,
                                        uint32_t *len_out, uint64_t *seq_out)
{
    if (block_out == NULL || len_out == NULL || seq_out == NULL) {
        return false;
    }
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (!s_usb_stream_active || slot >= s_usb_stream_ep_count ||
        s_usb_stream_ep_in_flight[slot] || s_psram_block_state == NULL ||
        s_psram_block_count == 0U || s_psram_block_ready_count == 0U) {
        xSemaphoreGive(s_state_lock);
        return false;
    }
    uint32_t best_block = UINT32_MAX;
    uint64_t best_sequence = UINT64_MAX;
    for (uint32_t i = 0; i < s_psram_block_count; i++) {
        if (s_psram_block_state[i] != HB_LA_PSRAM_BLOCK_READY) {
            continue;
        }
        uint32_t len = s_psram_block_xfer_len[i];
        if (len < HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES ||
            len > HB_LA_PRLE_PSRAM_BLOCK_BYTES) {
            s_psram_block_header_error_count++;
            continue;
        }
        uint64_t sequence = s_psram_block_sequence[i];
        if (best_block == UINT32_MAX || sequence < best_sequence) {
            best_block = i;
            best_sequence = sequence;
        }
    }
    if (best_block != UINT32_MAX) {
        uint32_t len = s_psram_block_xfer_len[best_block];
        s_psram_block_state[best_block] = HB_LA_PSRAM_BLOCK_IN_FLIGHT;
        if (s_psram_block_ready_count > 0U) {
            s_psram_block_ready_count--;
        }
        s_usb_stream_ep_in_flight[slot] = true;
        s_usb_stream_inflight_block[slot] = best_block;
        s_usb_stream_inflight_sequence[slot] = best_sequence;
        s_usb_stream_inflight_len[slot] = len;
        s_usb_stream_current_block = (best_block + 1U) % s_psram_block_count;
        *block_out = best_block;
        *len_out = len;
        *seq_out = best_sequence;
        xSemaphoreGive(s_state_lock);
        return true;
    }
    xSemaphoreGive(s_state_lock);
    return false;
}

static void hb_la_usb_stream_requeue(uint32_t slot, uint32_t block)
{
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (slot < 2U) {
        s_usb_stream_ep_in_flight[slot] = false;
        s_usb_stream_inflight_block[slot] = UINT32_MAX;
        s_usb_stream_inflight_sequence[slot] = UINT64_MAX;
        s_usb_stream_inflight_len[slot] = 0U;
    }
    if (block < s_psram_block_count && s_psram_block_state != NULL &&
        s_psram_block_state[block] == HB_LA_PSRAM_BLOCK_IN_FLIGHT) {
        s_psram_block_state[block] = HB_LA_PSRAM_BLOCK_READY;
        s_psram_block_ready_count++;
    }
    xSemaphoreGive(s_state_lock);
}

static void hb_la_usb_stream_kick(void)
{
    for (uint32_t slot = 0; slot < 2U; slot++) {
        xSemaphoreTake(s_state_lock, portMAX_DELAY);
        bool can_submit = s_usb_stream_active && slot < s_usb_stream_ep_count &&
                          !s_usb_stream_ep_in_flight[slot];
        xSemaphoreGive(s_state_lock);
        if (!can_submit) {
            continue;
        }

        uint32_t block = UINT32_MAX;
        uint32_t len = 0U;
        uint64_t sequence = UINT64_MAX;
        if (!hb_la_usb_stream_take_ready(slot, &block, &len, &sequence)) {
            continue;
        }
        uint8_t *ptr = hb_la_psram_block_ptr(block);
        uint8_t ep = hb_la_usb_stream_ep_addr(slot);
        if (ptr == NULL) {
            hb_la_usb_stream_requeue(slot, block);
            continue;
        }
        const int64_t sync_start = esp_timer_get_time();
        (void)esp_cache_msync(ptr, hb_la_cache_sync_len(len),
                              ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                              ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        uint32_t sync_us = (uint32_t)(esp_timer_get_time() - sync_start);
        xSemaphoreTake(s_state_lock, portMAX_DELAY);
        s_usb_stream_cache_sync_count++;
        s_usb_stream_cache_sync_total_us += sync_us;
        if (sync_us > s_usb_stream_cache_sync_max_us) {
            s_usb_stream_cache_sync_max_us = sync_us;
        }
        xSemaphoreGive(s_state_lock);

        if (!usbd_edpt_claim(0, ep)) {
            xSemaphoreTake(s_state_lock, portMAX_DELAY);
            s_usb_stream_claim_fail_count++;
            s_usb_stream_last_error = (uint32_t)ESP_ERR_TIMEOUT;
            xSemaphoreGive(s_state_lock);
            hb_la_usb_stream_requeue(slot, block);
            continue;
        }
        if (!usbd_edpt_xfer(0, ep, ptr, len)) {
            usbd_edpt_release(0, ep);
            xSemaphoreTake(s_state_lock, portMAX_DELAY);
            s_usb_stream_xfer_fail_count++;
            s_usb_stream_last_error = (uint32_t)ESP_FAIL;
            xSemaphoreGive(s_state_lock);
            hb_la_usb_stream_requeue(slot, block);
            continue;
        }
        xSemaphoreTake(s_state_lock, portMAX_DELAY);
        s_usb_stream_submit_count++;
        s_usb_stream_bytes_submitted += len;
        if (s_usb_stream_first_submit_us == 0ULL) {
            s_usb_stream_first_submit_us = (uint64_t)esp_timer_get_time();
        }
        xSemaphoreGive(s_state_lock);
    }
}

esp_err_t hb_la_encoder_usb_stream_start(uint32_t ep_count)
{
    ESP_RETURN_ON_ERROR(hb_la_encoder_init(), TAG, "init encoder failed");
    if (ep_count == 0U) {
        ep_count = 1U;
    }
    if (ep_count > 2U) {
        ep_count = 2U;
    }
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    /* Stop keeps the owner until every old endpoint completion is drained. */
    if (s_usb_stream_active ||
        hb_la_usb_stream_inflight_count_locked() != 0U ||
        !hbprobe_usb_stream_owner_try_acquire(
            HBPROBE_USB_STREAM_OWNER_LA_PRLE)) {
        xSemaphoreGive(s_state_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_usb_stream_ep_count = ep_count;
    s_usb_stream_active = true;
    s_usb_stream_start_us = (uint64_t)esp_timer_get_time();
    s_usb_stream_last_error = ESP_OK;
    xSemaphoreGive(s_state_lock);
    hb_la_usb_stream_kick();
    return ESP_OK;
}

void hb_la_encoder_usb_stream_stop(void)
{
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_usb_stream_active = false;
    const bool release_owner =
        hb_la_usb_stream_inflight_count_locked() == 0U;
    xSemaphoreGive(s_state_lock);
    if (release_owner) {
        hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_LA_PRLE);
    }
}

void hb_la_encoder_usb_stream_reset(void)
{
    if (s_state_lock == NULL) {
        hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_LA_PRLE);
        return;
    }
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_usb_stream_active = false;
    for (uint32_t slot = 0; slot < 2U; slot++) {
        const uint32_t block = s_usb_stream_inflight_block[slot];
        if (s_usb_stream_ep_in_flight[slot] && block < s_psram_block_count &&
            s_psram_block_state != NULL &&
            s_psram_block_state[block] == HB_LA_PSRAM_BLOCK_IN_FLIGHT) {
            s_psram_block_state[block] = HB_LA_PSRAM_BLOCK_READY;
            s_psram_block_ready_count++;
        }
        s_usb_stream_ep_in_flight[slot] = false;
        s_usb_stream_inflight_block[slot] = UINT32_MAX;
        s_usb_stream_inflight_sequence[slot] = UINT64_MAX;
        s_usb_stream_inflight_len[slot] = 0U;
    }
    xSemaphoreGive(s_state_lock);
    hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_LA_PRLE);
}

bool hb_la_encoder_usb_in_complete(uint8_t ep_addr, uint32_t xferred_bytes)
{
    int slot_i = hb_la_usb_stream_ep_slot(ep_addr);
    if (slot_i < 0) {
        return false;
    }
    uint32_t slot = (uint32_t)slot_i;
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (slot >= 2U || !s_usb_stream_ep_in_flight[slot]) {
        s_usb_stream_stale_complete_count++;
        xSemaphoreGive(s_state_lock);
        return s_usb_stream_active;
    }
    uint32_t block = s_usb_stream_inflight_block[slot];
    s_usb_stream_ep_in_flight[slot] = false;
    s_usb_stream_inflight_block[slot] = UINT32_MAX;
    s_usb_stream_inflight_sequence[slot] = UINT64_MAX;
    s_usb_stream_inflight_len[slot] = 0U;
    s_usb_stream_complete_count++;
    s_usb_stream_bytes_completed += xferred_bytes;
    if (block < s_psram_block_count && s_psram_block_state != NULL &&
        s_psram_block_state[block] == HB_LA_PSRAM_BLOCK_IN_FLIGHT) {
        s_psram_block_state[block] = HB_LA_PSRAM_BLOCK_FREE;
        s_psram_block_xfer_len[block] = 0U;
    } else {
        s_usb_stream_stale_complete_count++;
    }
    bool active = s_usb_stream_active;
    const bool release_owner =
        !active && hb_la_usb_stream_inflight_count_locked() == 0U;
    xSemaphoreGive(s_state_lock);
    if (release_owner) {
        hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_LA_PRLE);
    }
    if (active) {
        hb_la_usb_stream_kick();
    }
    return true;
}

void hb_la_encoder_get_info(hbprobe_la_prle_bench_info_t *info,
                            const hb_la_input_stats_t *input_stats)
{
    if (info == NULL) {
        return;
    }
    hb_la_input_stats_t input = { 0 };
    if (input_stats != NULL) {
        input = *input_stats;
    }

    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    uint64_t elapsed_us = s_capture_elapsed_us;
    if (elapsed_us == 0ULL && s_start_us != 0ULL) {
        uint64_t now = (uint64_t)esp_timer_get_time();
        if (now > s_start_us) {
            elapsed_us = now - s_start_us;
        }
    }
    const uint32_t frame_count = s_frame_count;
    const uint32_t dma_count = s_dma2d_write_count;
    const uint32_t completed = s_completed_blocks;

    memset(info, 0, sizeof(*info));
    info->magic = HB_LA_PRLE_BENCH_MAGIC;
    info->version = HB_LA_VERSION;
    info->active = s_active ? 1U : 0U;
    info->done = !s_active && s_start_us != 0ULL ? 1U : 0U;
    info->sample_rate_hz = s_config.sample_rate_hz;
    info->active_channels = s_config.active_channels;
    info->channel_mask = s_config.valid_logical_mask;
    info->rx_bytes = HB_LA_RAW_BLOCK_BYTES;
    info->raw_block_bytes = HB_LA_RAW_BLOCK_BYTES;
    info->raw_block_count = input.direct_block_count ?
        input.direct_block_count : HB_LA_RAW_BLOCK_COUNT;
    info->psram_buffer_bytes = s_psram_bytes;
    info->psram_write_offset = s_psram_write_index * HB_LA_PRLE_PSRAM_BLOCK_BYTES;
    info->psram_wrap_count = s_psram_wrap_count;
    info->psram_segment_bytes = HB_LA_PRLE_PSRAM_BLOCK_BYTES;
    info->psram_segment_count = s_psram_block_count;
    info->psram_segment_index = s_psram_write_index;
    info->direct_mode = HB_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK;
    info->direct_payload_bytes = input.direct_payload_bytes ?
        input.direct_payload_bytes : (HB_LA_RAW_BLOCK_BYTES * HB_LA_RAW_BLOCK_COUNT);
    info->direct_block_bytes = HB_LA_RAW_BLOCK_BYTES;
    info->direct_block_count = input.direct_block_count ?
        input.direct_block_count : HB_LA_RAW_BLOCK_COUNT;
    info->direct_completed_blocks = input.direct_completed_blocks;
    info->direct_encoded_blocks = completed;
    info->direct_overwrite_risk_count = input.direct_overwrite_risk_count;
    info->direct_edata_out_of_range_count = input.direct_edata_out_of_range_count;
    info->direct_origin_valid = input.direct_origin_valid;
    info->direct_origin_offset = input.direct_origin_offset;
    info->direct_last_submit_offset = input.direct_last_submit_offset;
    info->dma2d_write_count = dma_count;
    info->dma2d_write_avg_us = dma_count ?
        (uint32_t)(s_psram_total_us / dma_count) : 0U;
    info->dma2d_write_max_us = s_psram_max_us;
    info->dma2d_last_error = s_dma2d_last_error;
    info->partial_callback_count = input.partial_callback_count;
    info->partial_min_bytes = input.partial_min_bytes;
    info->partial_avg_bytes = input.partial_callback_count ?
        (uint32_t)(input.partial_total_bytes / input.partial_callback_count) : 0U;
    info->partial_max_bytes = input.partial_max_bytes;
    info->raw_queue_high_watermark = input.raw_queue_high_watermark;
    info->raw_overflow = input.raw_overflow;
    info->encode_overflow = s_encode_overflow;
    info->psram_overflow = s_psram_overflow;
    info->frame_count = frame_count;
    info->rle_frame_count = s_rle_frame_count;
    info->raw_frame_count = s_raw_frame_count;
    info->last_rle_mask = s_last_rle_mask;
    info->last_raw_mask = s_last_raw_mask;
    info->last_frame_bytes = s_last_frame_bytes;
    info->min_frame_bytes = s_min_frame_bytes;
    info->avg_frame_bytes = frame_count ?
        (uint32_t)(s_frame_bytes_total / frame_count) : 0U;
    info->max_frame_bytes = s_max_frame_bytes;
    info->compression_ratio_x1000 = s_bytes_written ?
        (uint32_t)((s_raw_bytes_encoded * 1000ULL) / s_bytes_written) : 0U;
    info->encode_avg_us = frame_count ?
        (uint32_t)(s_encode_total_us / frame_count) : 0U;
    info->encode_max_us = s_encode_max_us;
    info->psram_write_avg_us = frame_count ?
        (uint32_t)(s_psram_total_us / frame_count) : 0U;
    info->psram_write_max_us = s_psram_max_us;
    info->total_avg_us = frame_count ?
        (uint32_t)(s_total_total_us / frame_count) : 0U;
    info->total_max_us = s_total_max_us;
    info->capture_elapsed_us =
        elapsed_us > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed_us;
    info->stop_requested = s_stop_requested ? 1U : 0U;
    info->stop_completed = !s_active && s_start_us != 0ULL ? 1U : 0U;
    info->last_error = s_last_error;
    info->internal_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    info->internal_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    info->psram_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    info->psram_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    info->psram_block_bytes = HB_LA_PRLE_PSRAM_BLOCK_BYTES;
    info->psram_block_header_bytes = HB_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    info->psram_block_payload_bytes = HB_LA_PRLE_PSRAM_BLOCK_PAYLOAD_BYTES;
    info->psram_block_count = s_psram_block_count;
    info->psram_block_write_index = s_psram_write_index;
    info->psram_block_ready_count = s_psram_block_ready_count;
    uint32_t stream_inflight = hb_la_usb_stream_inflight_count_locked();
    uint32_t occupied = s_psram_block_ready_count + s_psram_block_filling_count + stream_inflight;
    info->psram_block_free_count =
        s_psram_block_count > occupied ? s_psram_block_count - occupied : 0U;
    info->psram_block_filling = s_psram_block_filling_count;
    info->psram_block_finalized_count = s_psram_block_finalized_count;
    info->psram_block_header_write_count = s_psram_block_header_write_count;
    info->psram_block_header_error_count = s_psram_block_header_error_count;
    info->psram_block_frame_split_count = s_psram_block_frame_split_count;
    info->psram_block_padding_bytes = s_psram_block_padding_bytes;
    info->psram_block_overflow_count = s_psram_block_overflow_count;
    info->psram_block_last_sequence_low = s_psram_block_last_sequence_low;
    info->psram_block_last_payload_bytes = s_psram_block_last_payload_bytes;
    info->psram_full_stop_requested = s_psram_full_stop_requested;
    info->psram_full_stop_reason = s_psram_full_stop_reason;
    info->psram_full_stop_threshold_blocks = s_psram_full_stop_threshold_blocks;
    info->psram_full_stop_free_count = s_psram_full_stop_free_count;
    info->psram_full_stop_ready_count = s_psram_full_stop_ready_count;
    info->psram_full_stop_inflight_count = s_psram_full_stop_inflight_count;
    info->psram_full_stop_sequence_low = s_psram_full_stop_sequence_low;
    info->psram_full_stop_block_index = s_psram_full_stop_block_index;
    if (info->psram_full_stop_requested == 0U &&
        input.full_stop_reason != HB_LA_PRLE_FULL_STOP_REASON_NONE) {
        info->psram_full_stop_requested = 1U;
        info->psram_full_stop_reason = input.full_stop_reason;
        info->psram_full_stop_threshold_blocks =
            input.full_stop_threshold_blocks;
        info->psram_full_stop_free_count = input.full_stop_pending_blocks;
        info->psram_full_stop_ready_count = s_psram_block_ready_count;
        info->psram_full_stop_inflight_count = stream_inflight;
        info->psram_full_stop_sequence_low =
            s_psram_block_finalized_count ? s_psram_block_last_sequence_low : 0U;
        info->psram_full_stop_block_index = s_psram_write_index;
    }
    info->usb_stream_active = s_usb_stream_active ? 1U : 0U;
    info->usb_stream_ep_count = s_usb_stream_ep_count;
    info->usb_stream_ready_count = s_psram_block_ready_count;
    info->usb_stream_inflight_count = stream_inflight;
    info->usb_stream_submit_count = s_usb_stream_submit_count;
    info->usb_stream_complete_count = s_usb_stream_complete_count;
    info->usb_stream_claim_fail_count = s_usb_stream_claim_fail_count;
    info->usb_stream_xfer_fail_count = s_usb_stream_xfer_fail_count;
    info->usb_stream_stale_complete_count = s_usb_stream_stale_complete_count;
    info->usb_stream_inflight_mask = hb_la_usb_stream_inflight_mask_locked();
    info->usb_stream_current_block = s_usb_stream_current_block;
    info->usb_stream_block_bytes = HB_LA_PRLE_PSRAM_BLOCK_BYTES;
    info->usb_stream_cache_sync_count = s_usb_stream_cache_sync_count;
    info->usb_stream_cache_sync_avg_us = s_usb_stream_cache_sync_count ?
        (uint32_t)(s_usb_stream_cache_sync_total_us / s_usb_stream_cache_sync_count) : 0U;
    info->usb_stream_cache_sync_max_us = s_usb_stream_cache_sync_max_us;
    info->usb_stream_last_error = s_usb_stream_last_error;
    info->prle_seq_ready_count = s_psram_block_finalized_count;
    info->prle_seq_ready_first_low = 0U;
    info->prle_seq_ready_last_low = s_psram_block_finalized_count ?
        s_psram_block_last_sequence_low : 0U;
    info->prle_seq_submit_count = s_usb_stream_submit_count;
    info->prle_seq_submit_first_low = 0U;
    info->prle_seq_submit_last_low = s_usb_stream_submit_count ?
        s_usb_stream_submit_count - 1U : 0U;
    info->prle_seq_complete_count = s_usb_stream_complete_count;
    info->prle_seq_complete_first_low = 0U;
    info->prle_seq_complete_last_low = s_usb_stream_complete_count ?
        s_usb_stream_complete_count - 1U : 0U;
    info->usb_stream_inflight_seq0_low =
        s_usb_stream_inflight_sequence[0] == UINT64_MAX ? UINT32_MAX :
        (uint32_t)s_usb_stream_inflight_sequence[0];
    info->usb_stream_inflight_seq1_low =
        s_usb_stream_inflight_sequence[1] == UINT64_MAX ? UINT32_MAX :
        (uint32_t)s_usb_stream_inflight_sequence[1];
    info->usb_stream_bytes_submitted = s_usb_stream_bytes_submitted;
    info->usb_stream_bytes_completed = s_usb_stream_bytes_completed;
    uint64_t stream_elapsed_us = 0ULL;
    uint64_t stream_start_us = s_usb_stream_first_submit_us ?
        s_usb_stream_first_submit_us : s_usb_stream_start_us;
    if (stream_start_us != 0ULL) {
        uint64_t now = (uint64_t)esp_timer_get_time();
        if (now > stream_start_us) {
            stream_elapsed_us = now - stream_start_us;
        }
    }
    info->usb_stream_bytes_per_sec = hb_la_rate_u32(s_usb_stream_bytes_completed,
                                                    stream_elapsed_us);
    info->entropy_precheck_sample_words = HB_LA_PRLE_ENTROPY_SAMPLE_WORDS;
    info->entropy_precheck_ratio_num = HB_LA_PRLE_ENTROPY_RAW_RATIO_NUM;
    info->entropy_precheck_ratio_den = HB_LA_PRLE_ENTROPY_RAW_RATIO_DEN;
    info->entropy_precheck_count = s_entropy_precheck_count;
    info->entropy_precheck_raw_forced_count =
        s_entropy_precheck_raw_forced_count;
    info->entropy_precheck_rle_allowed_count =
        s_entropy_precheck_rle_allowed_count;
    info->entropy_precheck_avg_us = s_entropy_precheck_count ?
        (uint32_t)(s_entropy_precheck_total_us / s_entropy_precheck_count) : 0U;
    info->entropy_precheck_max_us = s_entropy_precheck_max_us;
    info->profile_pair_rle_emit_count = s_profile_pair_rle_emit_count;
    info->profile_pair_rle_emit_avg_us = s_profile_pair_rle_emit_count ?
        (uint32_t)(s_profile_pair_rle_emit_total_us /
                   s_profile_pair_rle_emit_count) : 0U;
    info->profile_pair_rle_emit_max_us = s_profile_pair_rle_emit_max_us;
    info->profile_pair_rle_abort_count = s_profile_pair_rle_abort_count;
    info->profile_pair_raw_emit_count = s_profile_pair_raw_emit_count;
    info->profile_pair_raw_emit_avg_us = s_profile_pair_raw_emit_count ?
        (uint32_t)(s_profile_pair_raw_emit_total_us /
                   s_profile_pair_raw_emit_count) : 0U;
    info->profile_pair_raw_emit_max_us = s_profile_pair_raw_emit_max_us;
    info->profile_pair_raw_entropy_count = s_profile_pair_raw_entropy_count;
    info->profile_group_raw_fast_count = s_profile_group_raw_fast_count;
    info->direct_block_worker_count = HB_LA_PRLE_WORKER_COUNT;
    info->direct_block_worker0_blocks = s_worker_blocks[0];
    info->direct_block_worker1_blocks = s_worker_blocks[1];
    info->direct_block_worker0_avg_us = s_worker_blocks[0] ?
        (uint32_t)(s_worker_total_us[0] / s_worker_blocks[0]) : 0U;
    info->direct_block_worker0_max_us = s_worker_max_us[0];
    info->direct_block_worker1_avg_us = s_worker_blocks[1] ?
        (uint32_t)(s_worker_total_us[1] / s_worker_blocks[1]) : 0U;
    info->direct_block_worker1_max_us = s_worker_max_us[1];
    info->direct_block_worker0_encode_avg_us = s_worker_blocks[0] ?
        (uint32_t)(s_worker_encode_us[0] / s_worker_blocks[0]) : 0U;
    info->direct_block_worker0_encode_max_us = s_worker_encode_max_us[0];
    info->direct_block_worker1_encode_avg_us = s_worker_blocks[1] ?
        (uint32_t)(s_worker_encode_us[1] / s_worker_blocks[1]) : 0U;
    info->direct_block_worker1_encode_max_us = s_worker_encode_max_us[1];
    info->direct_block_psram_count = dma_count;
    info->direct_block_psram_avg_us = dma_count ?
        (uint32_t)(s_psram_total_us / dma_count) : 0U;
    info->direct_block_psram_max_us = s_psram_max_us;
    info->direct_block_msync_avg_us = s_msync_count ?
        (uint32_t)(s_msync_total_us / s_msync_count) : 0U;
    info->direct_block_msync_max_us = s_msync_max_us;
    info->direct_block_frame_count = frame_count;
    info->direct_block_worker_active_count = s_workers_active;
    info->direct_block_worker0_routed = s_worker_route_count[0];
    info->direct_block_worker1_routed = s_worker_route_count[1];
    info->direct_block_worker0_consumed = s_worker_consumed_count[0];
    info->direct_block_worker1_consumed = s_worker_consumed_count[1];
    info->direct_block_worker0_pending =
        s_worker_route_count[0] - s_worker_consumed_count[0];
    info->direct_block_worker1_pending =
        s_worker_route_count[1] - s_worker_consumed_count[1];
    info->direct_block_worker0_queue_high_watermark =
        s_worker_queue_high_watermark[0];
    info->direct_block_worker1_queue_high_watermark =
        s_worker_queue_high_watermark[1];
    info->pair_policy_raw_mask = s_config.raw_pair_mask;
    info->pair_policy_mix_mask =
        ((1UL << ((s_config.active_channels + 1U) / 2U)) - 1UL) &
        ~s_config.raw_pair_mask;
    info->last_entropy_raw_mask = s_last_entropy_raw_mask;
    info->last_user_raw_mask = s_last_user_raw_mask;
    info->target_bytes = s_config.target_bytes;
    info->bytes_observed = input.bytes_observed;
    info->raw_bytes_encoded = s_raw_bytes_encoded;
    info->bytes_written = s_bytes_written;
    info->observed_bytes_per_sec = hb_la_rate_u32(input.bytes_observed,
                                                   elapsed_us);
    info->encoded_bytes_per_sec = hb_la_rate_u32(s_raw_bytes_encoded,
                                                  elapsed_us);
    info->written_bytes_per_sec = hb_la_rate_u32(s_bytes_written,
                                                  elapsed_us);
    xSemaphoreGive(s_state_lock);
}

uint32_t hb_la_encoder_read_psram(uint32_t offset, uint8_t *dst, uint32_t len)
{
    if (dst == NULL || s_psram == NULL || offset >= s_psram_bytes) {
        return 0U;
    }
    uint32_t remaining = s_psram_bytes - offset;
    if (len > remaining) {
        len = remaining;
    }
    if (len == 0U) {
        return 0U;
    }
    (void)esp_cache_msync(s_psram + offset, hb_la_cache_sync_len(len),
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    memcpy(dst, s_psram + offset, len);
    return len;
}
