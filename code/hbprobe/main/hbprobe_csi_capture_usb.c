#include "hbprobe_csi_capture_usb.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_cache.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hbprobe_capture_ring.h"
#include "hbprobe_csi_capture.h"
#include "hbprobe_csi_capture_control_abi.h"
#include "hbprobe_e3_stream_wire.h"
#include "hbprobe_usb.h"
#include "hbprobe_usb_stream_owner.h"
#include "device/usbd_pvt.h"

#define HBPROBE_CSI_EXPORT_TASK_STACK_BYTES 6144U
#define HBPROBE_CSI_EXPORT_TASK_PRIORITY 7U
#define HBPROBE_CSI_EXPORT_TASK_CORE 1
#define HBPROBE_CSI_EXPORT_EP_COUNT 2U
#define HBPROBE_CSI_EXPORT_CACHE_LINE_BYTES 64U

typedef enum {
    HBPROBE_CSI_EXPORT_IDLE = 0,
    HBPROBE_CSI_EXPORT_ACTIVE = 1,
    HBPROBE_CSI_EXPORT_COMPLETE = 2,
    HBPROBE_CSI_EXPORT_ERROR = 3,
} hbprobe_csi_export_state_t;

typedef enum {
    HBPROBE_CSI_EXPORT_PHASE_IDLE = 0,
    HBPROBE_CSI_EXPORT_PHASE_HEADER = 1,
    HBPROBE_CSI_EXPORT_PHASE_MANIFEST = 2,
    HBPROBE_CSI_EXPORT_PHASE_FRAMES = 3,
    HBPROBE_CSI_EXPORT_PHASE_ZLP = 4,
} hbprobe_csi_export_phase_t;

typedef struct {
    hbprobe_csi_export_phase_t phase;
    const uint8_t *frame_data;
    uint32_t frame_bytes;
    uint32_t frame_count;
    uint32_t frame_offset;
    uint32_t flags;
    uint64_t sequence;
    bool in_flight;
    bool completion_pending;
    uint32_t expected_bytes;
    uint32_t completed_bytes;
} hbprobe_csi_export_endpoint_t;

typedef struct {
    hbprobe_csi_capture_control_config_t pending_config;
    hbprobe_csi_capture_control_config_t configured;
    bool configured_valid;
    uint32_t session_sample_rate_hz;
    uint64_t session_id;
    hbprobe_csi_export_state_t state;
    TaskHandle_t task;
    hbprobe_csi_export_endpoint_t endpoint[HBPROBE_CSI_EXPORT_EP_COUNT];
    uint32_t next_frame_offset;
    uint32_t frames_submitted;
    uint32_t frames_completed;
    uint32_t blocks_submitted;
    uint32_t blocks_completed;
    uint32_t usb_error_count;
    int32_t last_error;
    bool manifest_valid;
} hbprobe_csi_capture_usb_context_t;

static const char *TAG = "csi_capture_usb";
static portMUX_TYPE s_usb_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_next_prlb_sequence;
static hbprobe_csi_capture_usb_context_t s_usb;
static uint8_t s_header_bytes[HBPROBE_CSI_EXPORT_EP_COUNT]
                             [HBPROBE_E3_PRLB_HEADER_BYTES]
    __attribute__((aligned(HBPROBE_CSI_EXPORT_CACHE_LINE_BYTES)));
static uint8_t s_manifest_bytes[HBPROBE_E3_WIRE_MANIFEST_BYTES]
    __attribute__((aligned(HBPROBE_CSI_EXPORT_CACHE_LINE_BYTES)));

static uint8_t hbprobe_csi_export_ep_addr(uint32_t slot)
{
    return slot == 0U ? HBPROBE_LA_EP_IN0 : HBPROBE_LA_EP_IN1;
}

static int IRAM_ATTR hbprobe_csi_export_ep_slot(uint8_t ep_addr)
{
    if (ep_addr == HBPROBE_LA_EP_IN0) {
        return 0;
    }
    if (ep_addr == HBPROBE_LA_EP_IN1) {
        return 1;
    }
    return -1;
}

static uint32_t hbprobe_csi_export_sync_bytes(uint32_t bytes)
{
    return (bytes + HBPROBE_CSI_EXPORT_CACHE_LINE_BYTES - 1U) &
           ~(HBPROBE_CSI_EXPORT_CACHE_LINE_BYTES - 1U);
}

static void IRAM_ATTR hbprobe_csi_export_increment_saturated(uint32_t *value)
{
    if (*value != UINT32_MAX) {
        (*value)++;
    }
}

static uint32_t hbprobe_csi_export_u64_to_u32_saturated(uint64_t value)
{
    return value > UINT32_MAX ? UINT32_MAX : (uint32_t)value;
}

static bool hbprobe_csi_capture_usb_config_valid(
    const hbprobe_csi_capture_control_config_t *control)
{
    return control != NULL &&
           control->magic == HBPROBE_CSI_CAPTURE_CONTROL_CONFIG_MAGIC &&
           control->version == HBPROBE_CSI_CAPTURE_CONTROL_VERSION &&
           control->size == sizeof(*control) &&
           control->sample_rate_hz == HBPROBE_E3_WIRE_SAMPLE_RATE_HZ &&
           hbprobe_csi_capture_validate_config(&control->capture) == 0U;
}

static uint16_t hbprobe_csi_capture_manifest_flags(
    const hbprobe_csi_capture_manifest_t *internal)
{
    uint16_t flags = 0U;
    if (internal->trigger_seen != 0U) {
        flags |= HBPROBE_E3_WIRE_MANIFEST_TRIGGER_SEEN;
        if (internal->end_generation >= internal->stop_target_generation) {
            flags |= HBPROBE_E3_WIRE_MANIFEST_STOP_TARGET_REACHED;
        }
    }
    if ((internal->flags & HBPROBE_CAPTURE_RING_EXPORT_MISSING_PRE) != 0U) {
        flags |= HBPROBE_E3_WIRE_MANIFEST_MISSING_PRE;
    }
    if ((internal->flags & HBPROBE_CAPTURE_RING_EXPORT_INCOMPLETE_POST) != 0U) {
        flags |= HBPROBE_E3_WIRE_MANIFEST_INCOMPLETE_POST;
    }
    if ((internal->flags & HBPROBE_CAPTURE_RING_EXPORT_HISTORY_OVERFLOW) != 0U) {
        flags |= HBPROBE_E3_WIRE_MANIFEST_HISTORY_OVERFLOW;
    }
    if ((internal->flags & HBPROBE_CAPTURE_RING_EXPORT_DATA_INVALID) != 0U) {
        flags |= HBPROBE_E3_WIRE_MANIFEST_DATA_INVALID;
    }
    return flags;
}

static esp_err_t hbprobe_csi_capture_usb_prepare_manifest(void)
{
    hbprobe_csi_capture_manifest_t internal;
    hbprobe_csi_capture_status_t status;
    esp_err_t ret = hbprobe_csi_capture_get_manifest(&internal);
    if (ret != ESP_OK) {
        return ret;
    }
    hbprobe_csi_capture_get_status(&status);

    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.manifest_valid && s_usb.session_id == internal.session_id) {
        portEXIT_CRITICAL(&s_usb_lock);
        return ESP_OK;
    }
    const uint32_t sample_rate_hz = s_usb.session_sample_rate_hz;
    const uint32_t usb_error_count = s_usb.usb_error_count;
    const uint64_t first_prlb_sequence = s_next_prlb_sequence;
    portEXIT_CRITICAL(&s_usb_lock);

    if (sample_rate_hz != HBPROBE_E3_WIRE_SAMPLE_RATE_HZ ||
        internal.trigger_mode > HBPROBE_CSI_CAPTURE_TRIGGER_FALLING ||
        internal.lane_bit_rate_mbps > UINT32_MAX / 1000000U) {
        return ESP_ERR_INVALID_STATE;
    }

    const hbprobe_e3_wire_manifest_t wire = {
        .session_id = internal.session_id,
        .trigger_mode = (uint8_t)(internal.trigger_mode + 1U),
        .trigger_mask = (uint16_t)internal.trigger_mask,
        .trigger_value = (uint16_t)internal.trigger_value,
        .channel_enable = (uint16_t)internal.channel_enable,
        .sample_rate_hz = sample_rate_hz,
        .manifest_flags = hbprobe_csi_capture_manifest_flags(&internal),
        .ring_capacity_frames = internal.slot_count,
        .pre_trigger_frames = internal.pre_trigger_frames,
        .prefill_frames = internal.prefill_frames,
        .post_trigger_frames = internal.post_trigger_frames,
        .stop_guard_frames = internal.stop_guard_frames,
        .retained_first_generation = internal.first_generation,
        .retained_frame_count = internal.frame_count,
        .irq_completed_generation = internal.irq_anchor_generation,
        .stop_generation_exclusive = internal.stop_target_generation,
        .lane_rate_bps = internal.lane_bit_rate_mbps * 1000000U,
        .csi_error_count = status.csi_error_indication_count,
        .vdma_error_count = status.vdma_error_count,
        .dropped_frame_count = hbprobe_csi_export_u64_to_u32_saturated(
            status.invalid_completed_frames),
        .usb_error_count = usb_error_count,
        .capture_state_flags = internal.ring_state_flags,
        .csi_completed_frame_count = internal.completed_frames,
        .first_prlb_sequence = first_prlb_sequence,
    };
    uint8_t packed[HBPROBE_E3_WIRE_MANIFEST_BYTES];
    if (hbprobe_e3_wire_manifest_pack(&wire, packed) !=
        HBPROBE_E3_WIRE_OK) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.session_id != internal.session_id ||
        s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE) {
        portEXIT_CRITICAL(&s_usb_lock);
        return ESP_ERR_INVALID_STATE;
    }
    memcpy(s_manifest_bytes, packed, sizeof(packed));
    s_usb.manifest_valid = true;
    portEXIT_CRITICAL(&s_usb_lock);
    return ESP_OK;
}

static bool hbprobe_csi_export_assign_block(uint32_t slot)
{
    uint32_t frame_offset;
    uint32_t total_frames;
    uint32_t sample_rate_hz;
    uint32_t channel_mask;
    uint64_t sequence;
    bool manifest_valid;

    hbprobe_csi_capture_manifest_t internal;
    if (hbprobe_csi_capture_get_manifest(&internal) != ESP_OK) {
        return false;
    }

    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.state != HBPROBE_CSI_EXPORT_ACTIVE ||
        slot >= HBPROBE_CSI_EXPORT_EP_COUNT ||
        s_usb.endpoint[slot].phase != HBPROBE_CSI_EXPORT_PHASE_IDLE) {
        portEXIT_CRITICAL(&s_usb_lock);
        return false;
    }
    frame_offset = s_usb.next_frame_offset;
    total_frames = internal.frame_count;
    if (frame_offset >= total_frames) {
        portEXIT_CRITICAL(&s_usb_lock);
        return false;
    }
    sample_rate_hz = s_usb.session_sample_rate_hz;
    channel_mask = internal.channel_enable;
    sequence = s_next_prlb_sequence;
    manifest_valid = s_usb.manifest_valid;
    portEXIT_CRITICAL(&s_usb_lock);
    if (!manifest_valid) {
        return false;
    }

    hbprobe_csi_capture_chunk_t chunk;
    const uint8_t *data = NULL;
    if (hbprobe_csi_capture_get_chunk(frame_offset, 4U, &chunk, &data) !=
            ESP_OK ||
        data == NULL || chunk.frame_count == 0U ||
        chunk.byte_count != chunk.frame_count *
                                HBPROBE_E3_WIRE_CSI_FRAME_BYTES) {
        return false;
    }

    const bool first = frame_offset == 0U;
    const bool last = frame_offset + chunk.frame_count == total_frames;
    uint32_t flags = 0U;
    if (first) {
        flags |= HBPROBE_E3_PRLB_FLAG_SESSION_START |
                 HBPROBE_E3_PRLB_FLAG_HAS_MANIFEST;
    }
    if (last) {
        flags |= HBPROBE_E3_PRLB_FLAG_FINAL |
                 HBPROBE_E3_PRLB_FLAG_STOP |
                 HBPROBE_E3_PRLB_FLAG_SESSION_END;
    }
    if (frame_offset != 0U && chunk.first_slot == 0U) {
        flags |= HBPROBE_E3_PRLB_FLAG_WRAP;
    }
    if ((internal.flags & HBPROBE_CAPTURE_RING_EXPORT_DATA_INVALID) != 0U) {
        flags |= HBPROBE_E3_PRLB_FLAG_DATA_INVALID;
    }

    uint32_t payload_crc = 0U;
    if (first) {
        payload_crc = esp_rom_crc32_le(payload_crc, s_manifest_bytes,
                                       HBPROBE_E3_WIRE_MANIFEST_BYTES);
    }
    payload_crc = esp_rom_crc32_le(payload_crc, data, chunk.byte_count);
    const hbprobe_e3_prlb_header_t header = {
        .flags = flags,
        .sequence = sequence,
        .block_index = chunk.first_slot,
        .payload_bytes = chunk.byte_count +
            (first ? HBPROBE_E3_WIRE_MANIFEST_BYTES : 0U),
        .frame_count = chunk.frame_count,
        .sample_rate_hz = sample_rate_hz,
        .channel_mask = channel_mask,
        .first_transport_generation = chunk.first_generation,
    };
    if (hbprobe_e3_prlb_header_pack_crc(&header, payload_crc,
                                         s_header_bytes[slot]) !=
        HBPROBE_E3_WIRE_OK) {
        return false;
    }

    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.state != HBPROBE_CSI_EXPORT_ACTIVE ||
        s_usb.next_frame_offset != frame_offset ||
        s_usb.endpoint[slot].phase != HBPROBE_CSI_EXPORT_PHASE_IDLE ||
        s_next_prlb_sequence != sequence) {
        portEXIT_CRITICAL(&s_usb_lock);
        return false;
    }
    hbprobe_csi_export_endpoint_t *endpoint = &s_usb.endpoint[slot];
    endpoint->phase = HBPROBE_CSI_EXPORT_PHASE_HEADER;
    endpoint->frame_data = data;
    endpoint->frame_bytes = chunk.byte_count;
    endpoint->frame_count = chunk.frame_count;
    endpoint->frame_offset = frame_offset;
    endpoint->flags = flags;
    endpoint->sequence = sequence;
    endpoint->in_flight = false;
    endpoint->completion_pending = false;
    s_usb.next_frame_offset += chunk.frame_count;
    s_usb.frames_submitted += chunk.frame_count;
    s_usb.blocks_submitted++;
    s_next_prlb_sequence++;
    portEXIT_CRITICAL(&s_usb_lock);
    return true;
}

static bool hbprobe_csi_export_submit_phase(uint32_t slot)
{
    const uint8_t *data = NULL;
    uint32_t bytes = 0U;
    hbprobe_csi_export_phase_t phase;

    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.state != HBPROBE_CSI_EXPORT_ACTIVE ||
        slot >= HBPROBE_CSI_EXPORT_EP_COUNT) {
        portEXIT_CRITICAL(&s_usb_lock);
        return false;
    }
    hbprobe_csi_export_endpoint_t *endpoint = &s_usb.endpoint[slot];
    if (endpoint->in_flight || endpoint->completion_pending) {
        portEXIT_CRITICAL(&s_usb_lock);
        return true;
    }
    phase = endpoint->phase;
    switch (phase) {
    case HBPROBE_CSI_EXPORT_PHASE_HEADER:
        data = s_header_bytes[slot];
        bytes = HBPROBE_E3_PRLB_HEADER_BYTES;
        break;
    case HBPROBE_CSI_EXPORT_PHASE_MANIFEST:
        data = s_manifest_bytes;
        bytes = HBPROBE_E3_WIRE_MANIFEST_BYTES;
        break;
    case HBPROBE_CSI_EXPORT_PHASE_FRAMES:
        data = endpoint->frame_data;
        bytes = endpoint->frame_bytes;
        break;
    case HBPROBE_CSI_EXPORT_PHASE_ZLP:
        data = NULL;
        bytes = 0U;
        break;
    default:
        portEXIT_CRITICAL(&s_usb_lock);
        return false;
    }
    endpoint->in_flight = true;
    endpoint->expected_bytes = bytes;
    endpoint->completed_bytes = 0U;
    portEXIT_CRITICAL(&s_usb_lock);

    const int sync_flags = ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                           ESP_CACHE_MSYNC_FLAG_DIR_C2M;
    esp_err_t sync_ret = ESP_OK;
    if (bytes != 0U) {
        sync_ret = esp_cache_msync(
            (void *)data, hbprobe_csi_export_sync_bytes(bytes), sync_flags);
    }
    const uint8_t ep_addr = hbprobe_csi_export_ep_addr(slot);
    bool submitted = sync_ret == ESP_OK && usbd_edpt_claim(0, ep_addr);
    if (submitted && !usbd_edpt_xfer(0, ep_addr, (uint8_t *)data,
                                     (uint16_t)bytes)) {
        usbd_edpt_release(0, ep_addr);
        submitted = false;
    }
    if (!submitted) {
        portENTER_CRITICAL(&s_usb_lock);
        endpoint->in_flight = false;
        hbprobe_csi_export_increment_saturated(&s_usb.usb_error_count);
        s_usb.last_error = sync_ret != ESP_OK ? sync_ret : ESP_FAIL;
        portEXIT_CRITICAL(&s_usb_lock);
    }
    return submitted;
}

static bool hbprobe_csi_export_process_completion(uint32_t slot)
{
    portENTER_CRITICAL(&s_usb_lock);
    hbprobe_csi_export_endpoint_t *endpoint = &s_usb.endpoint[slot];
    if (!endpoint->completion_pending) {
        portEXIT_CRITICAL(&s_usb_lock);
        return false;
    }
    endpoint->completion_pending = false;
    if (endpoint->completed_bytes != endpoint->expected_bytes) {
        hbprobe_csi_export_increment_saturated(&s_usb.usb_error_count);
        s_usb.last_error = ESP_ERR_INVALID_SIZE;
        s_usb.state = HBPROBE_CSI_EXPORT_ERROR;
        portEXIT_CRITICAL(&s_usb_lock);
        return true;
    }
    if (s_usb.state != HBPROBE_CSI_EXPORT_ACTIVE) {
        endpoint->phase = HBPROBE_CSI_EXPORT_PHASE_IDLE;
        portEXIT_CRITICAL(&s_usb_lock);
        return true;
    }

    switch (endpoint->phase) {
    case HBPROBE_CSI_EXPORT_PHASE_HEADER:
        endpoint->phase =
            (endpoint->flags & HBPROBE_E3_PRLB_FLAG_HAS_MANIFEST) != 0U ?
                HBPROBE_CSI_EXPORT_PHASE_MANIFEST :
                HBPROBE_CSI_EXPORT_PHASE_FRAMES;
        break;
    case HBPROBE_CSI_EXPORT_PHASE_MANIFEST:
        endpoint->phase = HBPROBE_CSI_EXPORT_PHASE_FRAMES;
        break;
    case HBPROBE_CSI_EXPORT_PHASE_FRAMES:
        /* Frame data is packet-aligned, so terminate each PRLB block with ZLP. */
        endpoint->phase = HBPROBE_CSI_EXPORT_PHASE_ZLP;
        break;
    case HBPROBE_CSI_EXPORT_PHASE_ZLP:
        s_usb.frames_completed += endpoint->frame_count;
        s_usb.blocks_completed++;
        endpoint->phase = HBPROBE_CSI_EXPORT_PHASE_IDLE;
        endpoint->frame_data = NULL;
        endpoint->frame_bytes = 0U;
        endpoint->frame_count = 0U;
        break;
    default:
        s_usb.state = HBPROBE_CSI_EXPORT_ERROR;
        s_usb.last_error = ESP_ERR_INVALID_STATE;
        break;
    }
    portEXIT_CRITICAL(&s_usb_lock);
    return true;
}

static bool hbprobe_csi_export_any_in_flight(void)
{
    bool any = false;
    portENTER_CRITICAL(&s_usb_lock);
    for (uint32_t slot = 0; slot < HBPROBE_CSI_EXPORT_EP_COUNT; slot++) {
        any = any || s_usb.endpoint[slot].in_flight ||
              s_usb.endpoint[slot].completion_pending;
    }
    portEXIT_CRITICAL(&s_usb_lock);
    return any;
}

static void hbprobe_csi_export_task(void *arg)
{
    (void)arg;
    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE) {
        s_usb.task = xTaskGetCurrentTaskHandle();
    }
    portEXIT_CRITICAL(&s_usb_lock);
    for (;;) {
        for (uint32_t slot = 0; slot < HBPROBE_CSI_EXPORT_EP_COUNT; slot++) {
            (void)hbprobe_csi_export_process_completion(slot);
        }

        portENTER_CRITICAL(&s_usb_lock);
        const hbprobe_csi_export_state_t state = s_usb.state;
        portEXIT_CRITICAL(&s_usb_lock);
        hbprobe_csi_capture_manifest_t internal;
        const bool have_manifest =
            hbprobe_csi_capture_get_manifest(&internal) == ESP_OK;

        if (state == HBPROBE_CSI_EXPORT_ACTIVE && have_manifest) {
            for (uint32_t slot = 0; slot < HBPROBE_CSI_EXPORT_EP_COUNT; slot++) {
                portENTER_CRITICAL(&s_usb_lock);
                const hbprobe_csi_export_phase_t phase =
                    s_usb.endpoint[slot].phase;
                const bool busy = s_usb.endpoint[slot].in_flight ||
                                  s_usb.endpoint[slot].completion_pending;
                portEXIT_CRITICAL(&s_usb_lock);
                if (phase == HBPROBE_CSI_EXPORT_PHASE_IDLE && !busy) {
                    const bool assigned = hbprobe_csi_export_assign_block(slot);
                    portENTER_CRITICAL(&s_usb_lock);
                    const bool frames_remain =
                        s_usb.next_frame_offset < internal.frame_count;
                    if (!assigned && frames_remain &&
                        s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE) {
                        s_usb.state = HBPROBE_CSI_EXPORT_ERROR;
                        s_usb.last_error = ESP_ERR_NOT_FOUND;
                    }
                    portEXIT_CRITICAL(&s_usb_lock);
                }
                (void)hbprobe_csi_export_submit_phase(slot);
            }
        }

        portENTER_CRITICAL(&s_usb_lock);
        const bool all_assigned = have_manifest &&
            s_usb.next_frame_offset >= internal.frame_count;
        const bool all_completed = have_manifest &&
            s_usb.frames_completed >= internal.frame_count;
        const bool fatal = s_usb.state == HBPROBE_CSI_EXPORT_ERROR;
        portEXIT_CRITICAL(&s_usb_lock);

        if ((all_assigned && all_completed && !hbprobe_csi_export_any_in_flight()) ||
            (fatal && !hbprobe_csi_export_any_in_flight())) {
            portENTER_CRITICAL(&s_usb_lock);
            if (s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE) {
                s_usb.state = HBPROBE_CSI_EXPORT_COMPLETE;
                s_usb.last_error = ESP_OK;
            }
            s_usb.task = NULL;
            portEXIT_CRITICAL(&s_usb_lock);
            hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_CSI_E3);
            ESP_LOGI(TAG, "export session=%llu blocks=%lu frames=%lu state=%u",
                     (unsigned long long)s_usb.session_id,
                     (unsigned long)s_usb.blocks_completed,
                     (unsigned long)s_usb.frames_completed,
                     (unsigned)s_usb.state);
            vTaskDelete(NULL);
        }

        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2));
    }
}

static esp_err_t hbprobe_csi_capture_usb_start_capture(void)
{
    portENTER_CRITICAL(&s_usb_lock);
    const bool configured = s_usb.configured_valid;
    const hbprobe_csi_capture_control_config_t control = s_usb.configured;
    const bool export_active = s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE ||
                               s_usb.task != NULL;
    portEXIT_CRITICAL(&s_usb_lock);
    if (!configured || export_active) {
        return ESP_ERR_INVALID_STATE;
    }

    hbprobe_csi_capture_status_t status;
    hbprobe_csi_capture_get_status(&status);
    if (status.state == HBPROBE_CSI_CAPTURE_STATE_FROZEN ||
        status.state == HBPROBE_CSI_CAPTURE_STATE_ERROR) {
        esp_err_t ret = hbprobe_csi_capture_discard();
        if (ret != ESP_OK) {
            return ret;
        }
    } else if (status.state != HBPROBE_CSI_CAPTURE_STATE_IDLE) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = hbprobe_csi_capture_start(&control.capture);
    if (ret != ESP_OK) {
        return ret;
    }
    hbprobe_csi_capture_get_status(&status);
    portENTER_CRITICAL(&s_usb_lock);
    s_usb.session_sample_rate_hz = control.sample_rate_hz;
    s_usb.session_id = status.session_id;
    s_usb.state = HBPROBE_CSI_EXPORT_IDLE;
    s_usb.manifest_valid = false;
    s_usb.next_frame_offset = 0U;
    s_usb.frames_submitted = 0U;
    s_usb.frames_completed = 0U;
    s_usb.blocks_submitted = 0U;
    s_usb.blocks_completed = 0U;
    s_usb.usb_error_count = 0U;
    s_usb.last_error = ESP_OK;
    memset(s_usb.endpoint, 0, sizeof(s_usb.endpoint));
    portEXIT_CRITICAL(&s_usb_lock);
    return ESP_OK;
}

static esp_err_t hbprobe_csi_capture_usb_start_export(void)
{
    hbprobe_csi_capture_manifest_t internal;
    esp_err_t ret = hbprobe_csi_capture_get_manifest(&internal);
    if (ret != ESP_OK || internal.frame_count == 0U) {
        return ret == ESP_OK ? ESP_ERR_INVALID_SIZE : ret;
    }
    portENTER_CRITICAL(&s_usb_lock);
    const bool can_start = s_usb.session_id == internal.session_id &&
                           s_usb.task == NULL &&
                           s_usb.state == HBPROBE_CSI_EXPORT_IDLE;
    portEXIT_CRITICAL(&s_usb_lock);
    if (!can_start) {
        return ESP_ERR_INVALID_STATE;
    }
    ret = hbprobe_csi_capture_usb_prepare_manifest();
    if (ret != ESP_OK) {
        return ret;
    }
    if (!hbprobe_usb_stream_owner_try_acquire(
            HBPROBE_USB_STREAM_OWNER_CSI_E3)) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_usb_lock);
    s_usb.state = HBPROBE_CSI_EXPORT_ACTIVE;
    s_usb.next_frame_offset = 0U;
    s_usb.frames_submitted = 0U;
    s_usb.frames_completed = 0U;
    s_usb.blocks_submitted = 0U;
    s_usb.blocks_completed = 0U;
    memset(s_usb.endpoint, 0, sizeof(s_usb.endpoint));
    portEXIT_CRITICAL(&s_usb_lock);

    TaskHandle_t task = NULL;
    BaseType_t ok = xTaskCreatePinnedToCore(
        hbprobe_csi_export_task, "csi_e3_export",
        HBPROBE_CSI_EXPORT_TASK_STACK_BYTES, NULL,
        HBPROBE_CSI_EXPORT_TASK_PRIORITY, &task,
        HBPROBE_CSI_EXPORT_TASK_CORE);
    if (ok != pdPASS) {
        portENTER_CRITICAL(&s_usb_lock);
        s_usb.state = HBPROBE_CSI_EXPORT_ERROR;
        s_usb.last_error = ESP_ERR_NO_MEM;
        portEXIT_CRITICAL(&s_usb_lock);
        hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_CSI_E3);
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.task == NULL &&
        s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE) {
        s_usb.task = task;
    }
    portEXIT_CRITICAL(&s_usb_lock);
    return ESP_OK;
}

bool hbprobe_csi_capture_usb_control_xfer_cb(
    uint8_t rhport, uint8_t stage,
    tusb_control_request_t const *request)
{
    if (request->bRequest == HBPROBE_REQ_CSI_CAPTURE_CONFIG) {
        if (stage == CONTROL_STAGE_SETUP) {
            if (request->wLength != sizeof(s_usb.pending_config)) {
                return false;
            }
            memset(&s_usb.pending_config, 0, sizeof(s_usb.pending_config));
            return tud_control_xfer(rhport, request, &s_usb.pending_config,
                                    sizeof(s_usb.pending_config));
        }
        if (stage == CONTROL_STAGE_DATA) {
            if (!hbprobe_csi_capture_usb_config_valid(&s_usb.pending_config)) {
                return false;
            }
            hbprobe_csi_capture_status_t status;
            hbprobe_csi_capture_get_status(&status);
            portENTER_CRITICAL(&s_usb_lock);
            const bool busy = s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE ||
                              s_usb.task != NULL;
            const bool capture_idle =
                status.state != HBPROBE_CSI_CAPTURE_STATE_STARTING &&
                status.state != HBPROBE_CSI_CAPTURE_STATE_PREFILL &&
                status.state != HBPROBE_CSI_CAPTURE_STATE_ARMED &&
                status.state != HBPROBE_CSI_CAPTURE_STATE_TRIGGERED &&
                status.state != HBPROBE_CSI_CAPTURE_STATE_STOPPING;
            if (!busy && capture_idle) {
                s_usb.configured = s_usb.pending_config;
                s_usb.configured_valid = true;
            }
            portEXIT_CRITICAL(&s_usb_lock);
            return !busy && capture_idle;
        }
        return true;
    }

    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }
    esp_err_t ret;
    switch (request->bRequest) {
    case HBPROBE_REQ_CSI_CAPTURE_START:
        ret = hbprobe_csi_capture_usb_start_capture();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    case HBPROBE_REQ_CSI_CAPTURE_STOP:
        ret = hbprobe_csi_capture_request_stop();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    case HBPROBE_REQ_CSI_CAPTURE_STATUS: {
        static hbprobe_csi_capture_status_t status;
        hbprobe_csi_capture_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }
    case HBPROBE_REQ_CSI_CAPTURE_MANIFEST:
        ret = hbprobe_csi_capture_usb_prepare_manifest();
        return ret == ESP_OK ?
            tud_control_xfer(rhport, request, s_manifest_bytes,
                             sizeof(s_manifest_bytes)) : false;
    case HBPROBE_REQ_CSI_CAPTURE_EXPORT:
        if (request->wValue != 0U && request->wValue != 2U) {
            return false;
        }
        ret = hbprobe_csi_capture_usb_start_export();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    default:
        return false;
    }
}

bool IRAM_ATTR hbprobe_csi_capture_usb_in_complete(uint8_t ep_addr,
                                                   uint32_t xferred_bytes)
{
    const int slot_i = hbprobe_csi_export_ep_slot(ep_addr);
    if (slot_i < 0) {
        return false;
    }
    const uint32_t slot = (uint32_t)slot_i;
    TaskHandle_t task = NULL;
    bool handled = false;
    portENTER_CRITICAL(&s_usb_lock);
    hbprobe_csi_export_endpoint_t *endpoint = &s_usb.endpoint[slot];
    if (endpoint->in_flight) {
        endpoint->in_flight = false;
        endpoint->completion_pending = true;
        endpoint->completed_bytes = xferred_bytes;
        task = s_usb.task;
        handled = true;
    } else if (s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE ||
               hbprobe_usb_stream_owner_get() ==
                   HBPROBE_USB_STREAM_OWNER_CSI_E3) {
        hbprobe_csi_export_increment_saturated(&s_usb.usb_error_count);
        s_usb.last_error = ESP_ERR_INVALID_STATE;
        handled = true;
    }
    portEXIT_CRITICAL(&s_usb_lock);

    if (task != NULL) {
        xTaskNotifyGive(task);
    }
    return handled;
}

bool hbprobe_csi_capture_usb_stream_active(void)
{
    portENTER_CRITICAL(&s_usb_lock);
    const bool active = s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE ||
                        s_usb.task != NULL;
    portEXIT_CRITICAL(&s_usb_lock);
    return active;
}

void hbprobe_csi_capture_usb_reset(void)
{
    TaskHandle_t task = NULL;
    portENTER_CRITICAL(&s_usb_lock);
    if (s_usb.state == HBPROBE_CSI_EXPORT_ACTIVE || s_usb.task != NULL) {
        s_usb.state = HBPROBE_CSI_EXPORT_ERROR;
        s_usb.last_error = ESP_ERR_INVALID_STATE;
        hbprobe_csi_export_increment_saturated(&s_usb.usb_error_count);
        for (uint32_t slot = 0; slot < HBPROBE_CSI_EXPORT_EP_COUNT; slot++) {
            s_usb.endpoint[slot].in_flight = false;
            s_usb.endpoint[slot].completion_pending = false;
            s_usb.endpoint[slot].phase = HBPROBE_CSI_EXPORT_PHASE_IDLE;
        }
        task = s_usb.task;
    }
    portEXIT_CRITICAL(&s_usb_lock);
    if (task != NULL) {
        xTaskNotifyGive(task);
    } else {
        hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_CSI_E3);
    }
}
