#include "hbprobe_la.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/bitscrambler.h"
#include "driver/dedic_gpio.h"
#include "driver/parlio_rx.h"
#include "hbprobe_dedicated_io.h"
#include "hbprobe_dap.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal/gpio_types.h"
#include "hal/bitscrambler_peri_select.h"
#include "hal/dedic_gpio_cpu_ll.h"
#include "soc/gpio_struct.h"
#include "soc/soc_caps.h"
#include "tusb.h"
#include "device/usbd_pvt.h"

static const char *TAG = "hbprobe_la";

BITSCRAMBLER_PROGRAM(s_la_rx_chmajor_4s_16ch_program, "la_rx_chmajor_4s_16ch");

#define HBPROBE_LA_VERSION 1U
#define HBPROBE_LA_CHANNEL_COUNT 16U
#define HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ (10U * 1000U * 1000U)
#define HBPROBE_LA_DEFAULT_CHANNEL_MASK 0x0000FFFFU
#define HBPROBE_LA_RAW_BLOCK_SIZE 4096U
#define HBPROBE_LA_RAW_BLOCK_COUNT 8U
#define HBPROBE_LA_COMP_BLOCK_SIZE 65536U
#define HBPROBE_LA_COMP_BLOCK_COUNT 8U
#define HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE HBPROBE_LA_RAW_BLOCK_SIZE
#define HBPROBE_LA_CACHE_LINE_SIZE 64U
#define HBPROBE_LA_FRAME_MAGIC 0x314C4248U
#define HBPROBE_LA_FRAME_HEADER_SIZE 48U
#define HBPROBE_LA_CHANNEL_HEADER_SIZE 12U
#define HBPROBE_LA_PATTERN_GPIO_MASK ((1UL << 26) | (1UL << 27) | (1UL << 28) | (1UL << 29))

typedef enum {
    HBPROBE_LA_BLOCK_FREE = 0,
    HBPROBE_LA_BLOCK_FILLING,
    HBPROBE_LA_BLOCK_READY_UNSYNCED,
    HBPROBE_LA_BLOCK_SYNCING,
    HBPROBE_LA_BLOCK_READY_SYNCED,
    HBPROBE_LA_BLOCK_USB_IN_FLIGHT,
} hbprobe_la_block_state_t;

typedef enum {
    HBPROBE_LA_ENCODING_RAW = 0,
    HBPROBE_LA_ENCODING_RLE = 1,
} hbprobe_la_encoding_t;

typedef struct {
    uint8_t *data;
    size_t len;
} hbprobe_la_raw_block_t;

typedef struct {
    uint8_t *data;
    size_t len;
    uint32_t sequence;
    volatile hbprobe_la_block_state_t state;
} hbprobe_la_comp_block_t;

typedef struct {
    uint64_t raw_bytes;
    uint64_t compressed_bytes;
    uint64_t usb_bytes;
    uint32_t frames;
    uint32_t rx_overflow;
    uint32_t comp_overflow;
    uint32_t usb_overflow;
    uint32_t last_error;
} hbprobe_la_counters_t;

static const gpio_num_t s_la_data_gpios[HBPROBE_LA_CHANNEL_COUNT] = {
    GPIO_NUM_39, GPIO_NUM_40, GPIO_NUM_41, GPIO_NUM_42,
    GPIO_NUM_43, GPIO_NUM_44, GPIO_NUM_45, GPIO_NUM_46,
    GPIO_NUM_47, GPIO_NUM_48, GPIO_NUM_49, GPIO_NUM_50,
    GPIO_NUM_51, GPIO_NUM_52, GPIO_NUM_53, GPIO_NUM_54,
};

static const gpio_num_t s_la_loopback_gpios[4] = {
    GPIO_NUM_26, GPIO_NUM_27, GPIO_NUM_28, GPIO_NUM_29,
};

static QueueHandle_t s_raw_free_q;
static QueueHandle_t s_raw_ready_q;
static QueueHandle_t s_comp_free_q;
static QueueHandle_t s_comp_unsynced_q;
static QueueHandle_t s_comp_synced_q;
static TaskHandle_t s_encode_task;
static TaskHandle_t s_sync_task;
static TaskHandle_t s_usb_task;
static hbprobe_la_raw_block_t s_raw_blocks[HBPROBE_LA_RAW_BLOCK_COUNT];
static hbprobe_la_comp_block_t s_comp_blocks[HBPROBE_LA_COMP_BLOCK_COUNT];
static parlio_rx_unit_handle_t s_rx_unit;
static parlio_rx_delimiter_handle_t s_rx_delimiter;
static bitscrambler_handle_t s_rx_bitscrambler;
static uint8_t *s_parlio_payload;
static uint8_t *s_debug_capture;
static volatile bool s_initialized;
static volatile bool s_active;
static volatile bool s_debug_capture_active;
static volatile bool s_debug_capture_done;
static volatile bool s_usb_open;
static volatile bool s_usb_inflight;
static volatile int s_usb_inflight_idx = -1;
static uint32_t s_sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
static uint32_t s_channel_mask = HBPROBE_LA_DEFAULT_CHANNEL_MASK;
static uint32_t s_sequence;
static uint32_t s_debug_capture_sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
static uint32_t s_debug_capture_requested_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
static uint32_t s_debug_capture_len;
static uint32_t s_debug_capture_overflow;
static uint32_t s_debug_capture_last_error;
static uint32_t s_loopback_value_mask;
static bool s_loopback_enabled;
static esp_timer_handle_t s_pattern_timer;
static uint32_t s_pattern_mode;
static uint32_t s_pattern_frequency_hz;
static uint32_t s_pattern_value_mask;
static uint32_t s_pattern_step;
static bool s_pattern_enabled;
static dedic_gpio_bundle_handle_t s_pattern_dedicated_bundle;
static uint32_t s_pattern_dedicated_out_mask;
static uint32_t s_pattern_dedicated_out_offset;
static esp_err_t s_pattern_dedicated_init_err = ESP_ERR_INVALID_STATE;
static bool s_pattern_dedicated_ready;
static TaskHandle_t s_pattern_task;
static volatile bool s_pattern_task_stop;
static hbprobe_la_counters_t s_counters;

static inline size_t hbprobe_la_cache_sync_len(size_t len)
{
    return (len + HBPROBE_LA_CACHE_LINE_SIZE - 1U) & ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
}

static void hbprobe_la_stop_bitscrambler(void);
static esp_err_t hbprobe_la_alloc_debug_buffers(void);

static void hbprobe_la_put_u16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static void hbprobe_la_put_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static void hbprobe_la_put_u64(uint8_t *dst, uint64_t value)
{
    hbprobe_la_put_u32(dst, (uint32_t)value);
    hbprobe_la_put_u32(dst + 4, (uint32_t)(value >> 32));
}

static bool hbprobe_la_varint_put(uint8_t *dst, size_t capacity, size_t *offset, uint32_t value)
{
    do {
        if (*offset >= capacity) {
            return false;
        }
        uint8_t byte = (uint8_t)(value & 0x7FU);
        value >>= 7;
        if (value != 0U) {
            byte |= 0x80U;
        }
        dst[(*offset)++] = byte;
    } while (value != 0U);
    return true;
}

static uint8_t hbprobe_la_channel_bit_at(const uint8_t *raw, uint32_t sample, uint32_t channel)
{
    const uint32_t group = sample >> 2;
    const uint32_t bit_in_group = sample & 3U;
    const uint32_t pair = channel >> 1;
    const uint32_t shift = ((channel & 1U) << 2) + bit_in_group;
    return (uint8_t)((raw[group * 8U + pair] >> shift) & 1U);
}

static bool hbprobe_la_encode_rle_channel(const uint8_t *raw, uint32_t sample_count,
                                          uint32_t channel, uint8_t *dst, size_t capacity,
                                          size_t *encoded_len, uint8_t *initial_level,
                                          uint32_t *run_count)
{
    if (sample_count == 0U) {
        *encoded_len = 0;
        *initial_level = 0;
        *run_count = 0;
        return true;
    }

    size_t offset = 0;
    uint8_t level = hbprobe_la_channel_bit_at(raw, 0, channel);
    uint8_t current = level;
    uint32_t run = 1;
    uint32_t runs = 0;

    for (uint32_t i = 1; i < sample_count; i++) {
        uint8_t bit = hbprobe_la_channel_bit_at(raw, i, channel);
        if (bit == current && run < UINT32_MAX) {
            run++;
            continue;
        }
        if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
            return false;
        }
        runs++;
        current = bit;
        run = 1;
    }

    if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
        return false;
    }
    runs++;

    *encoded_len = offset;
    *initial_level = level;
    *run_count = runs;
    return true;
}

static bool hbprobe_la_encode_raw_channel(const uint8_t *raw, uint32_t sample_count,
                                          uint32_t channel, uint8_t *dst, size_t capacity,
                                          size_t *encoded_len, uint8_t *initial_level)
{
    const size_t raw_len = (sample_count + 7U) / 8U;
    if (raw_len > capacity) {
        return false;
    }
    memset(dst, 0, raw_len);
    for (uint32_t i = 0; i < sample_count; i++) {
        if (hbprobe_la_channel_bit_at(raw, i, channel) != 0U) {
            dst[i >> 3] |= (uint8_t)(1U << (i & 7U));
        }
    }
    *encoded_len = raw_len;
    *initial_level = sample_count ? hbprobe_la_channel_bit_at(raw, 0, channel) : 0U;
    return true;
}

static void hbprobe_la_write_frame_header(uint8_t *dst, uint32_t sequence,
                                          uint32_t sample_count, uint32_t payload_len,
                                          uint32_t raw_len, uint32_t flags)
{
    hbprobe_la_put_u32(dst + 0, HBPROBE_LA_FRAME_MAGIC);
    hbprobe_la_put_u16(dst + 4, HBPROBE_LA_VERSION);
    hbprobe_la_put_u16(dst + 6, HBPROBE_LA_FRAME_HEADER_SIZE);
    hbprobe_la_put_u32(dst + 8, sequence);
    hbprobe_la_put_u32(dst + 12, s_sample_rate_hz);
    hbprobe_la_put_u32(dst + 16, s_channel_mask);
    hbprobe_la_put_u32(dst + 20, sample_count);
    hbprobe_la_put_u32(dst + 24, payload_len);
    hbprobe_la_put_u32(dst + 28, flags);
    hbprobe_la_put_u32(dst + 32, raw_len);
    hbprobe_la_put_u32(dst + 36, s_counters.rx_overflow);
    hbprobe_la_put_u64(dst + 40, s_counters.raw_bytes);
}

static void hbprobe_la_write_channel_header(uint8_t *dst, uint8_t channel,
                                            uint8_t encoding, uint8_t initial_level,
                                            uint32_t encoded_len, uint32_t run_count)
{
    dst[0] = channel;
    dst[1] = encoding;
    dst[2] = initial_level;
    dst[3] = 0;
    hbprobe_la_put_u32(dst + 4, encoded_len);
    hbprobe_la_put_u32(dst + 8, run_count);
}

static bool hbprobe_la_encode_block(const uint8_t *raw, size_t raw_len,
                                    hbprobe_la_comp_block_t *block)
{
    const uint32_t group_count = (uint32_t)(raw_len / 8U);
    const uint32_t sample_count = group_count * 4U;
    uint8_t *dst = block->data;
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;
    uint32_t flags = 0;

    if (raw_len < 8U || (raw_len & 7U) != 0U) {
        return false;
    }

    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if ((s_channel_mask & (1UL << ch)) == 0U) {
            continue;
        }
        if (off + HBPROBE_LA_CHANNEL_HEADER_SIZE >= HBPROBE_LA_COMP_BLOCK_SIZE) {
            return false;
        }

        const size_t channel_header_off = off;
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;

        size_t rle_len = 0;
        uint8_t initial_level = 0;
        uint32_t run_count = 0;
        bool use_rle = hbprobe_la_encode_rle_channel(raw, sample_count, ch, dst + off,
                                                     HBPROBE_LA_COMP_BLOCK_SIZE - off,
                                                     &rle_len, &initial_level, &run_count);
        const size_t raw_channel_len = (sample_count + 7U) / 8U;
        if (use_rle && rle_len < raw_channel_len) {
            hbprobe_la_write_channel_header(dst + channel_header_off, (uint8_t)ch,
                                            HBPROBE_LA_ENCODING_RLE, initial_level,
                                            (uint32_t)rle_len, run_count);
            off += rle_len;
        } else {
            size_t encoded_len = 0;
            if (!hbprobe_la_encode_raw_channel(raw, sample_count, ch, dst + off,
                                               HBPROBE_LA_COMP_BLOCK_SIZE - off,
                                               &encoded_len, &initial_level)) {
                return false;
            }
            hbprobe_la_write_channel_header(dst + channel_header_off, (uint8_t)ch,
                                            HBPROBE_LA_ENCODING_RAW, initial_level,
                                            (uint32_t)encoded_len, 0);
            off += encoded_len;
            flags |= 1U;
        }
    }

    hbprobe_la_write_frame_header(dst, block->sequence, sample_count,
                                  (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE),
                                  (uint32_t)raw_len, flags);
    block->len = off;
    return true;
}

static void hbprobe_la_free_comp_block(uint32_t idx)
{
    if (idx >= HBPROBE_LA_COMP_BLOCK_COUNT) {
        return;
    }
    s_comp_blocks[idx].len = 0;
    s_comp_blocks[idx].state = HBPROBE_LA_BLOCK_FREE;
    (void)xQueueSend(s_comp_free_q, &idx, 0);
}

static void hbprobe_la_free_raw_block(uint32_t idx)
{
    if (idx >= HBPROBE_LA_RAW_BLOCK_COUNT) {
        return;
    }
    s_raw_blocks[idx].len = 0;
    (void)xQueueSend(s_raw_free_q, &idx, 0);
}

static bool IRAM_ATTR hbprobe_la_parlio_partial_cb(parlio_rx_unit_handle_t rx_unit,
                                                   const parlio_rx_event_data_t *edata,
                                                   void *user_data)
{
    (void)rx_unit;
    (void)user_data;
    BaseType_t hp_task_woken = pdFALSE;

    if (!s_active || edata == NULL || edata->data == NULL || edata->recv_bytes == 0U) {
        if (!s_debug_capture_active || edata == NULL || edata->data == NULL ||
            edata->recv_bytes == 0U || s_debug_capture == NULL) {
            return false;
        }

        size_t copy_len = edata->recv_bytes;
        if (copy_len > s_debug_capture_requested_len) {
            copy_len = s_debug_capture_requested_len;
            s_debug_capture_overflow++;
        }
        if (copy_len > HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE) {
            copy_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
            s_debug_capture_overflow++;
        }
        copy_len &= ~(size_t)7U;
        if (copy_len > 0U) {
            memcpy(s_debug_capture, edata->data, copy_len);
        }
        s_debug_capture_len = (uint32_t)copy_len;
        s_debug_capture_done = true;
        s_debug_capture_active = false;
        return false;
    }

    uint32_t idx = 0;
    if (xQueueReceiveFromISR(s_raw_free_q, &idx, &hp_task_woken) != pdTRUE) {
        s_counters.rx_overflow++;
        return hp_task_woken == pdTRUE;
    }

    size_t copy_len = edata->recv_bytes;
    if (copy_len > HBPROBE_LA_RAW_BLOCK_SIZE) {
        copy_len = HBPROBE_LA_RAW_BLOCK_SIZE;
        s_counters.rx_overflow++;
    }
    memcpy(s_raw_blocks[idx].data, edata->data, copy_len);
    s_raw_blocks[idx].len = copy_len & ~(size_t)7U;
    if (s_raw_blocks[idx].len > 0U) {
        if (xQueueSendFromISR(s_raw_ready_q, &idx, &hp_task_woken) != pdTRUE) {
            s_counters.rx_overflow++;
            s_raw_blocks[idx].len = 0;
            (void)xQueueSendFromISR(s_raw_free_q, &idx, &hp_task_woken);
        }
    } else {
        (void)xQueueSendFromISR(s_raw_free_q, &idx, &hp_task_woken);
    }

    return hp_task_woken == pdTRUE;
}

static void hbprobe_la_encode_task(void *arg)
{
    (void)arg;
    uint32_t raw_idx = 0;

    while (true) {
        if (xQueueReceive(s_raw_ready_q, &raw_idx, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        uint32_t comp_idx = 0;
        if (xQueueReceive(s_comp_free_q, &comp_idx, 0) != pdTRUE) {
            s_counters.comp_overflow++;
            hbprobe_la_free_raw_block(raw_idx);
            continue;
        }

        hbprobe_la_comp_block_t *comp = &s_comp_blocks[comp_idx];
        comp->state = HBPROBE_LA_BLOCK_FILLING;
        comp->sequence = s_sequence++;

        s_counters.raw_bytes += s_raw_blocks[raw_idx].len;
        bool ok = hbprobe_la_encode_block(s_raw_blocks[raw_idx].data,
                                          s_raw_blocks[raw_idx].len,
                                          comp);
        hbprobe_la_free_raw_block(raw_idx);

        if (!ok || comp->len == 0U) {
            s_counters.comp_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
            continue;
        }

        comp->state = HBPROBE_LA_BLOCK_READY_UNSYNCED;
        s_counters.frames++;
        s_counters.compressed_bytes += comp->len;
        if (xQueueSend(s_comp_unsynced_q, &comp_idx, 0) != pdTRUE) {
            s_counters.comp_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
        }
    }
}

static void hbprobe_la_sync_task(void *arg)
{
    (void)arg;
    uint32_t comp_idx = 0;

    while (true) {
        if (xQueueReceive(s_comp_unsynced_q, &comp_idx, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        hbprobe_la_comp_block_t *comp = &s_comp_blocks[comp_idx];
        comp->state = HBPROBE_LA_BLOCK_SYNCING;
        esp_err_t ret = esp_cache_msync(comp->data, hbprobe_la_cache_sync_len(comp->len),
                                        ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                                        ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        if (ret != ESP_OK) {
            s_counters.last_error = (uint32_t)ret;
            hbprobe_la_free_comp_block(comp_idx);
            continue;
        }

        comp->state = HBPROBE_LA_BLOCK_READY_SYNCED;
        if (xQueueSend(s_comp_synced_q, &comp_idx, 0) != pdTRUE) {
            s_counters.usb_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
        }
    }
}

static void hbprobe_la_usb_task(void *arg)
{
    (void)arg;
    uint32_t comp_idx = 0;

    while (true) {
        if (xQueueReceive(s_comp_synced_q, &comp_idx, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        hbprobe_la_comp_block_t *comp = &s_comp_blocks[comp_idx];
        if (!s_active || !s_usb_open) {
            hbprobe_la_free_comp_block(comp_idx);
            continue;
        }

        while (s_active && s_usb_open) {
            if (usbd_edpt_claim(0, HBPROBE_LA_EP_IN0)) {
                comp->state = HBPROBE_LA_BLOCK_USB_IN_FLIGHT;
                s_usb_inflight = true;
                s_usb_inflight_idx = (int)comp_idx;
                if (usbd_edpt_xfer(0, HBPROBE_LA_EP_IN0, comp->data, comp->len)) {
                    break;
                }
                usbd_edpt_release(0, HBPROBE_LA_EP_IN0);
                s_usb_inflight = false;
                s_usb_inflight_idx = -1;
            }
            vTaskDelay(pdMS_TO_TICKS(1));
        }

        if (!s_usb_inflight || s_usb_inflight_idx != (int)comp_idx) {
            s_counters.usb_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
            continue;
        }

        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

static esp_err_t hbprobe_la_alloc_buffers(void)
{
    for (uint32_t i = 0; i < HBPROBE_LA_RAW_BLOCK_COUNT; i++) {
        if (s_raw_blocks[i].data == NULL) {
            s_raw_blocks[i].data = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                            HBPROBE_LA_RAW_BLOCK_SIZE,
                                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            ESP_RETURN_ON_FALSE(s_raw_blocks[i].data, ESP_ERR_NO_MEM, TAG, "no raw block memory");
        }
    }

    for (uint32_t i = 0; i < HBPROBE_LA_COMP_BLOCK_COUNT; i++) {
        if (s_comp_blocks[i].data == NULL) {
            s_comp_blocks[i].data = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                             HBPROBE_LA_COMP_BLOCK_SIZE,
                                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (s_comp_blocks[i].data == NULL) {
                s_comp_blocks[i].data = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                                 HBPROBE_LA_COMP_BLOCK_SIZE,
                                                                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            }
            ESP_RETURN_ON_FALSE(s_comp_blocks[i].data, ESP_ERR_NO_MEM, TAG, "no compressed block memory");
        }
    }

    ESP_RETURN_ON_ERROR(hbprobe_la_alloc_debug_buffers(), TAG, "alloc debug buffers failed");

    return ESP_OK;
}

static esp_err_t hbprobe_la_alloc_debug_buffers(void)
{
    if (s_parlio_payload == NULL) {
        s_parlio_payload = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                    HBPROBE_LA_RAW_BLOCK_SIZE,
                                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        ESP_RETURN_ON_FALSE(s_parlio_payload, ESP_ERR_NO_MEM, TAG, "no PARLIO payload memory");
    }
    if (s_debug_capture == NULL) {
        s_debug_capture = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                   HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE,
                                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        ESP_RETURN_ON_FALSE(s_debug_capture, ESP_ERR_NO_MEM, TAG, "no LA debug capture memory");
    }

    return ESP_OK;
}

static void hbprobe_la_reset_queues(void)
{
    xQueueReset(s_raw_free_q);
    xQueueReset(s_raw_ready_q);
    xQueueReset(s_comp_free_q);
    xQueueReset(s_comp_unsynced_q);
    xQueueReset(s_comp_synced_q);

    for (uint32_t i = 0; i < HBPROBE_LA_RAW_BLOCK_COUNT; i++) {
        s_raw_blocks[i].len = 0;
        (void)xQueueSend(s_raw_free_q, &i, 0);
    }

    for (uint32_t i = 0; i < HBPROBE_LA_COMP_BLOCK_COUNT; i++) {
        s_comp_blocks[i].len = 0;
        s_comp_blocks[i].state = HBPROBE_LA_BLOCK_FREE;
        (void)xQueueSend(s_comp_free_q, &i, 0);
    }
}

static esp_err_t hbprobe_la_create_parlio(uint32_t sample_rate_hz)
{
    esp_err_t ret = ESP_OK;
    parlio_rx_unit_config_t rx_cfg = {
        .trans_queue_depth = 4,
        .max_recv_size = HBPROBE_LA_RAW_BLOCK_SIZE,
        .dma_burst_size = 64,
        .data_width = HBPROBE_LA_CHANNEL_COUNT,
        .clk_src = PARLIO_CLK_SRC_DEFAULT,
        .ext_clk_freq_hz = 0,
        .exp_clk_freq_hz = sample_rate_hz,
        .clk_in_gpio_num = GPIO_NUM_NC,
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
    for (uint32_t i = 0; i < HBPROBE_LA_CHANNEL_COUNT; i++) {
        rx_cfg.data_gpio_nums[i] = s_la_data_gpios[i];
    }

    ESP_GOTO_ON_ERROR(parlio_new_rx_unit(&rx_cfg, &s_rx_unit), err, TAG, "new PARLIO RX unit failed");

    parlio_rx_soft_delimiter_config_t delimiter_cfg = {
        .sample_edge = PARLIO_SAMPLE_EDGE_POS,
        .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .eof_data_len = HBPROBE_LA_RAW_BLOCK_SIZE,
        .timeout_ticks = 0,
    };
    ESP_GOTO_ON_ERROR(parlio_new_rx_soft_delimiter(&delimiter_cfg, &s_rx_delimiter),
                      err, TAG, "new PARLIO soft delimiter failed");

    parlio_rx_event_callbacks_t callbacks = {
        .on_partial_receive = hbprobe_la_parlio_partial_cb,
    };
    ESP_GOTO_ON_ERROR(parlio_rx_unit_register_event_callbacks(s_rx_unit, &callbacks, NULL),
                      err, TAG, "register PARLIO callback failed");
    return ESP_OK;

err:
    if (s_rx_delimiter != NULL) {
        (void)parlio_del_rx_delimiter(s_rx_delimiter);
        s_rx_delimiter = NULL;
    }
    if (s_rx_unit != NULL) {
        (void)parlio_del_rx_unit(s_rx_unit);
        s_rx_unit = NULL;
    }
    return ret;
}

static void hbprobe_la_destroy_parlio(void)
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

static esp_err_t hbprobe_la_start_bitscrambler(void)
{
    if (s_rx_bitscrambler != NULL) {
        return ESP_OK;
    }

    bitscrambler_config_t bs_cfg = {
        .dir = BITSCRAMBLER_DIR_RX,
        .attach_to = SOC_BITSCRAMBLER_ATTACH_PARL_IO,
    };
    esp_err_t ret = bitscrambler_new(&bs_cfg, &s_rx_bitscrambler);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "create RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_enable(s_rx_bitscrambler),
                      err, TAG, "enable RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_load_program(s_rx_bitscrambler,
                                                s_la_rx_chmajor_4s_16ch_program),
                      err, TAG, "load RX BitScrambler program failed");
    ESP_GOTO_ON_ERROR(bitscrambler_reset(s_rx_bitscrambler),
                      err, TAG, "reset RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_start(s_rx_bitscrambler),
                      err, TAG, "start RX BitScrambler failed");
    return ESP_OK;

err:
    hbprobe_la_stop_bitscrambler();
    return ret;
}

static void hbprobe_la_stop_bitscrambler(void)
{
    if (s_rx_bitscrambler == NULL) {
        return;
    }

    (void)bitscrambler_reset(s_rx_bitscrambler);
    (void)bitscrambler_disable(s_rx_bitscrambler);
    bitscrambler_free(s_rx_bitscrambler);
    s_rx_bitscrambler = NULL;
}

static esp_err_t hbprobe_la_start(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
    }

    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_RETURN_ON_ERROR(hbprobe_la_alloc_buffers(), TAG, "alloc LA buffers failed");
    hbprobe_la_reset_queues();
    memset(&s_counters, 0, sizeof(s_counters));
    s_sequence = 0;
    s_sample_rate_hz = sample_rate_hz;
    s_channel_mask = HBPROBE_LA_DEFAULT_CHANNEL_MASK;

    ESP_RETURN_ON_ERROR(hbprobe_la_create_parlio(sample_rate_hz), TAG, "create PARLIO failed");
    esp_err_t bs_ret = hbprobe_la_start_bitscrambler();
    if (bs_ret != ESP_OK) {
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        return bs_ret;
    }
    esp_err_t ret = parlio_rx_unit_enable(s_rx_unit, true);
    if (ret != ESP_OK) {
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        return ret;
    }
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    if (ret != ESP_OK) {
        (void)parlio_rx_unit_disable(s_rx_unit);
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        return ret;
    }

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = true,
    };

    s_active = true;
    ret = parlio_rx_unit_receive(s_rx_unit, s_parlio_payload,
                                 HBPROBE_LA_RAW_BLOCK_SIZE, &recv_cfg);
    if (ret != ESP_OK) {
        s_active = false;
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
        (void)parlio_rx_unit_disable(s_rx_unit);
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        return ret;
    }

    ESP_LOGI(TAG, "LA stream started: %" PRIu32 " Hz, mask=0x%08" PRIx32,
             s_sample_rate_hz, s_channel_mask);
    return ESP_OK;
}

static esp_err_t hbprobe_la_stop(void)
{
    if (!s_active && s_rx_unit == NULL) {
        return ESP_OK;
    }

    s_active = false;
    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    hbprobe_la_stop_bitscrambler();
    hbprobe_la_destroy_parlio();
    ESP_LOGI(TAG, "LA stream stopped");
    return ESP_OK;
}

static esp_err_t hbprobe_la_debug_capture_clear(void)
{
    s_debug_capture_active = false;
    s_debug_capture_done = false;
    s_debug_capture_len = 0;
    s_debug_capture_requested_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
    s_debug_capture_overflow = 0;
    s_debug_capture_last_error = 0;

    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    hbprobe_la_stop_bitscrambler();
    hbprobe_la_destroy_parlio();
    return ESP_OK;
}

static esp_err_t hbprobe_la_debug_capture_start(uint32_t sample_rate_hz, uint32_t capture_len)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (capture_len == 0U || capture_len > HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE) {
        capture_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
    }
    capture_len &= ~(uint32_t)7U;
    if (capture_len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = hbprobe_la_debug_capture_clear();
    if (ret != ESP_OK) {
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }

    ret = hbprobe_la_alloc_debug_buffers();
    if (ret != ESP_OK) {
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    memset(s_debug_capture, 0, HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE);
    s_debug_capture_sample_rate_hz = sample_rate_hz;
    s_debug_capture_requested_len = capture_len;
    s_debug_capture_len = 0;
    s_debug_capture_done = false;
    s_debug_capture_overflow = 0;
    s_debug_capture_last_error = 0;

    ret = hbprobe_la_create_parlio(sample_rate_hz);
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    ret = hbprobe_la_start_bitscrambler();
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    ret = parlio_rx_unit_enable(s_rx_unit, true);
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = true,
    };

    s_debug_capture_active = true;
    ret = parlio_rx_unit_receive(s_rx_unit, s_parlio_payload, capture_len, &recv_cfg);
    if (ret != ESP_OK) {
        s_debug_capture_active = false;
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }

    ESP_LOGI(TAG, "LA debug capture armed: %" PRIu32 " Hz, %" PRIu32 " bytes",
             sample_rate_hz, capture_len);
    return ESP_OK;
}

static void hbprobe_la_debug_capture_get_info(hbprobe_la_debug_capture_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_DEBUG_CAPTURE_MAGIC;
    info->version = HBPROBE_LA_VERSION;
    info->state = s_debug_capture_active ? 1U : (s_debug_capture_done ? 2U : 0U);
    info->sample_rate_hz = s_debug_capture_sample_rate_hz;
    info->requested_len = s_debug_capture_requested_len;
    info->captured_len = s_debug_capture_len;
    info->captured = s_debug_capture_done ? 1U : 0U;
    info->overflow = s_debug_capture_overflow;
    info->last_error = s_debug_capture_last_error;
}

static esp_err_t hbprobe_la_pattern_stop(void);

static esp_err_t hbprobe_la_loopback_set(bool enabled, uint32_t value_mask)
{
    if (enabled && s_pattern_enabled) {
        esp_err_t stop_ret = hbprobe_la_pattern_stop();
        if (stop_ret != ESP_OK) {
            return stop_ret;
        }
    }

    uint64_t pin_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        pin_mask |= BIT64(s_la_loopback_gpios[i]);
    }

    if (!enabled) {
        const gpio_config_t input_cfg = {
            .pin_bit_mask = pin_mask,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t ret = gpio_config(&input_cfg);
        if (ret != ESP_OK) {
            return ret;
        }
        s_loopback_enabled = false;
        s_loopback_value_mask = 0;
        return ESP_OK;
    }

    const gpio_config_t output_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&output_cfg);
    if (ret != ESP_OK) {
        return ret;
    }

    for (uint32_t i = 0; i < 4; i++) {
        (void)gpio_set_drive_capability(s_la_loopback_gpios[i], GPIO_DRIVE_CAP_1);
        (void)gpio_set_level(s_la_loopback_gpios[i], (value_mask >> i) & 1U);
    }
    s_loopback_enabled = true;
    s_loopback_value_mask = value_mask & 0x0FU;
    return ESP_OK;
}

static void hbprobe_la_loopback_get_info(hbprobe_la_loopback_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_LOOPBACK_MAGIC;
    info->version = HBPROBE_LA_VERSION;
    info->enabled = s_loopback_enabled ? 1U : 0U;
    info->value_mask = s_loopback_value_mask;
    info->gpio0 = s_la_loopback_gpios[0];
    info->gpio1 = s_la_loopback_gpios[1];
    info->gpio2 = s_la_loopback_gpios[2];
    info->gpio3 = s_la_loopback_gpios[3];
}

static void hbprobe_la_pattern_drive(uint32_t value_mask)
{
    value_mask &= 0x0FU;
    if (s_pattern_dedicated_ready) {
        dedic_gpio_cpu_ll_write_all(value_mask << s_pattern_dedicated_out_offset);
        s_pattern_value_mask = value_mask;
        return;
    }

    uint32_t set_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        set_mask |= ((value_mask >> i) & 1U) << s_la_loopback_gpios[i];
    }
    GPIO.out.val = (GPIO.out.val & ~HBPROBE_LA_PATTERN_GPIO_MASK) | set_mask;
    s_pattern_value_mask = value_mask;
}

static uint32_t hbprobe_la_pattern_next_value(void)
{
    uint32_t value;
    switch (s_pattern_mode) {
    case HBPROBE_LA_PATTERN_ALT_5A:
        value = (s_pattern_step & 1U) ? 0x0AU : 0x05U;
        break;
    case HBPROBE_LA_PATTERN_COUNTER:
        value = s_pattern_step & 0x0FU;
        break;
    case HBPROBE_LA_PATTERN_WALKING:
        value = 1U << (s_pattern_step & 3U);
        break;
    default:
        value = 0;
        break;
    }
    s_pattern_step++;
    return value;
}

static void hbprobe_la_pattern_timer_cb(void *arg)
{
    (void)arg;
    hbprobe_la_pattern_drive(hbprobe_la_pattern_next_value());
}

static void hbprobe_la_pattern_task(void *arg)
{
    const uint32_t period_us = (uint32_t)(uintptr_t)arg;
    uint32_t yield_counter = 0;
    while (!s_pattern_task_stop) {
        esp_rom_delay_us(period_us);
        if (!s_pattern_task_stop) {
            hbprobe_la_pattern_drive(hbprobe_la_pattern_next_value());
        }
        yield_counter++;
        if ((yield_counter & 0x3FFU) == 0) {
            vTaskDelay(pdMS_TO_TICKS(1));
        } else {
            taskYIELD();
        }
    }
    s_pattern_task = NULL;
    vTaskDelete(NULL);
}

static void hbprobe_la_pattern_dedicated_release(void)
{
    if (s_pattern_dedicated_bundle != NULL) {
        (void)dedic_gpio_del_bundle(s_pattern_dedicated_bundle);
        s_pattern_dedicated_bundle = NULL;
    }
    s_pattern_dedicated_out_mask = 0;
    s_pattern_dedicated_out_offset = 0;
    s_pattern_dedicated_ready = false;
}

static esp_err_t hbprobe_la_pattern_dedicated_try_init(void)
{
    hbprobe_la_pattern_dedicated_release();
    if (hbprobe_dedicated_io_ready()) {
        s_pattern_dedicated_init_err = ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }

    const int gpio_array[] = {
        s_la_loopback_gpios[0],
        s_la_loopback_gpios[1],
        s_la_loopback_gpios[2],
        s_la_loopback_gpios[3],
    };
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = gpio_array,
        .array_size = 4,
        .flags = {
            .out_en = 1,
        },
    };

    esp_err_t ret = dedic_gpio_new_bundle(&config, &s_pattern_dedicated_bundle);
    if (ret != ESP_OK) {
        s_pattern_dedicated_init_err = ret;
        hbprobe_la_pattern_dedicated_release();
        return ret;
    }

    ret = dedic_gpio_get_out_mask(s_pattern_dedicated_bundle, &s_pattern_dedicated_out_mask);
    if (ret != ESP_OK) {
        s_pattern_dedicated_init_err = ret;
        hbprobe_la_pattern_dedicated_release();
        return ret;
    }
    ret = dedic_gpio_get_out_offset(s_pattern_dedicated_bundle, &s_pattern_dedicated_out_offset);
    if (ret != ESP_OK) {
        s_pattern_dedicated_init_err = ret;
        hbprobe_la_pattern_dedicated_release();
        return ret;
    }

    if (s_pattern_dedicated_out_mask != 0x0FU || s_pattern_dedicated_out_offset != 0) {
        s_pattern_dedicated_init_err = ESP_ERR_NOT_SUPPORTED;
        hbprobe_la_pattern_dedicated_release();
        return ESP_ERR_NOT_SUPPORTED;
    }

    dedic_gpio_cpu_ll_enable_output(s_pattern_dedicated_out_mask);
    s_pattern_dedicated_ready = true;
    s_pattern_dedicated_init_err = ESP_OK;
    return ESP_OK;
}

static esp_err_t hbprobe_la_pattern_stop(void)
{
    if (s_pattern_timer != NULL) {
        (void)esp_timer_stop(s_pattern_timer);
    }
    s_pattern_task_stop = true;
    for (uint32_t i = 0; s_pattern_task != NULL && i < 100; i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (s_pattern_task != NULL) {
        return ESP_ERR_TIMEOUT;
    }
    hbprobe_la_pattern_dedicated_release();
    s_pattern_enabled = false;
    s_pattern_mode = HBPROBE_LA_PATTERN_OFF;
    s_pattern_frequency_hz = 0;
    s_pattern_value_mask = 0;

    uint64_t pin_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        pin_mask |= BIT64(s_la_loopback_gpios[i]);
    }
    const gpio_config_t input_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&input_cfg);
    if (ret != ESP_OK) {
        return ret;
    }
    s_loopback_enabled = false;
    s_loopback_value_mask = 0;
    return ESP_OK;
}

static esp_err_t hbprobe_la_pattern_start(uint32_t mode, uint32_t frequency_hz)
{
    if (mode < HBPROBE_LA_PATTERN_ALT_5A || mode > HBPROBE_LA_PATTERN_WALKING) {
        return ESP_ERR_INVALID_ARG;
    }
    if (frequency_hz == 0) {
        frequency_hz = 1000U;
    }
    if (frequency_hz > 50000U) {
        frequency_hz = 50000U;
    }

    (void)hbprobe_la_pattern_stop();
    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_GPIO_ONLY, 0);

    uint64_t pin_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        pin_mask |= BIT64(s_la_loopback_gpios[i]);
    }
    const gpio_config_t output_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&output_cfg);
    if (ret != ESP_OK) {
        return ret;
    }
    for (uint32_t i = 0; i < 4; i++) {
        (void)gpio_set_drive_capability(s_la_loopback_gpios[i], GPIO_DRIVE_CAP_1);
    }
    (void)hbprobe_la_pattern_dedicated_try_init();

    s_pattern_mode = mode;
    s_pattern_frequency_hz = frequency_hz;
    s_pattern_step = 0;
    hbprobe_la_pattern_drive(hbprobe_la_pattern_next_value());
    s_pattern_enabled = true;
    s_loopback_enabled = false;
    s_loopback_value_mask = 0;

    uint32_t period_us = 1000000U / frequency_hz;
    if (period_us == 0) {
        period_us = 1;
    }

    if (s_pattern_dedicated_ready) {
        s_pattern_task_stop = false;
        BaseType_t task_ret = xTaskCreatePinnedToCore(hbprobe_la_pattern_task,
                                                      "la_pattern",
                                                      2048,
                                                      (void *)(uintptr_t)period_us,
                                                      tskIDLE_PRIORITY + 1,
                                                      &s_pattern_task,
                                                      xPortGetCoreID());
        if (task_ret != pdPASS) {
            (void)hbprobe_la_pattern_stop();
            return ESP_ERR_NO_MEM;
        }
    } else {
        if (s_pattern_timer == NULL) {
            const esp_timer_create_args_t timer_args = {
                .callback = hbprobe_la_pattern_timer_cb,
                .name = "la_pattern",
            };
            ret = esp_timer_create(&timer_args, &s_pattern_timer);
            if (ret != ESP_OK) {
                (void)hbprobe_la_pattern_stop();
                return ret;
            }
        }

        ret = esp_timer_start_periodic(s_pattern_timer, period_us);
        if (ret != ESP_OK) {
            (void)hbprobe_la_pattern_stop();
            return ret;
        }
    }
    return ESP_OK;
}

static void hbprobe_la_pattern_get_info(hbprobe_la_pattern_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_PATTERN_MAGIC;
    info->version = HBPROBE_LA_VERSION;
    info->enabled = s_pattern_enabled ? 1U : 0U;
    info->mode = s_pattern_mode;
    info->frequency_hz = s_pattern_frequency_hz;
    info->value_mask = s_pattern_value_mask;
    info->step = s_pattern_step;
    info->gpio0 = s_la_loopback_gpios[0];
    info->gpio1 = s_la_loopback_gpios[1];
    info->gpio2 = s_la_loopback_gpios[2];
    info->gpio3 = s_la_loopback_gpios[3];
    info->dedicated_enabled = s_pattern_dedicated_ready ? 1U : 0U;
    info->dedicated_out_mask = s_pattern_dedicated_out_mask;
    info->dedicated_out_offset = s_pattern_dedicated_out_offset;
    info->dedicated_init_err = (int32_t)s_pattern_dedicated_init_err;
}

static void hbprobe_la_get_status(hbprobe_la_status_t *status)
{
    memset(status, 0, sizeof(*status));
    status->magic = HBPROBE_LA_STATUS_MAGIC;
    status->version = HBPROBE_LA_VERSION;
    status->state = s_active ? 1U : 0U;
    status->sample_rate_hz = s_sample_rate_hz;
    status->channel_mask = s_channel_mask;
    status->raw_block_size = HBPROBE_LA_RAW_BLOCK_SIZE;
    status->comp_block_size = HBPROBE_LA_COMP_BLOCK_SIZE;
    status->comp_block_count = HBPROBE_LA_COMP_BLOCK_COUNT;
    status->raw_bytes = s_counters.raw_bytes;
    status->compressed_bytes = s_counters.compressed_bytes;
    status->usb_bytes = s_counters.usb_bytes;
    status->frames = s_counters.frames;
    status->rx_overflow = s_counters.rx_overflow;
    status->comp_overflow = s_counters.comp_overflow;
    status->usb_overflow = s_counters.usb_overflow;
    status->active = s_active ? 1U : 0U;
    status->usb_open = s_usb_open ? 1U : 0U;
    status->usb_inflight = s_usb_inflight ? 1U : 0U;
    status->last_error = s_counters.last_error;
    status->psram_free_bytes = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    status->psram_largest_free_block = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    status->internal_free_bytes = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    status->internal_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

esp_err_t hbprobe_la_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_raw_free_q = xQueueCreate(HBPROBE_LA_RAW_BLOCK_COUNT, sizeof(uint32_t));
    s_raw_ready_q = xQueueCreate(HBPROBE_LA_RAW_BLOCK_COUNT, sizeof(uint32_t));
    s_comp_free_q = xQueueCreate(HBPROBE_LA_COMP_BLOCK_COUNT, sizeof(uint32_t));
    s_comp_unsynced_q = xQueueCreate(HBPROBE_LA_COMP_BLOCK_COUNT, sizeof(uint32_t));
    s_comp_synced_q = xQueueCreate(HBPROBE_LA_COMP_BLOCK_COUNT, sizeof(uint32_t));
    ESP_RETURN_ON_FALSE(s_raw_free_q && s_raw_ready_q && s_comp_free_q &&
                        s_comp_unsynced_q && s_comp_synced_q,
                        ESP_ERR_NO_MEM, TAG, "no LA queue memory");

    xTaskCreatePinnedToCore(hbprobe_la_encode_task, "la_encode", 8192, NULL, 8,
                            &s_encode_task, 1);
    xTaskCreatePinnedToCore(hbprobe_la_sync_task, "la_sync", 4096, NULL, 7,
                            &s_sync_task, 1);
    xTaskCreatePinnedToCore(hbprobe_la_usb_task, "la_usb", 4096, NULL, 6,
                            &s_usb_task, 0);
    ESP_RETURN_ON_FALSE(s_encode_task && s_sync_task && s_usb_task,
                        ESP_ERR_NO_MEM, TAG, "no LA task memory");

    s_initialized = true;
    return ESP_OK;
}

bool hbprobe_la_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *request)
{
    if (stage != CONTROL_STAGE_SETUP ||
        request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) {
        return false;
    }

    switch (request->bRequest) {
    case HBPROBE_REQ_LA_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_start(sample_rate_hz);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_STOP:
        (void)hbprobe_la_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_RESET:
        memset(&s_counters, 0, sizeof(s_counters));
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_STATUS: {
        static hbprobe_la_status_t status;
        hbprobe_la_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t capture_len = request->wLength;
        esp_err_t ret = hbprobe_la_debug_capture_start(sample_rate_hz, capture_len);
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_CLEAR:
        (void)hbprobe_la_debug_capture_clear();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_INFO: {
        static hbprobe_la_debug_capture_info_t info;
        hbprobe_la_debug_capture_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_READ: {
        if (s_debug_capture == NULL) {
            return false;
        }
        uint32_t offset = request->wValue;
        uint32_t length = request->wIndex;
        if (offset > s_debug_capture_len) {
            length = 0;
        } else if (offset + length > s_debug_capture_len) {
            length = s_debug_capture_len - offset;
        }
        if (length > request->wLength) {
            length = request->wLength;
        }
        return tud_control_xfer(rhport, request, s_debug_capture + offset, (uint16_t)length);
    }

    case HBPROBE_REQ_LA_LOOPBACK_SET: {
        bool enabled = (request->wValue & 1U) != 0U;
        uint32_t value_mask = request->wIndex & 0x0FU;
        esp_err_t ret = hbprobe_la_loopback_set(enabled, value_mask);
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_LOOPBACK_INFO: {
        static hbprobe_la_loopback_info_t info;
        hbprobe_la_loopback_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_PATTERN_START: {
        uint32_t mode = request->wValue;
        uint32_t frequency_hz = request->wIndex;
        esp_err_t ret = hbprobe_la_pattern_start(mode, frequency_hz);
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PATTERN_STOP: {
        esp_err_t ret = hbprobe_la_pattern_stop();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PATTERN_INFO: {
        static hbprobe_la_pattern_info_t info;
        hbprobe_la_pattern_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    default:
        return false;
    }
}

void hbprobe_la_set_usb_open(bool open)
{
    s_usb_open = open;
}

bool hbprobe_la_usb_in_complete(uint8_t ep_addr, uint32_t xferred_bytes)
{
    if (ep_addr != HBPROBE_LA_EP_IN0) {
        return false;
    }

    int idx = s_usb_inflight_idx;
    if (idx >= 0 && idx < (int)HBPROBE_LA_COMP_BLOCK_COUNT) {
        s_counters.usb_bytes += xferred_bytes;
        hbprobe_la_free_comp_block((uint32_t)idx);
    }
    s_usb_inflight = false;
    s_usb_inflight_idx = -1;
    if (s_usb_task != NULL) {
        xTaskNotifyGive(s_usb_task);
    }
    return true;
}

bool hbprobe_la_usb_out_complete(uint8_t ep_addr, uint32_t xferred_bytes)
{
    (void)xferred_bytes;
    return ep_addr == HBPROBE_LA_EP_OUT;
}
