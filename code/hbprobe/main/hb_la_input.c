#include "hb_la_internal.h"
#include "hb_la_pinmap.h"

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
#include "esp_rom_gpio.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal/bitscrambler_peri_select.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"

static const char *TAG = "hb_la_input";

#define HB_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES 120U
#define HB_LA_PRLE_BS_IN_LOW 94U
#define HB_LA_PRLE_BS_READ_NONE 0U
#define HB_LA_PRLE_BS_READ_32 3U
#define HB_LA_PRLE_BS_WRITE_NONE 0U
#define HB_LA_PRLE_BS_WRITE_32 3U
#define HB_LA_PRLE_BS_OPCODE_NOP 0x00C00000UL
#define HB_LA_PRLE_BS_OPCODE_JMP_LOOP 0x0001005FUL
#define HB_LA_INPUT_PARLIO_CONTINUOUS_EOF 0U

typedef enum {
    HB_LA_INPUT_RUN_PRODUCT = 0,
    HB_LA_INPUT_RUN_DEBUG_CAPTURE,
    HB_LA_INPUT_RUN_SUBMIT_DEBUG,
} hb_la_input_run_mode_t;

typedef struct {
    int mode;
    bool under_using;
    uint32_t valid_sig;
    gpio_num_t valid_sig_line_id;
    parlio_sample_edge_t sample_edge;
    parlio_bit_pack_order_t bit_pack_order;
    uint32_t eof_data_len;
} hb_la_input_parlio_delimiter_prefix_t;

typedef struct {
    uint32_t capture;
    uint32_t block_idx;
    uint32_t bytes;
} hb_la_input_submit_debug_copy_item_t;

static parlio_rx_unit_handle_t s_rx_unit;
static parlio_rx_delimiter_handle_t s_rx_delimiter;
static bitscrambler_handle_t s_rx_bitscrambler;
static uint8_t s_runtime_bs_program[HB_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES];
static uint8_t *s_payload;
static uint32_t s_payload_bytes;
static uint32_t s_payload_block_count;
static volatile bool s_active;
static volatile bool s_stop_requested;
static hb_la_input_stats_t s_stats;
static uint32_t s_sample_rate_hz;
static uint64_t s_direct_warmup_bytes;
static uint32_t s_direct_next_block_idx;
static uint32_t s_direct_expected_offset;
static uint32_t s_direct_block_filled;
static uint32_t s_direct_origin_offset;
static bool s_direct_origin_valid;
static bool s_direct_discard_current_block;
static uint64_t s_direct_observed_blocks;
static uint32_t s_direct_completed_blocks;
static uint32_t s_debug_capture_target_bytes;
static hb_la_input_run_mode_t s_run_mode;
static uint32_t s_submit_debug_requested_blocks;
static uint32_t s_submit_debug_capture_bytes_per_block;
static volatile uint32_t s_submit_debug_captured_blocks;
static volatile uint32_t s_submit_debug_queued_blocks;
static uint32_t s_submit_debug_block_index[HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS];
static uint32_t s_submit_debug_sequence[HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS];
static uint32_t s_submit_debug_submit_offset[HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS];
static uint8_t *s_submit_debug_copy_buffer;
static uint32_t s_submit_debug_copy_bytes;
static QueueHandle_t s_submit_debug_copy_queue;
static TaskHandle_t s_submit_debug_copy_task;
static TaskHandle_t s_stop_notify_task;

static bool hb_la_input_partial_cb(parlio_rx_unit_handle_t rx_unit,
                                   const parlio_rx_event_data_t *edata,
                                   void *user_data);

static void hb_la_input_msync_m2c(const void *ptr, uint32_t len)
{
    if (ptr == NULL || len == 0U) {
        return;
    }
    const uintptr_t start = (uintptr_t)ptr & ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    const uintptr_t end = ((uintptr_t)ptr + len + HB_LA_CACHE_LINE_BYTES - 1U) &
                          ~(uintptr_t)(HB_LA_CACHE_LINE_BYTES - 1U);
    (void)esp_cache_msync((void *)start, end - start, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
}

#if !HB_LA_PINMAP_WINDOWS
static void hb_la_input_force_rx_clk_output(void)
{
    const gpio_num_t clk_gpio = HB_LA_RX_CLK_OUT_GPIO;
    gpio_reset_pin(clk_gpio);
    gpio_set_pull_mode(clk_gpio, GPIO_FLOATING);
    gpio_set_drive_capability(clk_gpio, GPIO_DRIVE_CAP_3);
    esp_rom_gpio_connect_out_signal(clk_gpio, PARLIO_RX_CLK_PAD_OUT_IDX,
                                    false, false);
    GPIO.func_out_sel_cfg[clk_gpio].oen_sel = 1;
    GPIO.enable_w1ts.val = BIT(clk_gpio);
}
#endif

static void hb_la_bs_add_bits(uint8_t *program, uint32_t *byte_pos,
                              uint8_t *cur_byte, uint32_t *bit_pos,
                              uint32_t value, uint32_t bits)
{
    for (uint32_t i = 0; i < bits; i++) {
        *cur_byte >>= 1;
        if (value & 1U) {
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

static bool hb_la_bs_emit_instruction(uint8_t *program, uint32_t *byte_pos,
                                      const uint8_t mux[32], uint32_t opcode,
                                      uint32_t read_width,
                                      uint32_t write_width)
{
    const uint32_t start = *byte_pos;
    uint8_t cur_byte = 0U;
    uint32_t bit_pos = 0U;
    for (uint32_t i = 0; i < 32U; i++) {
        hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, mux[i], 7U);
    }
    hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, opcode, 26U);
    hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, read_width, 2U);
    hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, write_width, 2U);
    hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hb_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 31U);
    return bit_pos == 0U && (*byte_pos - start) == 36U;
}

static void hb_la_input_clear_submit_debug_records(void)
{
    s_submit_debug_captured_blocks = 0U;
    s_submit_debug_queued_blocks = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS; i++) {
        s_submit_debug_block_index[i] = UINT32_MAX;
        s_submit_debug_sequence[i] = UINT32_MAX;
        s_submit_debug_submit_offset[i] = UINT32_MAX;
    }
}

static esp_err_t hb_la_input_build_runtime_bitscrambler(
    const hb_la_config_t *config)
{
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t *program = s_runtime_bs_program;
    memset(program, 0, HB_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES);
    program[0] = 1U;
    program[1] = 0U;
    program[2] = 3U;
    program[3] = 3U;
    program[4] = 0U;
    program[5] = 0U;
    program[6] = 2U;
    program[7] = 1U;
    program[8] = 0U;
    program[9] = 0U;
    program[10] = 0U;
    program[11] = 0U;

    uint32_t byte_pos = 12U;
    for (uint32_t inst = 0; inst < 2U; inst++) {
        uint8_t mux[32];
        for (uint32_t out = 0; out < 32U; out++) {
            const uint32_t global_bit = inst * 32U + out;
            const uint32_t output_pair = global_bit / 8U;
            const uint32_t pair_bit = global_bit & 7U;
            const uint32_t logical_pair = output_pair;
            const uint32_t logical_ch = logical_pair * 2U + (pair_bit >> 2U);
            const uint32_t phase = pair_bit & 3U;
            uint8_t physical = config->logical_to_physical[logical_ch];
            if (physical >= HB_LA_CHANNEL_COUNT) {
                mux[out] = HB_LA_PRLE_BS_IN_LOW;
                continue;
            }
            mux[out] = (uint8_t)(phase * HB_LA_CHANNEL_COUNT + physical);
        }
        if (!hb_la_bs_emit_instruction(program, &byte_pos, mux,
                                       HB_LA_PRLE_BS_OPCODE_NOP,
                                       inst == 0U ?
                                       HB_LA_PRLE_BS_READ_NONE :
                                       HB_LA_PRLE_BS_READ_32,
                                       HB_LA_PRLE_BS_WRITE_32)) {
            return ESP_ERR_INVALID_SIZE;
        }
    }

    uint8_t mux_low[32];
    memset(mux_low, HB_LA_PRLE_BS_IN_LOW, sizeof(mux_low));
    if (!hb_la_bs_emit_instruction(program, &byte_pos, mux_low,
                                   HB_LA_PRLE_BS_OPCODE_JMP_LOOP,
                                   HB_LA_PRLE_BS_READ_32,
                                   HB_LA_PRLE_BS_WRITE_NONE)) {
        return ESP_ERR_INVALID_SIZE;
    }
    return byte_pos == HB_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES ?
        ESP_OK : ESP_ERR_INVALID_SIZE;
}

static void hb_la_input_submit_debug_copy_task(void *arg)
{
    (void)arg;
    hb_la_input_submit_debug_copy_item_t item;
    while (xQueueReceive(s_submit_debug_copy_queue, &item, portMAX_DELAY) == pdTRUE) {
        if (item.capture == UINT32_MAX) {
            break;
        }
        if (s_submit_debug_copy_buffer == NULL ||
            item.capture >= HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS ||
            item.block_idx >= s_payload_block_count ||
            item.bytes > s_submit_debug_capture_bytes_per_block) {
            s_stats.raw_overflow++;
            s_stop_requested = true;
            continue;
        }
        const uint32_t dst_offset =
            item.capture * s_submit_debug_capture_bytes_per_block;
        if (dst_offset >= s_submit_debug_copy_bytes ||
            item.bytes > s_submit_debug_copy_bytes - dst_offset) {
            s_stats.raw_overflow++;
            s_stop_requested = true;
            continue;
        }
        uint8_t *dst = s_submit_debug_copy_buffer + dst_offset;
        uint8_t *src = s_payload + item.block_idx * HB_LA_RAW_BLOCK_BYTES;
        hb_la_input_msync_m2c(src, item.bytes);
        memcpy(dst, src, item.bytes);
        if (s_submit_debug_captured_blocks == item.capture) {
            s_submit_debug_captured_blocks = item.capture + 1U;
        }
    }
    s_submit_debug_copy_task = NULL;
    vTaskDelete(NULL);
}

static void hb_la_input_stop_submit_debug_copy_task(void)
{
    QueueHandle_t queue = s_submit_debug_copy_queue;
    TaskHandle_t task = s_submit_debug_copy_task;
    if (queue != NULL && task != NULL) {
        const hb_la_input_submit_debug_copy_item_t stop_item = {
            .capture = UINT32_MAX,
            .block_idx = UINT32_MAX,
            .bytes = 0U,
        };
        (void)xQueueSend(queue, &stop_item, pdMS_TO_TICKS(100));
        TaskHandle_t self = xTaskGetCurrentTaskHandle();
        for (uint32_t i = 0U;
             s_submit_debug_copy_task != NULL &&
             s_submit_debug_copy_task != self &&
             i < 500U; i++) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
    if (s_submit_debug_copy_queue != NULL) {
        vQueueDelete(s_submit_debug_copy_queue);
        s_submit_debug_copy_queue = NULL;
    }
    s_submit_debug_copy_task = NULL;
}

static void hb_la_input_free_submit_debug_copy_buffer(void)
{
    heap_caps_free(s_submit_debug_copy_buffer);
    s_submit_debug_copy_buffer = NULL;
    s_submit_debug_copy_bytes = 0U;
}

static esp_err_t hb_la_input_prepare_submit_debug_copy(uint32_t blocks,
                                                       uint32_t bytes_per_block)
{
    hb_la_input_stop_submit_debug_copy_task();
    hb_la_input_free_submit_debug_copy_buffer();
    if (blocks < s_payload_block_count) {
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(blocks <= HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS &&
                        bytes_per_block != 0U &&
                        blocks <= UINT32_MAX / bytes_per_block,
                        ESP_ERR_INVALID_ARG, TAG,
                        "invalid submit-debug copy geometry");
    s_submit_debug_copy_bytes = blocks * bytes_per_block;
    s_submit_debug_copy_buffer = heap_caps_aligned_calloc(
        HB_LA_CACHE_LINE_BYTES, 1, s_submit_debug_copy_bytes,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_submit_debug_copy_buffer == NULL) {
        s_submit_debug_copy_buffer = heap_caps_aligned_calloc(
            HB_LA_CACHE_LINE_BYTES, 1, s_submit_debug_copy_bytes,
            MALLOC_CAP_8BIT);
    }
    ESP_RETURN_ON_FALSE(s_submit_debug_copy_buffer != NULL, ESP_ERR_NO_MEM,
                        TAG, "allocate submit-debug copy buffer failed");

    s_submit_debug_copy_queue = xQueueCreate(
        HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS,
        sizeof(hb_la_input_submit_debug_copy_item_t));
    if (s_submit_debug_copy_queue == NULL) {
        hb_la_input_free_submit_debug_copy_buffer();
        return ESP_ERR_NO_MEM;
    }
    BaseType_t task_ok = xTaskCreatePinnedToCore(
        hb_la_input_submit_debug_copy_task, "la_subdbg_copy", 4096, NULL,
        HB_LA_PRLE_STOP_TASK_PRIORITY - 1U, &s_submit_debug_copy_task, 0);
    if (task_ok != pdPASS) {
        hb_la_input_stop_submit_debug_copy_task();
        hb_la_input_free_submit_debug_copy_buffer();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t hb_la_input_prepare_bitscrambler(const hb_la_config_t *config)
{
    if (s_rx_bitscrambler != NULL) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(hb_la_input_build_runtime_bitscrambler(config), TAG,
                        "build runtime BitScrambler program failed");

    bitscrambler_config_t bs_cfg = {
        .dir = BITSCRAMBLER_DIR_RX,
        .attach_to = SOC_BITSCRAMBLER_ATTACH_PARL_IO,
    };
    esp_err_t ret = bitscrambler_new(&bs_cfg, &s_rx_bitscrambler);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "create RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_enable(s_rx_bitscrambler), err, TAG,
                      "enable RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_load_program(s_rx_bitscrambler,
                                                s_runtime_bs_program),
                      err, TAG, "load RX BitScrambler program failed");
    ESP_GOTO_ON_ERROR(bitscrambler_reset(s_rx_bitscrambler), err, TAG,
                      "reset RX BitScrambler failed");
    return ESP_OK;

err:
    if (s_rx_bitscrambler != NULL) {
        (void)bitscrambler_reset(s_rx_bitscrambler);
        (void)bitscrambler_disable(s_rx_bitscrambler);
        bitscrambler_free(s_rx_bitscrambler);
        s_rx_bitscrambler = NULL;
    }
    return ret;
}

static void hb_la_input_stop_bitscrambler(void)
{
    if (s_rx_bitscrambler == NULL) {
        return;
    }
    (void)bitscrambler_reset(s_rx_bitscrambler);
    (void)bitscrambler_disable(s_rx_bitscrambler);
    bitscrambler_free(s_rx_bitscrambler);
    s_rx_bitscrambler = NULL;
}

static void hb_la_input_destroy_parlio(void)
{
    if (s_rx_delimiter != NULL) {
        (void)parlio_del_rx_delimiter(s_rx_delimiter);
        s_rx_delimiter = NULL;
    }
    if (s_rx_unit != NULL) {
        (void)parlio_del_rx_unit(s_rx_unit);
        s_rx_unit = NULL;
    }
}

static void hb_la_input_disable_soft_eof(parlio_rx_delimiter_handle_t delimiter)
{
    if (delimiter == NULL) {
        return;
    }
    hb_la_input_parlio_delimiter_prefix_t *prefix =
        (hb_la_input_parlio_delimiter_prefix_t *)delimiter;
    prefix->eof_data_len = 0U;
}

static esp_err_t hb_la_input_create_parlio(uint32_t sample_rate_hz,
                                           uint32_t max_recv_size,
                                           uint32_t eof_data_len,
                                           uint32_t data_width,
                                           bool use_external_clk,
                                           gpio_num_t clk_in_gpio,
                                           parlio_sample_edge_t sample_edge)
{
    if (data_width == 0U) {
        data_width = HB_LA_CHANNEL_COUNT;
    }
    ESP_RETURN_ON_FALSE(data_width <= HB_LA_CHANNEL_COUNT &&
                        data_width <= PARLIO_RX_UNIT_MAX_DATA_WIDTH,
                        ESP_ERR_INVALID_ARG, TAG, "invalid PARLIO data width");
    if (max_recv_size == 0U) {
        max_recv_size = HB_LA_RAW_BLOCK_BYTES;
    }
    max_recv_size = hb_la_cache_sync_len(max_recv_size);
    const bool continuous_soft_rx =
        eof_data_len == HB_LA_INPUT_PARLIO_CONTINUOUS_EOF;
    if (eof_data_len > max_recv_size) {
        eof_data_len = max_recv_size;
    }
    const uint32_t delimiter_eof_data_len =
        continuous_soft_rx ? 1U : eof_data_len;
    if (!use_external_clk && HB_LA_RX_CLK_OUT_GPIO == GPIO_NUM_NC) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    hb_la_prepare_rx_pins(data_width, use_external_clk ? clk_in_gpio : GPIO_NUM_NC);

    parlio_rx_unit_config_t rx_cfg = {
        .trans_queue_depth = 4,
        .max_recv_size = max_recv_size,
        .dma_burst_size = 64,
        .data_width = data_width,
        .clk_src = use_external_clk ? PARLIO_CLK_SRC_EXTERNAL : PARLIO_CLK_SRC_DEFAULT,
        .ext_clk_freq_hz = use_external_clk ? sample_rate_hz : 0,
        .exp_clk_freq_hz = sample_rate_hz,
        .clk_in_gpio_num = use_external_clk ? clk_in_gpio : GPIO_NUM_NC,
        .clk_out_gpio_num = use_external_clk ? GPIO_NUM_NC : HB_LA_RX_CLK_OUT_GPIO,
        .valid_gpio_num = GPIO_NUM_NC,
        .flags = {
            .free_clk = 1,
            .clk_gate_en = false,
        },
    };
    for (uint32_t i = 0; i < PARLIO_RX_UNIT_MAX_DATA_WIDTH; i++) {
        rx_cfg.data_gpio_nums[i] = GPIO_NUM_NC;
    }
    for (uint32_t i = 0; i < data_width; i++) {
        rx_cfg.data_gpio_nums[i] = hb_la_rx_data_gpio(i);
    }

    esp_err_t ret = parlio_new_rx_unit(&rx_cfg, &s_rx_unit);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "new PARLIO RX unit failed");
#if !HB_LA_PINMAP_WINDOWS
    if (!use_external_clk) {
        ESP_GOTO_ON_ERROR(gpio_output_enable(HB_LA_RX_CLK_OUT_GPIO), err, TAG,
                          "enable PARLIO RX clock GPIO failed");
    }
#endif

    parlio_rx_soft_delimiter_config_t delimiter_cfg = {
        .sample_edge = sample_edge,
        .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .eof_data_len = delimiter_eof_data_len,
        .timeout_ticks = 0,
    };
    ESP_GOTO_ON_ERROR(parlio_new_rx_soft_delimiter(&delimiter_cfg,
                                                  &s_rx_delimiter),
                      err, TAG, "new PARLIO delimiter failed");
    if (continuous_soft_rx) {
        hb_la_input_disable_soft_eof(s_rx_delimiter);
    }

    parlio_rx_event_callbacks_t callbacks = {
        .on_partial_receive = hb_la_input_partial_cb,
    };
    ESP_GOTO_ON_ERROR(parlio_rx_unit_register_event_callbacks(s_rx_unit,
                                                              &callbacks, NULL),
                      err, TAG, "register PARLIO callback failed");
    return ESP_OK;

err:
    hb_la_input_destroy_parlio();
    return ret;
}

void hb_la_input_set_stop_notify_task(TaskHandle_t task)
{
    s_stop_notify_task = task;
}

static void IRAM_ATTR hb_la_input_notify_stop_from_isr(
    BaseType_t *hp_task_woken)
{
    TaskHandle_t task = s_stop_notify_task;
    if (task != NULL) {
        vTaskNotifyGiveFromISR(task, hp_task_woken);
    }
}

static bool IRAM_ATTR hb_la_input_note_direct_fault(
    BaseType_t *hp_task_woken)
{
    s_stats.direct_edata_out_of_range_count++;
    s_stats.raw_overflow++;
    s_stop_requested = true;
    hb_la_input_notify_stop_from_isr(hp_task_woken);
    return false;
}

static uint32_t IRAM_ATTR hb_la_input_raw_pressure_limit(void)
{
    return s_payload_block_count > 2U ? s_payload_block_count - 2U : 1U;
}

static bool IRAM_ATTR hb_la_input_note_direct_pressure(
    uint32_t pending_blocks, BaseType_t *hp_task_woken)
{
    s_stats.direct_overwrite_risk_count++;
    if (s_stats.full_stop_reason == HB_LA_PRLE_FULL_STOP_REASON_NONE) {
        s_stats.full_stop_reason =
            HB_LA_PRLE_FULL_STOP_REASON_RAW_RING_PRESSURE;
        s_stats.full_stop_threshold_blocks = hb_la_input_raw_pressure_limit();
        s_stats.full_stop_pending_blocks = pending_blocks;
    }
    s_stop_requested = true;
    hb_la_input_notify_stop_from_isr(hp_task_woken);
    return false;
}

static bool IRAM_ATTR hb_la_input_submit_completed_block_from_isr(
    uint32_t block_idx, BaseType_t *hp_task_woken)
{
    if (block_idx >= s_payload_block_count || s_payload == NULL) {
        return hb_la_input_note_direct_fault(hp_task_woken);
    }

    if (s_run_mode != HB_LA_INPUT_RUN_SUBMIT_DEBUG &&
        hb_la_encoder_stop_requested()) {
        s_stop_requested = true;
        hb_la_input_notify_stop_from_isr(hp_task_woken);
        return false;
    }

    const uint32_t completed = s_direct_completed_blocks;
    if (s_run_mode != HB_LA_INPUT_RUN_SUBMIT_DEBUG) {
        const uint32_t encoded = hb_la_encoder_completed_blocks();
        const uint32_t outstanding = completed - encoded;
        if (outstanding >= hb_la_input_raw_pressure_limit()) {
            return hb_la_input_note_direct_pressure(outstanding,
                                                   hp_task_woken);
        }
    }

    hb_la_raw_work_item_t item = {
        .idx = block_idx,
        .sequence = completed,
        .data = s_payload + block_idx * HB_LA_RAW_BLOCK_BYTES,
        .len = HB_LA_RAW_BLOCK_BYTES,
    };
    s_stats.direct_last_submit_offset = block_idx * HB_LA_RAW_BLOCK_BYTES;

    if (s_run_mode == HB_LA_INPUT_RUN_SUBMIT_DEBUG) {
        if (s_submit_debug_captured_blocks < s_submit_debug_requested_blocks &&
            s_submit_debug_queued_blocks < s_submit_debug_requested_blocks &&
            s_submit_debug_queued_blocks < HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS) {
            const uint32_t capture = s_submit_debug_queued_blocks;
            s_submit_debug_block_index[capture] = block_idx;
            s_submit_debug_sequence[capture] = completed;
            s_submit_debug_submit_offset[capture] =
                block_idx * HB_LA_RAW_BLOCK_BYTES;
            s_submit_debug_queued_blocks = capture + 1U;
            if (s_submit_debug_copy_queue != NULL) {
                const hb_la_input_submit_debug_copy_item_t copy_item = {
                    .capture = capture,
                    .block_idx = block_idx,
                    .bytes = s_submit_debug_capture_bytes_per_block,
                };
                if (xQueueSendFromISR(s_submit_debug_copy_queue, &copy_item,
                                      hp_task_woken) != pdTRUE) {
                    return hb_la_input_note_direct_pressure(0U,
                                                           hp_task_woken);
                }
            } else {
                s_submit_debug_captured_blocks = capture + 1U;
            }
        }
    } else if (!hb_la_encoder_submit_block_from_isr(&item, hp_task_woken)) {
        if (hb_la_encoder_stop_requested()) {
            s_stop_requested = true;
            hb_la_input_notify_stop_from_isr(hp_task_woken);
            return false;
        }
        s_stats.raw_overflow++;
        s_stop_requested = true;
        hb_la_input_notify_stop_from_isr(hp_task_woken);
        return false;
    }

    s_direct_completed_blocks = completed + 1U;
    s_stats.direct_completed_blocks = s_direct_completed_blocks;
    if (s_run_mode != HB_LA_INPUT_RUN_SUBMIT_DEBUG) {
        uint32_t queue_depth = s_direct_completed_blocks -
                               hb_la_encoder_completed_blocks();
        if (queue_depth > s_stats.raw_queue_high_watermark) {
            s_stats.raw_queue_high_watermark = queue_depth;
        }
        if (queue_depth >= hb_la_input_raw_pressure_limit()) {
            (void)hb_la_input_note_direct_pressure(queue_depth,
                                                  hp_task_woken);
        }
    } else if (s_submit_debug_queued_blocks >=
               s_submit_debug_requested_blocks) {
        s_stop_requested = true;
        hb_la_input_notify_stop_from_isr(hp_task_woken);
    }
    return true;
}

static bool IRAM_ATTR hb_la_input_finish_direct_block_from_isr(
    BaseType_t *hp_task_woken)
{
    const uint32_t block_idx = s_direct_next_block_idx;
    s_direct_block_filled = 0U;
    s_direct_next_block_idx++;
    if (s_direct_next_block_idx >= s_payload_block_count) {
        s_direct_next_block_idx = 0U;
    }

    if (s_direct_discard_current_block) {
        s_direct_discard_current_block = false;
        return true;
    }

    const uint64_t observed_block = s_direct_observed_blocks;
    s_direct_observed_blocks = observed_block + 1ULL;
    const uint64_t warmup_blocks =
        s_direct_warmup_bytes / HB_LA_RAW_BLOCK_BYTES;
    if (observed_block < warmup_blocks) {
        return true;
    }

    return hb_la_input_submit_completed_block_from_isr(block_idx,
                                                       hp_task_woken);
}

static bool IRAM_ATTR hb_la_input_partial_cb(parlio_rx_unit_handle_t rx_unit,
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
        s_stats.raw_overflow++;
        return false;
    }

    const uint32_t recv_bytes = (uint32_t)edata->recv_bytes;
    s_stats.bytes_observed += recv_bytes;
    s_stats.partial_callback_count++;
    s_stats.partial_total_bytes += recv_bytes;
    if (s_stats.partial_min_bytes == 0U || recv_bytes < s_stats.partial_min_bytes) {
        s_stats.partial_min_bytes = recv_bytes;
    }
    if (recv_bytes > s_stats.partial_max_bytes) {
        s_stats.partial_max_bytes = recv_bytes;
    }

    const uintptr_t data_addr = (uintptr_t)edata->data;
    const uintptr_t data_end = data_addr + edata->recv_bytes;
    const uintptr_t payload_addr = (uintptr_t)s_payload;
    const uintptr_t payload_end = payload_addr + s_payload_bytes;
    if (s_payload == NULL || s_payload_bytes == 0U || data_end < data_addr ||
        data_addr < payload_addr || data_end > payload_end) {
        (void)hb_la_input_note_direct_fault(&hp_task_woken);
        return false;
    }
    const uint32_t edata_offset = (uint32_t)(data_addr - payload_addr);

    if (s_run_mode == HB_LA_INPUT_RUN_DEBUG_CAPTURE) {
        if (s_debug_capture_target_bytes == 0U ||
            s_debug_capture_target_bytes > s_payload_bytes) {
            s_debug_capture_target_bytes = HB_LA_RAW_BLOCK_BYTES;
        }
        if (s_stats.bytes_observed >= s_debug_capture_target_bytes) {
            s_stop_requested = true;
        }
        return false;
    }

    if (!s_direct_origin_valid) {
        s_direct_origin_offset = edata_offset;
        s_direct_expected_offset = edata_offset;
        s_direct_next_block_idx = edata_offset / HB_LA_RAW_BLOCK_BYTES;
        s_direct_block_filled = edata_offset % HB_LA_RAW_BLOCK_BYTES;
        s_direct_discard_current_block = s_direct_block_filled != 0U;
        s_direct_origin_valid = true;
        s_stats.direct_origin_valid = 1U;
        s_stats.direct_origin_offset = edata_offset;
    }

    if (edata_offset != s_direct_expected_offset ||
        s_direct_next_block_idx >= s_payload_block_count ||
        s_direct_block_filled >= HB_LA_RAW_BLOCK_BYTES) {
        (void)hb_la_input_note_direct_fault(&hp_task_woken);
        return false;
    }

    uint32_t remaining = recv_bytes;
    while (remaining != 0U && !s_stop_requested) {
        if (s_direct_expected_offset >= s_payload_bytes) {
            s_direct_expected_offset = 0U;
        }
        uint32_t block_room = HB_LA_RAW_BLOCK_BYTES - s_direct_block_filled;
        uint32_t payload_room = s_payload_bytes - s_direct_expected_offset;
        uint32_t chunk = remaining;
        if (chunk > block_room) {
            chunk = block_room;
        }
        if (chunk > payload_room) {
            chunk = payload_room;
        }
        if (chunk == 0U) {
            (void)hb_la_input_note_direct_fault(&hp_task_woken);
            break;
        }

        s_direct_block_filled += chunk;
        s_direct_expected_offset += chunk;
        if (s_direct_expected_offset == s_payload_bytes) {
            s_direct_expected_offset = 0U;
        }
        remaining -= chunk;

        if (s_direct_block_filled == HB_LA_RAW_BLOCK_BYTES &&
            !hb_la_input_finish_direct_block_from_isr(&hp_task_woken)) {
            break;
        }
    }

    if (s_run_mode != HB_LA_INPUT_RUN_SUBMIT_DEBUG &&
        hb_la_encoder_stop_requested()) {
        s_stop_requested = true;
        hb_la_input_notify_stop_from_isr(&hp_task_woken);
    }
    return hp_task_woken == pdTRUE;
}

esp_err_t hb_la_input_init(void)
{
    return ESP_OK;
}

static bool hb_la_input_payload_bytes_valid(uint32_t payload_bytes)
{
    if (payload_bytes == 0U) {
        return true;
    }
    if ((payload_bytes % HB_LA_RAW_BLOCK_BYTES) != 0U) {
        return false;
    }
    const uint32_t blocks = payload_bytes / HB_LA_RAW_BLOCK_BYTES;
    return blocks >= HB_LA_RAW_BLOCK_MIN_COUNT &&
           blocks <= HB_LA_RAW_BLOCK_COUNT;
}

static esp_err_t hb_la_input_alloc_payload(const hb_la_config_t *config)
{
    uint32_t requested_blocks = HB_LA_RAW_BLOCK_COUNT;
    if (config != NULL && config->direct_payload_bytes != 0U) {
        ESP_RETURN_ON_FALSE(
            hb_la_input_payload_bytes_valid(config->direct_payload_bytes),
            ESP_ERR_INVALID_ARG, TAG, "invalid direct payload bytes");
        requested_blocks = config->direct_payload_bytes / HB_LA_RAW_BLOCK_BYTES;
    }

    if (s_payload != NULL && s_payload_block_count == requested_blocks) {
        memset(s_payload, 0, s_payload_bytes);
        return ESP_OK;
    }

    heap_caps_free(s_payload);
    s_payload = NULL;
    s_payload_bytes = 0U;
    s_payload_block_count = 0U;

    for (uint32_t blocks = requested_blocks; blocks >= HB_LA_RAW_BLOCK_MIN_COUNT; blocks--) {
        const uint32_t payload_bytes = blocks * HB_LA_RAW_BLOCK_BYTES;
        s_payload = heap_caps_aligned_calloc(HB_LA_CACHE_LINE_BYTES, 1,
                                             payload_bytes,
                                             MALLOC_CAP_INTERNAL |
                                             MALLOC_CAP_DMA |
                                             MALLOC_CAP_8BIT);
        if (s_payload != NULL) {
            s_payload_bytes = payload_bytes;
            s_payload_block_count = blocks;
            return ESP_OK;
        }
        if (blocks == HB_LA_RAW_BLOCK_MIN_COUNT) {
            break;
        }
    }
    return ESP_ERR_NO_MEM;
}

static esp_err_t hb_la_input_start_common(const hb_la_config_t *config,
                                          hb_la_input_run_mode_t run_mode,
                                          uint32_t debug_target_bytes,
                                          uint32_t submit_debug_blocks,
                                          uint32_t submit_debug_bytes)
{
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t sample_rate_hz = config->sample_rate_hz;
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HB_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    hb_la_input_stop();
    hb_la_input_free_submit_debug_copy_buffer();
    s_sample_rate_hz = sample_rate_hz;

    ESP_RETURN_ON_ERROR(hb_la_input_alloc_payload(config), TAG,
                        "allocate PARLIO raw payload failed");

    memset(&s_stats, 0, sizeof(s_stats));
    s_stats.direct_payload_bytes = s_payload_bytes;
    s_stats.direct_block_count = s_payload_block_count;
    s_direct_warmup_bytes = (uint64_t)s_payload_bytes *
                            HB_LA_PRLE_DIRECT_WARMUP_RINGS;
    s_direct_next_block_idx = 0U;
    s_direct_expected_offset = 0U;
    s_direct_block_filled = 0U;
    s_direct_origin_offset = 0U;
    s_direct_origin_valid = false;
    s_direct_discard_current_block = false;
    s_direct_observed_blocks = 0ULL;
    s_direct_completed_blocks = 0U;
    s_run_mode = run_mode;
    s_debug_capture_target_bytes = 0U;
    s_submit_debug_requested_blocks = 0U;
    s_submit_debug_capture_bytes_per_block = 0U;
    hb_la_input_clear_submit_debug_records();
    if (run_mode == HB_LA_INPUT_RUN_DEBUG_CAPTURE) {
        if (debug_target_bytes == 0U ||
            debug_target_bytes > s_payload_bytes - HB_LA_RAW_BLOCK_BYTES) {
            debug_target_bytes = HB_LA_RAW_BLOCK_BYTES;
        }
        debug_target_bytes &= ~(uint32_t)7U;
        if (debug_target_bytes == 0U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_debug_capture_target_bytes = debug_target_bytes;
    }
    if (run_mode == HB_LA_INPUT_RUN_SUBMIT_DEBUG) {
        if (submit_debug_blocks == 0U) {
            submit_debug_blocks = s_payload_block_count;
        }
        if (submit_debug_blocks > HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS) {
            submit_debug_blocks = HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS;
        }
        if (submit_debug_bytes == 0U ||
            submit_debug_bytes > HB_LA_RAW_BLOCK_BYTES) {
            submit_debug_bytes = HB_LA_RAW_BLOCK_BYTES;
        }
        submit_debug_bytes &= ~(uint32_t)7U;
        if (submit_debug_blocks == 0U || submit_debug_bytes == 0U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_submit_debug_requested_blocks = submit_debug_blocks;
        s_submit_debug_capture_bytes_per_block = submit_debug_bytes;
        ESP_RETURN_ON_ERROR(hb_la_input_prepare_submit_debug_copy(
                                submit_debug_blocks, submit_debug_bytes),
                            TAG, "prepare submit-debug copy failed");
    }
    s_stop_requested = false;

    const bool use_external_clk =
        config->rx_clock_mode == HB_LA_RX_CLOCK_EXTERNAL;
    const parlio_sample_edge_t sample_edge =
        config->rx_sample_edge == HB_LA_RX_SAMPLE_EDGE_NEG ?
        PARLIO_SAMPLE_EDGE_NEG : PARLIO_SAMPLE_EDGE_POS;
    const uint32_t parlio_eof_data_len = HB_LA_INPUT_PARLIO_CONTINUOUS_EOF;
    ESP_RETURN_ON_ERROR(hb_la_input_create_parlio(
                            sample_rate_hz,
                            s_payload_bytes,
                            parlio_eof_data_len,
                            HB_LA_CHANNEL_COUNT,
                            use_external_clk,
                            (gpio_num_t)config->rx_clk_gpio,
                            sample_edge), TAG,
                        "create PARLIO failed");
    ESP_RETURN_ON_ERROR(hb_la_input_prepare_bitscrambler(config), TAG,
                        "prepare BitScrambler failed");
    ESP_RETURN_ON_ERROR(parlio_rx_unit_enable(s_rx_unit, true), TAG,
                        "enable PARLIO RX failed");

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = false,
    };
    s_active = true;
    esp_err_t ret = parlio_rx_unit_receive(s_rx_unit, s_payload,
                                           s_payload_bytes, &recv_cfg);
    if (ret != ESP_OK) {
        s_active = false;
        hb_la_input_stop();
        return ret;
    }
    ret = bitscrambler_start(s_rx_bitscrambler);
    if (ret != ESP_OK) {
        s_active = false;
        hb_la_input_stop();
        return ret;
    }
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    if (ret != ESP_OK) {
        s_active = false;
        hb_la_input_stop();
        return ret;
    }
#if !HB_LA_PINMAP_WINDOWS
    if (config->rx_clock_mode != HB_LA_RX_CLOCK_EXTERNAL) {
        hb_la_input_force_rx_clk_output();
    }
#endif
    ESP_LOGI(TAG, "PARLIO RX started rate=%" PRIu32 " payload=%" PRIu32
             " blocks=%" PRIu32 " eof=%u clock=%s gpio=%" PRIu32
             " edge=%s mode=%u debug_target=%" PRIu32
             " submit_debug=%" PRIu32 "x%" PRIu32,
             sample_rate_hz, s_payload_bytes, s_payload_block_count,
             parlio_eof_data_len,
             config->rx_clock_mode == HB_LA_RX_CLOCK_EXTERNAL ? "external" : "internal",
             config->rx_clk_gpio,
             config->rx_sample_edge == HB_LA_RX_SAMPLE_EDGE_NEG ? "neg" : "pos",
             (uint32_t)run_mode, s_debug_capture_target_bytes,
             s_submit_debug_requested_blocks,
             s_submit_debug_capture_bytes_per_block);
    return ESP_OK;
}

esp_err_t hb_la_input_start(const hb_la_config_t *config)
{
    return hb_la_input_start_common(config, HB_LA_INPUT_RUN_PRODUCT, 0U, 0U,
                                    0U);
}

esp_err_t hb_la_input_debug_start(const hb_la_config_t *config,
                                  uint32_t target_bytes)
{
    return hb_la_input_start_common(config, HB_LA_INPUT_RUN_DEBUG_CAPTURE,
                                    target_bytes, 0U, 0U);
}

esp_err_t hb_la_input_submit_debug_start(const hb_la_config_t *config,
                                         uint32_t target_blocks,
                                         uint32_t bytes_per_block)
{
    return hb_la_input_start_common(config, HB_LA_INPUT_RUN_SUBMIT_DEBUG, 0U,
                                    target_blocks, bytes_per_block);
}

void hb_la_input_stop(void)
{
    s_active = false;
    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter,
                                                  false);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    hb_la_input_stop_bitscrambler();
    hb_la_input_destroy_parlio();
    hb_la_input_stop_submit_debug_copy_task();
}

void hb_la_input_release(void)
{
    hb_la_input_stop();
    heap_caps_free(s_payload);
    s_payload = NULL;
    s_payload_bytes = 0U;
    s_payload_block_count = 0U;
    hb_la_input_free_submit_debug_copy_buffer();
}

void hb_la_input_get_stats(hb_la_input_stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    *stats = s_stats;
    stats->stop_requested = s_stop_requested;
}

void hb_la_input_get_debug_capture_info(hbprobe_la_debug_capture_info_t *info)
{
    if (info == NULL) {
        return;
    }
    hb_la_input_stats_t stats = { 0 };
    hb_la_input_get_stats(&stats);
    memset(info, 0, sizeof(*info));
    uint32_t requested_len = s_debug_capture_target_bytes;
    if (requested_len == 0U || requested_len > s_payload_bytes) {
        requested_len = s_payload_bytes;
    }
    uint32_t captured_len = requested_len;
    if (stats.bytes_observed < captured_len) {
        captured_len = (uint32_t)stats.bytes_observed;
    }
    info->magic = HBPROBE_LA_DEBUG_CAPTURE_MAGIC;
    info->version = HB_LA_VERSION;
    info->state = s_active ? 1U : 0U;
    info->sample_rate_hz = s_sample_rate_hz;
    info->requested_len = requested_len;
    info->captured_len = captured_len;
    info->captured = (s_payload != NULL && requested_len != 0U &&
                      !s_active && stats.bytes_observed >= requested_len) ? 1U : 0U;
    info->overflow = stats.raw_overflow;
}

uint32_t hb_la_input_read_debug_capture(uint32_t offset, uint8_t *dst,
                                        uint32_t len)
{
    if (dst == NULL || len == 0U || s_payload == NULL ||
        offset >= s_payload_bytes) {
        return 0U;
    }
    uint32_t read_len = s_payload_bytes - offset;
    if (read_len > len) {
        read_len = len;
    }
    hb_la_input_msync_m2c(s_payload + offset, read_len);
    memcpy(dst, s_payload + offset, read_len);
    return read_len;
}

void hb_la_input_get_submit_debug_info(hbprobe_la_submit_debug_info_t *info)
{
    if (info == NULL) {
        return;
    }
    hb_la_input_stats_t stats = { 0 };
    hb_la_input_get_stats(&stats);
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_SUBMIT_DEBUG_MAGIC;
    info->version = HB_LA_VERSION;
    info->state = s_active ? 1U : 0U;
    info->sample_rate_hz = s_sample_rate_hz;
    info->requested_blocks = s_submit_debug_requested_blocks;
    info->captured_blocks = s_submit_debug_captured_blocks;
    info->capture_bytes_per_block = s_submit_debug_capture_bytes_per_block;
    info->raw_block_bytes = HB_LA_RAW_BLOCK_BYTES;
    info->direct_payload_bytes = s_payload_bytes;
    info->direct_block_count = s_payload_block_count;
    info->captured_len = s_submit_debug_captured_blocks *
                         s_submit_debug_capture_bytes_per_block;
    info->captured = (!s_active && s_submit_debug_requested_blocks != 0U &&
                      s_submit_debug_captured_blocks >=
                      s_submit_debug_requested_blocks) ? 1U : 0U;
    info->overflow = stats.raw_overflow;
    info->direct_origin_valid = stats.direct_origin_valid;
    info->direct_origin_offset = stats.direct_origin_offset;
    info->first_sequence = s_submit_debug_captured_blocks ?
        s_submit_debug_sequence[0] : UINT32_MAX;
    info->last_sequence = s_submit_debug_captured_blocks ?
        s_submit_debug_sequence[s_submit_debug_captured_blocks - 1U] :
        UINT32_MAX;
    info->first_submit_offset = s_submit_debug_captured_blocks ?
        s_submit_debug_submit_offset[0] : UINT32_MAX;
    info->last_submit_offset = s_submit_debug_captured_blocks ?
        s_submit_debug_submit_offset[s_submit_debug_captured_blocks - 1U] :
        UINT32_MAX;
    info->bytes_observed = stats.bytes_observed;
    info->partial_callback_count = stats.partial_callback_count;
    info->partial_min_bytes = stats.partial_min_bytes;
    info->partial_max_bytes = stats.partial_max_bytes;
    for (uint32_t i = 0; i < HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS; i++) {
        info->block_index[i] = s_submit_debug_block_index[i];
        info->sequence[i] = s_submit_debug_sequence[i];
        info->submit_offset[i] = s_submit_debug_submit_offset[i];
    }
}

uint32_t hb_la_input_read_submit_debug_capture(uint32_t offset, uint8_t *dst,
                                               uint32_t len)
{
    if (dst == NULL || len == 0U || s_payload == NULL ||
        s_submit_debug_capture_bytes_per_block == 0U ||
        s_submit_debug_captured_blocks == 0U) {
        return 0U;
    }

    const uint32_t total_len = s_submit_debug_captured_blocks *
                               s_submit_debug_capture_bytes_per_block;
    if (offset >= total_len) {
        return 0U;
    }

    uint32_t remaining = total_len - offset;
    if (remaining > len) {
        remaining = len;
    }
    if (s_submit_debug_copy_buffer != NULL) {
        memcpy(dst, s_submit_debug_copy_buffer + offset, remaining);
        return remaining;
    }

    uint32_t copied = 0U;
    while (copied < remaining) {
        const uint32_t virtual_offset = offset + copied;
        const uint32_t capture_block =
            virtual_offset / s_submit_debug_capture_bytes_per_block;
        const uint32_t in_block =
            virtual_offset % s_submit_debug_capture_bytes_per_block;
        if (capture_block >= s_submit_debug_captured_blocks ||
            capture_block >= HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS) {
            break;
        }
        const uint32_t raw_block = s_submit_debug_block_index[capture_block];
        if (raw_block >= s_payload_block_count) {
            break;
        }
        uint32_t chunk = s_submit_debug_capture_bytes_per_block - in_block;
        if (chunk > remaining - copied) {
            chunk = remaining - copied;
        }
        const uint32_t payload_offset =
            raw_block * HB_LA_RAW_BLOCK_BYTES + in_block;
        if (payload_offset >= s_payload_bytes ||
            chunk > s_payload_bytes - payload_offset) {
            break;
        }
        hb_la_input_msync_m2c(s_payload + payload_offset, chunk);
        memcpy(dst + copied, s_payload + payload_offset, chunk);
        copied += chunk;
    }
    return copied;
}

bool hb_la_input_stop_requested(void)
{
    return s_stop_requested;
}
