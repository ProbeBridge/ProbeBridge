#include "hb_la_internal.h"
#include "hb_la_pinmap.h"

/* Debug-only standalone PARLIO RX -> BitScrambler capture bench. */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/bitscrambler.h"
#include "driver/gpio.h"
#include "driver/parlio_rx.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/bitscrambler_peri_select.h"
#include "soc/bitscrambler_reg.h"
#include "soc/soc.h"

static const char *TAG = "hb_la_bss_standalone_debug";

#define HB_LA_BS_STANDALONE_DEBUG_DEFAULT_SAMPLES 65536U
#define HB_LA_BS_STANDALONE_DEBUG_MAX_SAMPLES 65536U
#define HB_LA_BS_STANDALONE_DEBUG_BYTES_PER_SAMPLE 2U
#define HB_LA_BS_STANDALONE_DEBUG_GUARD_BYTES (64U * 1024U)
#define HB_LA_BS_STANDALONE_DEBUG_EOF_BYTES HB_LA_RAW_BLOCK_BYTES

#define HB_LA_BS_STANDALONE_DEBUG_PROGRAM_BYTES 192U
#define HB_LA_BS_IN_LOW 94U
#define HB_LA_BS_READ_NONE 0U
#define HB_LA_BS_READ_32 3U
#define HB_LA_BS_WRITE_NONE 0U
#define HB_LA_BS_WRITE_32 3U
#define HB_LA_BS_OPCODE_NOP 0x00C00000UL
#define HB_LA_BS_OPCODE_JMP_LOOP 0x0001005FUL
#define HB_LA_BSS_START_ORDER_CURRENT 0U
#define HB_LA_BSS_START_ORDER_LEGACY 1U
#define HB_LA_BSS_PROGRAM_PIPELINE 0U
#define HB_LA_BSS_PROGRAM_EXPLICIT_READ 1U
#define HB_LA_BSS_EOF_DOWNSTREAM 0U
#define HB_LA_BSS_EOF_UPSTREAM 1U
#define HB_LA_BSS_READ_FIXED 0U
#define HB_LA_BSS_READ_COMPACT 1U
#define HB_LA_BSS_READ_PARTIAL_LOG 2U
#define HB_LA_BSS_PARTIAL_LOG_CAP 128U


static parlio_rx_unit_handle_t s_rx_unit;
static parlio_rx_delimiter_handle_t s_rx_delimiter;
static bitscrambler_handle_t s_rx_bitscrambler;
static TaskHandle_t s_stop_task;
static uint8_t *s_payload;
static uint8_t *s_compact_payload;
static uint32_t s_payload_bytes;
static uint32_t s_compact_payload_bytes;
static uint8_t s_program[HB_LA_BS_STANDALONE_DEBUG_PROGRAM_BYTES];

static uint32_t s_sample_count = HB_LA_BS_STANDALONE_DEBUG_DEFAULT_SAMPLES;
static uint32_t s_sample_rate_hz = 1000000U;
static uint32_t s_rx_clk_gpio = HB_LA_DEFAULT_RX_CLK_IN_GPIO;
static uint32_t s_sample_edge = HB_LA_RX_SAMPLE_EDGE_NEG;
static uint32_t s_requested_enabled_mask = HB_LA_DEFAULT_CHANNEL_MASK;
static uint32_t s_requested_raw_mask = HB_LA_DEFAULT_CHANNEL_MASK;
static uint32_t s_start_order = HB_LA_BSS_START_ORDER_CURRENT;
static uint32_t s_program_shape = HB_LA_BSS_PROGRAM_PIPELINE;
static uint32_t s_program_prefetch = 1U;
static uint32_t s_program_eof_on = HB_LA_BSS_EOF_DOWNSTREAM;
static uint32_t s_program_trailing_bits;
static uint32_t s_eof_bytes = HB_LA_BS_STANDALONE_DEBUG_EOF_BYTES;
static uint32_t s_program_bytes;
static uint32_t s_read_mode = HB_LA_BSS_READ_FIXED;
static uint32_t s_compact_enabled;
static uint32_t s_resolved_enabled_mask;
static uint32_t s_resolved_raw_mask;
static uint32_t s_valid_logical_mask;
static uint32_t s_padding_logical_mask;
static uint32_t s_active_channels;
static uint32_t s_raw_pair_mask;
static uint32_t s_map_version;
static uint32_t s_map_error;
static uint8_t s_logical_to_physical[HB_LA_CHANNEL_COUNT];
static uint8_t s_physical_to_logical[HB_LA_CHANNEL_COUNT];

static volatile bool s_active;
static volatile bool s_done;
static volatile bool s_stop_requested;
static volatile uint32_t s_captured_bytes;
static volatile uint32_t s_compact_bytes;
static volatile uint32_t s_overflow;
static volatile uint32_t s_last_error;
static volatile uint64_t s_bytes_observed;
static volatile uint32_t s_partial_callback_count;
static volatile uint32_t s_partial_min_bytes;
static volatile uint32_t s_partial_max_bytes;
static volatile uint32_t s_partial_log_count;
static volatile uint32_t s_partial_log_overflow;
static uint32_t s_partial_log_offset[HB_LA_BSS_PARTIAL_LOG_CAP];
static uint32_t s_partial_log_len[HB_LA_BSS_PARTIAL_LOG_CAP];
static uint32_t s_partial_log_observed_before[HB_LA_BSS_PARTIAL_LOG_CAP];
static uint8_t s_partial_log_blob[HB_LA_BSS_PARTIAL_LOG_CAP * 12U];
static volatile uint32_t s_bs_rx_ctrl_after_load;
static volatile uint32_t s_bs_rx_state_after_load;
static volatile uint32_t s_bs_rx_ctrl_after_reset;
static volatile uint32_t s_bs_rx_state_after_reset;
static volatile uint32_t s_bs_rx_ctrl_after_start;
static volatile uint32_t s_bs_rx_state_after_start;
static volatile uint32_t s_bs_rx_ctrl_last_partial;
static volatile uint32_t s_bs_rx_state_last_partial;
static volatile uint32_t s_bs_rx_ctrl_at_stop;
static volatile uint32_t s_bs_rx_state_at_stop;
static volatile uint32_t s_bs_rx_tail_bits;
static volatile uint32_t s_bs_rx_eof_get_cnt_last;
static volatile uint32_t s_bs_rx_eof_overload_seen;

static uint32_t hb_la_bss_standalone_debug_target_bytes(void)
{
    return s_sample_count * HB_LA_BS_STANDALONE_DEBUG_BYTES_PER_SAMPLE;
}

static uint32_t hb_la_bss_standalone_debug_buffer_bytes(void)
{
    return hb_la_cache_sync_len(hb_la_bss_standalone_debug_target_bytes() +
                                HB_LA_BS_STANDALONE_DEBUG_GUARD_BYTES);
}

static uint32_t IRAM_ATTR hb_la_bss_standalone_debug_rx_ctrl(void)
{
    return REG_READ(BITSCRAMBLER_RX_CTRL_REG);
}

static uint32_t IRAM_ATTR hb_la_bss_standalone_debug_rx_state(void)
{
    return REG_READ(BITSCRAMBLER_RX_STATE_REG);
}

static uint32_t IRAM_ATTR hb_la_bss_standalone_debug_rx_eof_get_cnt(uint32_t state)
{
    return (state >> BITSCRAMBLER_RX_EOF_GET_CNT_S) &
        BITSCRAMBLER_RX_EOF_GET_CNT_V;
}

static bool IRAM_ATTR hb_la_bss_standalone_debug_rx_eof_overload(uint32_t state)
{
    return ((state >> BITSCRAMBLER_RX_EOF_OVERLOAD_S) & 1U) != 0U;
}

static void hb_la_bss_standalone_debug_reset_bs_snapshots(void)
{
    s_bs_rx_ctrl_after_load = 0U;
    s_bs_rx_state_after_load = 0U;
    s_bs_rx_ctrl_after_reset = 0U;
    s_bs_rx_state_after_reset = 0U;
    s_bs_rx_ctrl_after_start = 0U;
    s_bs_rx_state_after_start = 0U;
    s_bs_rx_ctrl_last_partial = 0U;
    s_bs_rx_state_last_partial = 0U;
    s_bs_rx_ctrl_at_stop = 0U;
    s_bs_rx_state_at_stop = 0U;
    s_bs_rx_tail_bits = 0U;
    s_bs_rx_eof_get_cnt_last = 0U;
    s_bs_rx_eof_overload_seen = 0U;
}

static void IRAM_ATTR hb_la_bss_standalone_debug_note_bs_state(uint32_t ctrl,
                                                              uint32_t state)
{
    s_bs_rx_eof_get_cnt_last =
        hb_la_bss_standalone_debug_rx_eof_get_cnt(state);
    if (hb_la_bss_standalone_debug_rx_eof_overload(state)) {
        s_bs_rx_eof_overload_seen = 1U;
    }
    (void)ctrl;
}

static void hb_la_bss_standalone_debug_msync_c2m_invalidate(void *ptr, uint32_t len)
{
    if (ptr == NULL || len == 0U) {
        return;
    }
    const uintptr_t start =
        (uintptr_t)ptr & ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    const uintptr_t end =
        ((uintptr_t)ptr + len + HB_LA_CACHE_LINE_BYTES - 1U) &
        ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    (void)esp_cache_msync((void *)start, (uint32_t)(end - start),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                          ESP_CACHE_MSYNC_FLAG_INVALIDATE);
}

static void hb_la_bss_standalone_debug_msync_m2c(void *ptr, uint32_t len)
{
    if (ptr == NULL || len == 0U) {
        return;
    }
    const uintptr_t start =
        (uintptr_t)ptr & ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    const uintptr_t end =
        ((uintptr_t)ptr + len + HB_LA_CACHE_LINE_BYTES - 1U) &
        ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    (void)esp_cache_msync((void *)start, (uint32_t)(end - start),
                          ESP_CACHE_MSYNC_FLAG_DIR_M2C);
}

static void hb_la_bss_add_bits(uint8_t *program, uint32_t *byte_pos,
                              uint8_t *cur_byte, uint32_t *bit_pos,
                              uint32_t value, uint32_t bits)
{
    for (uint32_t i = 0; i < bits; i++) {
        *cur_byte >>= 1;
        if ((value & 1U) != 0U) {
            *cur_byte |= 0x80U;
        }
        value >>= 1;
        (*bit_pos)++;
        if (*bit_pos == 8U) {
            program[(*byte_pos)++] = *cur_byte;
            *cur_byte = 0U;
            *bit_pos = 0U;
        }
    }
}

static bool hb_la_bss_emit_instruction(uint8_t *program, uint32_t *byte_pos,
                                      const uint8_t mux[32], uint32_t opcode,
                                      uint32_t read_width,
                                      uint32_t write_width)
{
    const uint32_t start = *byte_pos;
    uint8_t cur_byte = 0U;
    uint32_t bit_pos = 0U;
    for (uint32_t i = 0; i < 32U; i++) {
        hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, mux[i], 7U);
    }
    hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, opcode, 26U);
    hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, read_width, 2U);
    hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, write_width, 2U);
    hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hb_la_bss_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 31U);
    return bit_pos == 0U && (*byte_pos - start) == 36U;
}

static void hb_la_bss_standalone_debug_clear_map(void)
{
    s_map_error = 0U;
    s_resolved_enabled_mask = 0U;
    s_resolved_raw_mask = 0U;
    s_valid_logical_mask = 0U;
    s_padding_logical_mask = 0U;
    s_active_channels = 0U;
    s_raw_pair_mask = 0U;
    memset(s_logical_to_physical, 0xFF, sizeof(s_logical_to_physical));
    memset(s_physical_to_logical, 0xFF, sizeof(s_physical_to_logical));
}

static bool hb_la_bss_standalone_debug_append_map(uint8_t physical, uint32_t *logical,
                                       uint32_t *valid, uint32_t *padding)
{
    if (*logical >= HB_LA_CHANNEL_COUNT) {
        return false;
    }
    const uint32_t lane = *logical;
    s_logical_to_physical[lane] = physical;
    if (physical < HB_LA_CHANNEL_COUNT) {
        s_physical_to_logical[physical] = (uint8_t)lane;
        *valid |= 1UL << lane;
    } else {
        *padding |= 1UL << lane;
    }
    *logical = lane + 1U;
    return true;
}

static bool hb_la_bss_standalone_debug_first_mask_channel(uint32_t mask, uint32_t *channel)
{
    for (uint32_t ch = 0; ch < HB_LA_CHANNEL_COUNT; ch++) {
        if ((mask & (1UL << ch)) != 0U) {
            *channel = ch;
            return true;
        }
    }
    return false;
}

static uint32_t hb_la_bss_standalone_debug_pair_prefix_mask(uint32_t pairs)
{
    if (pairs >= HB_LA_PAIR_COUNT) {
        return (1UL << HB_LA_PAIR_COUNT) - 1UL;
    }
    return pairs == 0U ? 0U : ((1UL << pairs) - 1UL);
}

static esp_err_t hb_la_bss_standalone_debug_resolve_map(void)
{
    hb_la_bss_standalone_debug_clear_map();
    s_map_version++;

    uint32_t enabled = s_requested_enabled_mask & HB_LA_DEFAULT_CHANNEL_MASK;
    uint32_t raw = s_requested_raw_mask & enabled;
    if (enabled == 0U) {
        s_map_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t mix = enabled & ~raw;
    const uint32_t real_count = (uint32_t)__builtin_popcount(enabled);
    uint32_t valid = 0U;
    uint32_t padding = 0U;
    uint32_t logical = 0U;

    for (uint32_t ch = 0; ch < HB_LA_CHANNEL_COUNT; ch++) {
        if ((raw & (1UL << ch)) == 0U) {
            continue;
        }
        if (!hb_la_bss_standalone_debug_append_map((uint8_t)ch, &logical, &valid,
                                        &padding)) {
            s_map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }

    if ((logical & 1U) != 0U) {
        uint32_t stolen_mix_ch = 0U;
        if (real_count >= HB_LA_CHANNEL_COUNT &&
            hb_la_bss_standalone_debug_first_mask_channel(mix, &stolen_mix_ch)) {
            mix &= ~(1UL << stolen_mix_ch);
            raw |= 1UL << stolen_mix_ch;
            if (!hb_la_bss_standalone_debug_append_map((uint8_t)stolen_mix_ch,
                                            &logical, &valid, &padding)) {
                s_map_error = (uint32_t)ESP_ERR_INVALID_ARG;
                return ESP_ERR_INVALID_ARG;
            }
        } else if (!hb_la_bss_standalone_debug_append_map(0xFFU, &logical, &valid,
                                               &padding)) {
            s_map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }
    const uint32_t raw_pairs = logical / 2U;

    for (uint32_t ch = 0; ch < HB_LA_CHANNEL_COUNT; ch++) {
        if ((mix & (1UL << ch)) == 0U) {
            continue;
        }
        if (!hb_la_bss_standalone_debug_append_map((uint8_t)ch, &logical, &valid,
                                        &padding)) {
            s_map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }

    while (logical < 2U || (logical & 1U) != 0U) {
        if (!hb_la_bss_standalone_debug_append_map(0xFFU, &logical, &valid, &padding)) {
            s_map_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (logical > HB_LA_CHANNEL_COUNT) {
        s_map_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    s_resolved_enabled_mask = enabled;
    s_resolved_raw_mask = raw & enabled;
    s_valid_logical_mask = valid;
    s_padding_logical_mask = padding;
    s_active_channels = logical;
    s_raw_pair_mask = hb_la_bss_standalone_debug_pair_prefix_mask(raw_pairs);
    s_map_error = 0U;
    return ESP_OK;
}

static esp_err_t hb_la_bss_standalone_debug_build_program(void)
{
    memset(s_program, 0, sizeof(s_program));
    const bool explicit_read =
        s_program_shape == HB_LA_BSS_PROGRAM_EXPLICIT_READ;
    const uint32_t inst_count = explicit_read ? 5U : 3U;
    const uint32_t prefetch = explicit_read ? 0U : (s_program_prefetch ? 1U : 0U);

    s_program[0] = 1U;
    s_program[1] = 0U;
    s_program[2] = 3U;
    s_program[3] = (uint8_t)inst_count;
    s_program[4] = 0U;
    s_program[5] = 0U;
    s_program[6] = 2U;
    s_program[7] = (uint8_t)prefetch;
    s_program[8] = (uint8_t)(s_program_trailing_bits & 0xFFU);
    s_program[9] = (uint8_t)((s_program_trailing_bits >> 8) & 0xFFU);
    s_program[10] = s_program_eof_on == HB_LA_BSS_EOF_UPSTREAM ? 1U : 0U;
    s_program[11] = 0U;

    uint32_t byte_pos = 12U;
    if (explicit_read) {
        uint8_t mux_low[32];
        memset(mux_low, HB_LA_BS_IN_LOW, sizeof(mux_low));
        for (uint32_t i = 0; i < 2U; i++) {
            if (!hb_la_bss_emit_instruction(s_program, &byte_pos, mux_low,
                                           HB_LA_BS_OPCODE_NOP,
                                           HB_LA_BS_READ_32,
                                           HB_LA_BS_WRITE_NONE)) {
                return ESP_ERR_INVALID_SIZE;
            }
        }
    }

    for (uint32_t inst = 0; inst < 2U; inst++) {
        uint8_t mux[32];
        for (uint32_t out = 0; out < 32U; out++) {
            const uint32_t global_bit = inst * 32U + out;
            const uint32_t output_pair = global_bit / 8U;
            const uint32_t pair_bit = global_bit & 7U;
            const uint32_t logical_pair = output_pair;
            const uint32_t logical_ch = logical_pair * 2U + (pair_bit >> 2U);
            const uint32_t phase = pair_bit & 3U;
            uint8_t physical = s_logical_to_physical[logical_ch];
            if (physical >= HB_LA_CHANNEL_COUNT) {
                physical = (uint8_t)logical_ch;
            }
            mux[out] = (uint8_t)(phase * HB_LA_CHANNEL_COUNT + physical);
        }
        const uint32_t read_width =
            (!explicit_read && inst == 1U) ? HB_LA_BS_READ_32 :
            HB_LA_BS_READ_NONE;
        if (!hb_la_bss_emit_instruction(s_program, &byte_pos, mux,
                                       HB_LA_BS_OPCODE_NOP, read_width,
                                       HB_LA_BS_WRITE_32)) {
            return ESP_ERR_INVALID_SIZE;
        }
    }

    uint8_t mux_low[32];
    memset(mux_low, HB_LA_BS_IN_LOW, sizeof(mux_low));
    if (!hb_la_bss_emit_instruction(s_program, &byte_pos, mux_low,
                                   HB_LA_BS_OPCODE_JMP_LOOP,
                                   explicit_read ? HB_LA_BS_READ_NONE :
                                   HB_LA_BS_READ_32,
                                   HB_LA_BS_WRITE_NONE)) {
        return ESP_ERR_INVALID_SIZE;
    }
    s_program_bytes = byte_pos;
    return byte_pos <= HB_LA_BS_STANDALONE_DEBUG_PROGRAM_BYTES ?
        ESP_OK : ESP_ERR_INVALID_SIZE;
}

static void hb_la_bss_standalone_debug_stop_hw(void)
{
    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter,
                                                  false);
        (void)parlio_rx_unit_wait_all_done(s_rx_unit, 10);
    }
    if (s_rx_bitscrambler != NULL) {
        const uint32_t ctrl = hb_la_bss_standalone_debug_rx_ctrl();
        const uint32_t state = hb_la_bss_standalone_debug_rx_state();
        s_bs_rx_ctrl_at_stop = ctrl;
        s_bs_rx_state_at_stop = state;
        s_bs_rx_tail_bits = REG_READ(BITSCRAMBLER_RX_TAILING_BITS_REG);
        hb_la_bss_standalone_debug_note_bs_state(ctrl, state);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    if (s_rx_bitscrambler != NULL) {
        (void)bitscrambler_reset(s_rx_bitscrambler);
        (void)bitscrambler_disable(s_rx_bitscrambler);
        bitscrambler_free(s_rx_bitscrambler);
        s_rx_bitscrambler = NULL;
    }
    if (s_rx_delimiter != NULL) {
        (void)parlio_del_rx_delimiter(s_rx_delimiter);
        s_rx_delimiter = NULL;
    }
    if (s_rx_unit != NULL) {
        (void)parlio_del_rx_unit(s_rx_unit);
        s_rx_unit = NULL;
    }
}

static void hb_la_bss_standalone_debug_release_payload(void)
{
    heap_caps_free(s_payload);
    s_payload = NULL;
    s_payload_bytes = 0U;
    heap_caps_free(s_compact_payload);
    s_compact_payload = NULL;
    s_compact_payload_bytes = 0U;
}

static void hb_la_bss_standalone_debug_stop_task(void *arg)
{
    (void)arg;
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    hb_la_bss_standalone_debug_stop_hw();
    s_active = false;
    s_done = true;
    s_stop_task = NULL;
    vTaskDelete(NULL);
}

static bool IRAM_ATTR hb_la_bss_standalone_debug_partial_cb(
    parlio_rx_unit_handle_t rx_unit,
    const parlio_rx_event_data_t *edata,
    void *user_data)
{
    (void)rx_unit;
    (void)user_data;
    BaseType_t hp_task_woken = pdFALSE;

    if (!s_active) {
        return false;
    }
    if (edata == NULL || edata->data == NULL || edata->recv_bytes == 0U) {
        s_overflow++;
        return false;
    }

    const uint32_t recv_bytes = (uint32_t)edata->recv_bytes;
    const uint32_t bs_ctrl = hb_la_bss_standalone_debug_rx_ctrl();
    const uint32_t bs_state = hb_la_bss_standalone_debug_rx_state();
    const uint32_t target_bytes = hb_la_bss_standalone_debug_target_bytes();
    const uint64_t observed_before = s_bytes_observed;
    uint64_t observed = observed_before + recv_bytes;
    s_bytes_observed = observed;
    s_partial_callback_count++;
    uint32_t edata_offset = UINT32_MAX;
    if (s_payload != NULL && s_payload_bytes != 0U) {
        const uintptr_t data_addr = (uintptr_t)edata->data;
        const uintptr_t payload_addr = (uintptr_t)s_payload;
        const uintptr_t payload_end = payload_addr + s_payload_bytes;
        if (data_addr >= payload_addr && data_addr < payload_end) {
            edata_offset = (uint32_t)(data_addr - payload_addr);
        }
    }
    const uint32_t log_idx = s_partial_log_count;
    if (log_idx < HB_LA_BSS_PARTIAL_LOG_CAP) {
        s_partial_log_offset[log_idx] = edata_offset;
        s_partial_log_len[log_idx] = recv_bytes;
        s_partial_log_observed_before[log_idx] = (uint32_t)observed_before;
    } else {
        s_partial_log_overflow++;
    }
    s_partial_log_count = log_idx + 1U;
    if (s_partial_min_bytes == 0U || recv_bytes < s_partial_min_bytes) {
        s_partial_min_bytes = recv_bytes;
    }
    if (recv_bytes > s_partial_max_bytes) {
        s_partial_max_bytes = recv_bytes;
    }
    s_bs_rx_ctrl_last_partial = bs_ctrl;
    s_bs_rx_state_last_partial = bs_state;
    hb_la_bss_standalone_debug_note_bs_state(bs_ctrl, bs_state);
    if (s_compact_enabled && s_compact_payload != NULL &&
        s_compact_payload_bytes != 0U) {
        uint32_t compact = s_compact_bytes;
        if (compact < s_compact_payload_bytes) {
            uint32_t copy_len = s_compact_payload_bytes - compact;
            if (copy_len > recv_bytes) {
                copy_len = recv_bytes;
            }
            memcpy(s_compact_payload + compact, edata->data, copy_len);
            s_compact_bytes = compact + copy_len;
            if (copy_len < recv_bytes) {
                s_overflow++;
            }
        } else {
            s_overflow++;
        }
    }
    s_captured_bytes = observed >= target_bytes ?
        target_bytes : (uint32_t)observed;

    if (observed >= target_bytes && !s_stop_requested) {
        s_stop_requested = true;
        TaskHandle_t task = s_stop_task;
        if (task != NULL) {
            vTaskNotifyGiveFromISR(task, &hp_task_woken);
        }
    }
    return hp_task_woken == pdTRUE;
}

void hb_la_bss_standalone_debug_stop(void)
{
    s_stop_requested = true;
    TaskHandle_t task = s_stop_task;
    if (task != NULL && task != xTaskGetCurrentTaskHandle()) {
        xTaskNotifyGive(task);
        for (uint32_t i = 0; s_stop_task != NULL && i < 100U; i++) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
    if (s_stop_task == NULL) {
        hb_la_bss_standalone_debug_stop_hw();
        s_active = false;
        s_done = true;
    }
    hb_la_bss_standalone_debug_release_payload();
}

esp_err_t hb_la_bss_standalone_debug_config(uint32_t selector, uint32_t value)
{
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (selector) {
    case 1:
        if (value < 16U || value > HB_LA_BS_STANDALONE_DEBUG_MAX_SAMPLES) {
            return ESP_ERR_INVALID_ARG;
        }
        s_sample_count = value;
        return ESP_OK;
    case 2:
        if (value > 54U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_rx_clk_gpio = value;
        return ESP_OK;
    case 3:
        if (value != HB_LA_RX_SAMPLE_EDGE_NEG &&
            value != HB_LA_RX_SAMPLE_EDGE_POS) {
            return ESP_ERR_INVALID_ARG;
        }
        s_sample_edge = value;
        return ESP_OK;
    case 4:
        s_requested_enabled_mask = value & HB_LA_DEFAULT_CHANNEL_MASK;
        return hb_la_bss_standalone_debug_resolve_map();
    case 5:
        s_requested_raw_mask = value & HB_LA_DEFAULT_CHANNEL_MASK;
        return hb_la_bss_standalone_debug_resolve_map();
    case 6:
        if (value != HB_LA_BSS_START_ORDER_CURRENT &&
            value != HB_LA_BSS_START_ORDER_LEGACY) {
            return ESP_ERR_INVALID_ARG;
        }
        s_start_order = value;
        return ESP_OK;
    case 7:
        if (value > 1U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_program_prefetch = value;
        return ESP_OK;
    case 8:
        if (value != HB_LA_BSS_EOF_DOWNSTREAM &&
            value != HB_LA_BSS_EOF_UPSTREAM) {
            return ESP_ERR_INVALID_ARG;
        }
        s_program_eof_on = value;
        return ESP_OK;
    case 9:
        if (value != HB_LA_BSS_PROGRAM_PIPELINE &&
            value != HB_LA_BSS_PROGRAM_EXPLICIT_READ) {
            return ESP_ERR_INVALID_ARG;
        }
        s_program_shape = value;
        return ESP_OK;
    case 10:
        if (value < 8U || value > hb_la_bss_standalone_debug_buffer_bytes()) {
            return ESP_ERR_INVALID_ARG;
        }
        s_eof_bytes = value;
        return ESP_OK;
    case 11:
        if (value > 8191U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_program_trailing_bits = value * 8U;
        return ESP_OK;
    case 12:
        if (value != HB_LA_BSS_READ_FIXED &&
            value != HB_LA_BSS_READ_COMPACT &&
            value != HB_LA_BSS_READ_PARTIAL_LOG) {
            return ESP_ERR_INVALID_ARG;
        }
        s_read_mode = value;
        return ESP_OK;
    case 13:
        if (value > 1U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_compact_enabled = value;
        return ESP_OK;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

esp_err_t hb_la_bss_standalone_debug_start(uint32_t sample_rate_hz)
{
    hb_la_bss_standalone_debug_stop();
    if (sample_rate_hz == 0U) {
        sample_rate_hz = s_sample_rate_hz != 0U ?
            s_sample_rate_hz : HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    s_sample_rate_hz = sample_rate_hz;
    s_done = false;
    s_stop_requested = false;
    s_captured_bytes = 0U;
    s_compact_bytes = 0U;
    s_overflow = 0U;
    s_last_error = ESP_OK;
    s_bytes_observed = 0ULL;
    s_partial_callback_count = 0U;
    s_partial_min_bytes = 0U;
    s_partial_max_bytes = 0U;
    s_partial_log_count = 0U;
    s_partial_log_overflow = 0U;
    memset(s_partial_log_offset, 0, sizeof(s_partial_log_offset));
    memset(s_partial_log_len, 0, sizeof(s_partial_log_len));
    memset(s_partial_log_observed_before, 0,
           sizeof(s_partial_log_observed_before));
    hb_la_bss_standalone_debug_reset_bs_snapshots();

    esp_err_t ret = hb_la_bss_standalone_debug_resolve_map();
    ESP_GOTO_ON_ERROR(ret, err, TAG, "resolve verify map failed");
    ret = hb_la_bss_standalone_debug_build_program();
    ESP_GOTO_ON_ERROR(ret, err, TAG, "build verify BitScrambler program failed");

    const uint32_t buffer_bytes = hb_la_bss_standalone_debug_buffer_bytes();
    if (s_payload == NULL || s_payload_bytes < buffer_bytes) {
        heap_caps_free(s_payload);
        s_payload = heap_caps_aligned_alloc(HB_LA_CACHE_LINE_BYTES,
                                            buffer_bytes,
                                            MALLOC_CAP_INTERNAL |
                                            MALLOC_CAP_DMA |
                                            MALLOC_CAP_8BIT);
        if (s_payload == NULL) {
            ret = ESP_ERR_NO_MEM;
            goto err;
        }
        s_payload_bytes = buffer_bytes;
    }
    memset(s_payload, 0, buffer_bytes);
    hb_la_bss_standalone_debug_msync_c2m_invalidate(s_payload, buffer_bytes);
    if (s_compact_enabled) {
        if (s_compact_payload == NULL || s_compact_payload_bytes < buffer_bytes) {
            heap_caps_free(s_compact_payload);
            s_compact_payload = heap_caps_aligned_alloc(HB_LA_CACHE_LINE_BYTES,
                                                        buffer_bytes,
                                                        MALLOC_CAP_INTERNAL |
                                                        MALLOC_CAP_8BIT);
            if (s_compact_payload == NULL) {
                s_compact_payload_bytes = 0U;
                ret = ESP_ERR_NO_MEM;
                goto err;
            }
            s_compact_payload_bytes = buffer_bytes;
        }
        memset(s_compact_payload, 0, buffer_bytes);
        hb_la_bss_standalone_debug_msync_c2m_invalidate(s_compact_payload,
                                                        buffer_bytes);
    }

    hb_la_prepare_rx_pins(HB_LA_CHANNEL_COUNT, (gpio_num_t)s_rx_clk_gpio);

    parlio_rx_unit_config_t rx_cfg = {
        .trans_queue_depth = 1,
        .max_recv_size = buffer_bytes,
        .dma_burst_size = 64,
        .data_width = HB_LA_CHANNEL_COUNT,
        .clk_src = PARLIO_CLK_SRC_EXTERNAL,
        .ext_clk_freq_hz = sample_rate_hz,
        .exp_clk_freq_hz = sample_rate_hz,
        .clk_in_gpio_num = (gpio_num_t)s_rx_clk_gpio,
        .clk_out_gpio_num = GPIO_NUM_NC,
        .valid_gpio_num = GPIO_NUM_NC,
        .flags = {
            .free_clk = 1,
            .clk_gate_en = false,
        },
    };
    for (uint32_t i = 0; i < PARLIO_RX_UNIT_MAX_DATA_WIDTH; i++) {
        rx_cfg.data_gpio_nums[i] = GPIO_NUM_NC;
    }
    for (uint32_t i = 0; i < HB_LA_CHANNEL_COUNT; i++) {
        rx_cfg.data_gpio_nums[i] = hb_la_rx_data_gpio(i);
    }
    ret = parlio_new_rx_unit(&rx_cfg, &s_rx_unit);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "create verify PARLIO RX failed");

    parlio_rx_soft_delimiter_config_t delimiter_cfg = {
        .sample_edge = s_sample_edge == HB_LA_RX_SAMPLE_EDGE_NEG ?
            PARLIO_SAMPLE_EDGE_NEG : PARLIO_SAMPLE_EDGE_POS,
        .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .eof_data_len = s_eof_bytes,
        .timeout_ticks = 0,
    };
    ret = parlio_new_rx_soft_delimiter(&delimiter_cfg, &s_rx_delimiter);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "create verify delimiter failed");

    parlio_rx_event_callbacks_t callbacks = {
        .on_partial_receive = hb_la_bss_standalone_debug_partial_cb,
    };
    ret = parlio_rx_unit_register_event_callbacks(s_rx_unit, &callbacks, NULL);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "register verify callbacks failed");

    bitscrambler_config_t bs_cfg = {
        .dir = BITSCRAMBLER_DIR_RX,
        .attach_to = SOC_BITSCRAMBLER_ATTACH_PARL_IO,
    };
    ret = bitscrambler_new(&bs_cfg, &s_rx_bitscrambler);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "create verify BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_enable(s_rx_bitscrambler),
                      err, TAG, "enable verify BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_load_program(s_rx_bitscrambler, s_program),
                      err, TAG, "load verify BitScrambler program failed");
    s_bs_rx_ctrl_after_load = hb_la_bss_standalone_debug_rx_ctrl();
    s_bs_rx_state_after_load = hb_la_bss_standalone_debug_rx_state();
    hb_la_bss_standalone_debug_note_bs_state(s_bs_rx_ctrl_after_load,
                                             s_bs_rx_state_after_load);
    ESP_GOTO_ON_ERROR(bitscrambler_reset(s_rx_bitscrambler),
                      err, TAG, "reset verify BitScrambler failed");
    s_bs_rx_ctrl_after_reset = hb_la_bss_standalone_debug_rx_ctrl();
    s_bs_rx_state_after_reset = hb_la_bss_standalone_debug_rx_state();
    s_bs_rx_tail_bits = REG_READ(BITSCRAMBLER_RX_TAILING_BITS_REG);
    hb_la_bss_standalone_debug_note_bs_state(s_bs_rx_ctrl_after_reset,
                                             s_bs_rx_state_after_reset);

    if (s_start_order == HB_LA_BSS_START_ORDER_LEGACY) {
        ret = bitscrambler_start(s_rx_bitscrambler);
        ESP_GOTO_ON_ERROR(ret, err, TAG, "start verify BitScrambler failed");
        s_bs_rx_ctrl_after_start = hb_la_bss_standalone_debug_rx_ctrl();
        s_bs_rx_state_after_start = hb_la_bss_standalone_debug_rx_state();
        hb_la_bss_standalone_debug_note_bs_state(s_bs_rx_ctrl_after_start,
                                                 s_bs_rx_state_after_start);
    }

    ret = parlio_rx_unit_enable(s_rx_unit, true);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "enable verify PARLIO RX failed");

    BaseType_t task_ok = xTaskCreatePinnedToCore(
        hb_la_bss_standalone_debug_stop_task, "la_bs_standalone_debug_stop", 4096, NULL,
        HB_LA_PRLE_STOP_TASK_PRIORITY, &s_stop_task, 0);
    if (task_ok != pdPASS) {
        ret = ESP_ERR_NO_MEM;
        goto err;
    }

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = false,
    };
    s_active = true;
    if (s_start_order == HB_LA_BSS_START_ORDER_LEGACY) {
        ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter,
                                                  true);
        if (ret != ESP_OK) {
            s_active = false;
            goto err;
        }
        ret = parlio_rx_unit_receive(s_rx_unit, s_payload, buffer_bytes,
                                     &recv_cfg);
        if (ret != ESP_OK) {
            s_active = false;
            goto err;
        }
    } else {
        ret = parlio_rx_unit_receive(s_rx_unit, s_payload, buffer_bytes,
                                     &recv_cfg);
        if (ret != ESP_OK) {
            s_active = false;
            goto err;
        }
        ret = bitscrambler_start(s_rx_bitscrambler);
        if (ret != ESP_OK) {
            s_active = false;
            goto err;
        }
        s_bs_rx_ctrl_after_start = hb_la_bss_standalone_debug_rx_ctrl();
        s_bs_rx_state_after_start = hb_la_bss_standalone_debug_rx_state();
        hb_la_bss_standalone_debug_note_bs_state(s_bs_rx_ctrl_after_start,
                                                 s_bs_rx_state_after_start);
        ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter,
                                                  true);
        if (ret != ESP_OK) {
            s_active = false;
            goto err;
        }
    }

    ESP_LOGI(TAG, "BS standalone debug started rate=%" PRIu32 " samples=%" PRIu32
             " target=%" PRIu32 " buffer=%" PRIu32
             " enabled=0x%04" PRIx32 " raw=0x%04" PRIx32
             " edge=%s order=%" PRIu32 " shape=%" PRIu32
             " prefetch=%" PRIu32 " eof_on=%" PRIu32
             " trailing_bits=%" PRIu32 " eof_bytes=%" PRIu32,
             sample_rate_hz, s_sample_count, hb_la_bss_standalone_debug_target_bytes(),
             buffer_bytes, s_resolved_enabled_mask, s_resolved_raw_mask,
             s_sample_edge == HB_LA_RX_SAMPLE_EDGE_NEG ? "neg" : "pos",
             s_start_order, s_program_shape,
             s_program_shape == HB_LA_BSS_PROGRAM_EXPLICIT_READ ? 0U :
             s_program_prefetch, s_program_eof_on, s_program_trailing_bits,
             s_eof_bytes);
    return ESP_OK;

err:
    s_last_error = (uint32_t)ret;
    s_stop_requested = true;
    TaskHandle_t task = s_stop_task;
    if (task != NULL && task != xTaskGetCurrentTaskHandle()) {
        xTaskNotifyGive(task);
        for (uint32_t i = 0; s_stop_task != NULL && i < 100U; i++) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
    if (s_stop_task == NULL) {
        hb_la_bss_standalone_debug_stop_hw();
        s_active = false;
        s_done = true;
    }
    hb_la_bss_standalone_debug_release_payload();
    return ret;
}

void hb_la_bss_standalone_debug_get_info(hbprobe_la_bs_standalone_debug_info_t *info)
{
    if (info == NULL) {
        return;
    }
    memset(info, 0, sizeof(*info));
    const uint32_t captured_bytes = s_captured_bytes;
    info->magic = HBPROBE_LA_BS_STANDALONE_DEBUG_MAGIC;
    info->version = HB_LA_VERSION;
    info->state = s_active ? 1U : 0U;
    info->sample_rate_hz = s_sample_rate_hz;
    info->requested_samples = s_sample_count;
    info->captured_bytes = captured_bytes;
    info->captured_samples =
        captured_bytes / HB_LA_BS_STANDALONE_DEBUG_BYTES_PER_SAMPLE;
    info->done = s_done ? 1U : 0U;
    info->overflow = s_overflow;
    info->stop_requested = s_stop_requested ? 1U : 0U;
    info->last_error = s_last_error;
    info->rx_clk_gpio = s_rx_clk_gpio;
    info->sample_edge = s_sample_edge;
    info->data_width = HB_LA_CHANNEL_COUNT;
    info->buffer_bytes = hb_la_bss_standalone_debug_buffer_bytes();
    info->bytes_observed = (uint32_t)s_bytes_observed;
    info->partial_callback_count = s_partial_callback_count;
    info->partial_min_bytes = s_partial_min_bytes;
    info->partial_max_bytes = s_partial_max_bytes;
    info->compact_bytes = s_compact_bytes;
    info->partial_log_count = s_partial_log_count;
    info->partial_log_overflow = s_partial_log_overflow;
    info->requested_enabled_mask = s_requested_enabled_mask;
    info->requested_raw_mask = s_requested_raw_mask;
    info->resolved_enabled_mask = s_resolved_enabled_mask;
    info->resolved_raw_mask = s_resolved_raw_mask;
    info->valid_logical_mask = s_valid_logical_mask;
    info->padding_logical_mask = s_padding_logical_mask;
    info->active_channels = s_active_channels;
    info->raw_pair_mask = s_raw_pair_mask;
    info->map_version = s_map_version;
    info->map_error = s_map_error;
    info->start_order = s_start_order;
    info->program_shape = s_program_shape;
    info->program_prefetch =
        s_program_shape == HB_LA_BSS_PROGRAM_EXPLICIT_READ ? 0U :
        s_program_prefetch;
    info->program_eof_on = s_program_eof_on;
    info->program_trailing_bits = s_program_trailing_bits;
    info->eof_bytes = s_eof_bytes;
    info->program_bytes = s_program_bytes;
    info->bs_rx_ctrl_after_load = s_bs_rx_ctrl_after_load;
    info->bs_rx_state_after_load = s_bs_rx_state_after_load;
    info->bs_rx_ctrl_after_reset = s_bs_rx_ctrl_after_reset;
    info->bs_rx_state_after_reset = s_bs_rx_state_after_reset;
    info->bs_rx_ctrl_after_start = s_bs_rx_ctrl_after_start;
    info->bs_rx_state_after_start = s_bs_rx_state_after_start;
    info->bs_rx_ctrl_last_partial = s_bs_rx_ctrl_last_partial;
    info->bs_rx_state_last_partial = s_bs_rx_state_last_partial;
    info->bs_rx_ctrl_at_stop = s_bs_rx_ctrl_at_stop;
    info->bs_rx_state_at_stop = s_bs_rx_state_at_stop;
    info->bs_rx_tail_bits = s_bs_rx_tail_bits;
    info->bs_rx_eof_get_cnt_last = s_bs_rx_eof_get_cnt_last;
    info->bs_rx_eof_overload_seen = s_bs_rx_eof_overload_seen;
    memcpy(info->logical_to_physical, s_logical_to_physical,
           sizeof(info->logical_to_physical));
    memcpy(info->physical_to_logical, s_physical_to_logical,
           sizeof(info->physical_to_logical));
}

uint32_t hb_la_bss_standalone_debug_read(uint32_t offset, uint8_t *dst, uint32_t len)
{
    const uint8_t *src = NULL;
    uint32_t source_bytes = 0U;
    const uint32_t read_mode = s_read_mode;

    if (read_mode == HB_LA_BSS_READ_COMPACT) {
        src = s_compact_payload;
        source_bytes = s_compact_bytes;
    } else if (read_mode == HB_LA_BSS_READ_PARTIAL_LOG) {
        uint32_t count = s_partial_log_count;
        if (count > HB_LA_BSS_PARTIAL_LOG_CAP) {
            count = HB_LA_BSS_PARTIAL_LOG_CAP;
        }
        for (uint32_t i = 0; i < count; i++) {
            uint8_t *record = s_partial_log_blob + i * 12U;
            memcpy(record, &s_partial_log_offset[i], sizeof(uint32_t));
            memcpy(record + 4U, &s_partial_log_len[i], sizeof(uint32_t));
            memcpy(record + 8U, &s_partial_log_observed_before[i],
                   sizeof(uint32_t));
        }
        src = s_partial_log_blob;
        source_bytes = count * 12U;
    } else {
        src = s_payload;
        source_bytes = s_captured_bytes;
    }

    if (dst == NULL || len == 0U || src == NULL || offset >= source_bytes) {
        return 0U;
    }
    uint32_t read_len = source_bytes - offset;
    if (read_len > len) {
        read_len = len;
    }
    if (read_mode == HB_LA_BSS_READ_FIXED) {
        hb_la_bss_standalone_debug_msync_m2c(s_payload + offset, read_len);
    }
    memcpy(dst, src + offset, read_len);
    return read_len;
}
