#include "hbprobe_uvc_h264.h"

#include <inttypes.h>
#include <stdbool.h>
#include <string.h>

#include "driver/jpeg_encode.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_h264_alloc.h"
#include "esp_h264_enc_single_hw.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hbprobe_ov2710_csi.h"
#include "tusb.h"

static const char *TAG = "hbprobe_uvc_h264";

#define UVC_WIDTH 1920U
#define UVC_HEIGHT 1080U
#define UVC_YUV_BYTES (UVC_WIDTH * UVC_HEIGHT * 3U / 2U)
#define UVC_RGB565_BYTES (UVC_WIDTH * UVC_HEIGHT * 2U)
#define UVC_PREVIEW_WIDTH 320U
#define UVC_PREVIEW_HEIGHT 180U
#define UVC_PREVIEW_BYTES (UVC_PREVIEW_WIDTH * UVC_PREVIEW_HEIGHT * 2U)
#define UVC_STILL_BYTES UVC_RGB565_BYTES
#define UVC_PREVIEW_INTERVAL_100NS 1000000U
#define UVC_MJPEG_INTERVAL_100NS 400000U
#define UVC_H264_INTERVAL_100NS 400000U
#define UVC_STREAM_COUNT 2U
#define UVC_H264_STREAM HBPROBE_UVC_H264_STREAM_INDEX
#define UVC_PREVIEW_STREAM HBPROBE_UVC_PREVIEW_STREAM_INDEX
#define UVC_H264_OUTPUT_SLOTS 3U
#define UVC_H264_OUTPUT_CAPACITY (1024U * 1024U)
#define UVC_PREVIEW_OUTPUT_SLOTS 2U
#define UVC_PREVIEW_OUTPUT_CAPACITY (1024U * 1024U)
#define UVC_MJPEG_QUALITY 75U
#define UVC_MJPEG_TIMEOUT_MS 100
#define UVC_USB_PUMP_STACK_BYTES 4096U
#define UVC_USB_PUMP_PRIORITY 5U
#define UVC_STILL_TX_QUEUE_DEPTH 1U
#define UVC_PSRAM_CACHE_ALIGNMENT 128U
#define UVC_STILL_DUPLICATE_CACHE_US 1500000LL

typedef enum {
  HBPROBE_UVC_XFER_IDLE = 0,
  HBPROBE_UVC_XFER_PENDING,
  HBPROBE_UVC_XFER_COMPLETE,
  HBPROBE_UVC_XFER_FAILED,
  HBPROBE_UVC_XFER_RESET,
} hbprobe_uvc_xfer_state_t;

typedef struct {
  TaskHandle_t waiter;
  hbprobe_uvc_xfer_state_t xfer_state;
  uint32_t session_epoch;
  uint32_t commit_count;
  uint32_t submitted_frames;
  uint32_t completed_frames;
  uint32_t failed_frames;
  uint32_t reset_count;
  uint32_t expected_packet_bytes;
  uint32_t actual_packet_bytes;
  int64_t pending_since_us;
  video_probe_and_commit_control_t committed;
  bool committed_valid;
} hbprobe_uvc_stream_state_t;

typedef struct {
  uint8_t *buffer;
  size_t capacity;
  size_t length;
  uint32_t session_epoch;
} hbprobe_uvc_output_slot_t;

typedef struct {
  uint_fast8_t stm_idx;
  QueueHandle_t free_slots;
  QueueHandle_t ready_slots;
} hbprobe_uvc_pump_context_t;

typedef struct {
  uint8_t *buffer;
  size_t length;
  uint32_t generation;
  uint8_t format_index;
} hbprobe_uvc_still_ready_t;

static esp_h264_enc_handle_t s_encoder;
static hbprobe_uvc_stream_state_t s_stream[UVC_STREAM_COUNT];
static hbprobe_uvc_output_slot_t s_h264_slots[UVC_H264_OUTPUT_SLOTS];
static hbprobe_uvc_output_slot_t s_preview_slots[UVC_PREVIEW_OUTPUT_SLOTS];
static uint8_t *s_h264_keepalive_buffer;
static size_t s_h264_keepalive_length;
static uint8_t *s_still_buffer;
static size_t s_still_buffer_capacity;
static jpeg_encoder_handle_t s_mjpeg_encoder;
static SemaphoreHandle_t s_mjpeg_lock;
static hbprobe_uvc_pump_context_t s_pump[UVC_STREAM_COUNT];
static TaskHandle_t s_pump_tasks[UVC_STREAM_COUNT];
static QueueHandle_t s_still_ready_queue;
static TaskHandle_t s_still_tx_task;
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile uint16_t s_usb_sof_counter;
static bool s_encoder_restart_requested = true;
static volatile bool s_usb_suspended;
static hbprobe_uvc_capture_route_t s_requested_capture_route =
    HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
static hbprobe_uvc_capture_route_t s_live_capture_route =
    HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
static bool s_still_requested;
static bool s_still_buffer_owned;
/* A Still trigger can arrive immediately after TinyUSB completes the previous
 * transfer but before the CSI task has released its buffer.  Keep request and
 * owner generations separate so stale cleanup can never consume the newer
 * trigger or make the shared PSRAM buffer available to two producers. */
static uint32_t s_still_generation;
static uint32_t s_still_owner_generation;
static uint8_t s_still_format_index = HBPROBE_UVC_PREVIEW_FORMAT_YUY2;
static uint8_t s_still_owner_format_index;
static uint8_t s_still_frame_index = 1U;
static uint32_t s_still_expected_max_bytes = UVC_STILL_BYTES;
static uint32_t s_still_owner_expected_max_bytes;
static bool s_still_cache_valid;
static size_t s_still_cache_size;
static uint8_t s_still_cache_format_index;
static int64_t s_still_cache_completed_us;
static uint32_t s_activity_epoch;
static uint64_t s_encode_total_us;
static uint32_t s_encode_count;
static uint32_t s_encode_max_us;
static uint32_t s_encoded_au_max_bytes;
static uint32_t s_h264_output_overflows;
static uint64_t s_mjpeg_encode_total_us;
static uint32_t s_mjpeg_count;
static uint32_t s_mjpeg_encode_max_us;
static uint32_t s_mjpeg_max_bytes;
static uint32_t s_mjpeg_failures;

_Static_assert(UVC_YUV_BYTES == 3110400U, "unexpected 1080p YUV420 frame size");
_Static_assert(UVC_RGB565_BYTES == 4147200U,
               "unexpected 1080p RGB565 frame size");
_Static_assert((UVC_H264_OUTPUT_CAPACITY % UVC_PSRAM_CACHE_ALIGNMENT) == 0,
               "H.264 output capacity must be cache-line aligned");
_Static_assert((UVC_PREVIEW_OUTPUT_CAPACITY % UVC_PSRAM_CACHE_ALIGNMENT) == 0,
               "MJPEG output capacity must be cache-line aligned");

static esp_err_t hbprobe_uvc_submit_frame(uint_fast8_t stm_idx, uint8_t *frame,
                                          size_t frame_size,
                                          uint32_t expected_epoch,
                                          bool still_image);
static esp_err_t hbprobe_uvc_still_buffer_transfer(uint8_t *frame,
                                                   size_t frame_size,
                                                   uint32_t owner_generation,
                                                   uint8_t format_index);

static bool
hbprobe_uvc_commit_changed(const hbprobe_uvc_stream_state_t *stream,
                           const video_probe_and_commit_control_t *parameters) {
  if (!stream->committed_valid) {
    return true;
  }
  return stream->committed.bFormatIndex != parameters->bFormatIndex ||
         stream->committed.bFrameIndex != parameters->bFrameIndex ||
         stream->committed.dwFrameInterval != parameters->dwFrameInterval ||
         stream->committed.dwMaxVideoFrameSize !=
             parameters->dwMaxVideoFrameSize ||
         stream->committed.dwMaxPayloadTransferSize !=
             parameters->dwMaxPayloadTransferSize;
}

static void hbprobe_uvc_finish_xfer(uint_fast8_t stm_idx,
                                    hbprobe_uvc_xfer_state_t state,
                                    uint32_t expected_bytes,
                                    uint32_t actual_bytes) {
  if (stm_idx >= UVC_STREAM_COUNT) {
    return;
  }

  TaskHandle_t waiter = NULL;
  portENTER_CRITICAL(&s_state_lock);
  hbprobe_uvc_stream_state_t *stream = &s_stream[stm_idx];
  stream->expected_packet_bytes = expected_bytes;
  stream->actual_packet_bytes = actual_bytes;
  if (stream->xfer_state == HBPROBE_UVC_XFER_PENDING ||
      state == HBPROBE_UVC_XFER_RESET) {
    stream->xfer_state = state;
    if (state == HBPROBE_UVC_XFER_COMPLETE) {
      stream->completed_frames++;
    } else if (state == HBPROBE_UVC_XFER_FAILED) {
      stream->failed_frames++;
    } else if (state == HBPROBE_UVC_XFER_RESET) {
      stream->reset_count++;
    }
    waiter = stream->waiter;
  }
  portEXIT_CRITICAL(&s_state_lock);

  if (waiter != NULL) {
    xTaskNotifyGive(waiter);
  }
}

static uint32_t hbprobe_uvc_session_epoch(uint_fast8_t stm_idx) {
  uint32_t epoch;
  portENTER_CRITICAL(&s_state_lock);
  epoch = s_stream[stm_idx].session_epoch;
  portEXIT_CRITICAL(&s_state_lock);
  return epoch;
}

static bool hbprobe_uvc_encoder_restart_pending(void) {
  bool pending;
  portENTER_CRITICAL(&s_state_lock);
  pending = s_encoder_restart_requested;
  portEXIT_CRITICAL(&s_state_lock);
  return pending;
}

static bool hbprobe_uvc_frame_in_flight(uint_fast8_t stm_idx) {
  bool pending;
  portENTER_CRITICAL(&s_state_lock);
  pending = s_stream[stm_idx].xfer_state == HBPROBE_UVC_XFER_PENDING;
  portEXIT_CRITICAL(&s_state_lock);
  return pending;
}

static void hbprobe_uvc_signal_activity(void) {
  TaskHandle_t waiters[UVC_STREAM_COUNT] = {0};
  portENTER_CRITICAL(&s_state_lock);
  s_activity_epoch++;
  for (uint_fast8_t i = 0; i < UVC_STREAM_COUNT; ++i) {
    if (s_stream[i].xfer_state == HBPROBE_UVC_XFER_PENDING) {
      waiters[i] = s_stream[i].waiter;
    }
  }
  portEXIT_CRITICAL(&s_state_lock);
  for (uint_fast8_t i = 0; i < UVC_STREAM_COUNT; ++i) {
    if (waiters[i] != NULL) {
      xTaskNotifyGive(waiters[i]);
    }
  }
}

static esp_err_t hbprobe_uvc_restart_encoder_if_requested(void) {
  bool restart;
  portENTER_CRITICAL(&s_state_lock);
  restart = s_encoder_restart_requested;
  s_encoder_restart_requested = false;
  portEXIT_CRITICAL(&s_state_lock);

  if (!restart) {
    return ESP_OK;
  }

  if (esp_h264_enc_close(s_encoder) != ESP_H264_ERR_OK ||
      esp_h264_enc_open(s_encoder) != ESP_H264_ERR_OK) {
    portENTER_CRITICAL(&s_state_lock);
    s_encoder_restart_requested = true;
    portEXIT_CRITICAL(&s_state_lock);
    return ESP_FAIL;
  }
  ESP_LOGI(TAG, "H.264 encoder restarted; next access unit is IDR/SPS/PPS");
  return ESP_OK;
}

static void hbprobe_uvc_invalidate_h264_chain(uint32_t encoded_epoch) {
  bool invalidated = false;
  portENTER_CRITICAL(&s_state_lock);
  if (s_stream[UVC_H264_STREAM].session_epoch == encoded_epoch) {
    s_stream[UVC_H264_STREAM].session_epoch++;
    s_encoder_restart_requested = true;
    invalidated = true;
  }
  portEXIT_CRITICAL(&s_state_lock);
  if (invalidated) {
    ESP_LOGW(TAG, "discarded encoded access unit; H.264 chain invalidated "
                  "and next delivered frame will be IDR");
  }
}

static esp_err_t hbprobe_uvc_init_output_pool(uint_fast8_t stm_idx,
                                              hbprobe_uvc_output_slot_t *slots,
                                              size_t slot_count,
                                              uint32_t capacity,
                                              bool jpeg_output) {
  hbprobe_uvc_pump_context_t *pump = &s_pump[stm_idx];
  pump->stm_idx = stm_idx;
  pump->free_slots =
      xQueueCreate(slot_count, sizeof(hbprobe_uvc_output_slot_t *));
  pump->ready_slots =
      xQueueCreate(slot_count, sizeof(hbprobe_uvc_output_slot_t *));
  if (pump->free_slots == NULL || pump->ready_slots == NULL) {
    return ESP_ERR_NO_MEM;
  }

  for (size_t i = 0; i < slot_count; ++i) {
    size_t actual_size = capacity;
    if (jpeg_output) {
      const jpeg_encode_memory_alloc_cfg_t mem_cfg = {
          .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER,
      };
      slots[i].buffer =
          jpeg_alloc_encoder_mem(capacity, &mem_cfg, &actual_size);
    } else {
      uint32_t h264_actual_size = capacity;
      slots[i].buffer =
          esp_h264_aligned_calloc(UVC_PSRAM_CACHE_ALIGNMENT, 1, capacity,
                                  &h264_actual_size, ESP_H264_MEM_SPIRAM);
      actual_size = h264_actual_size;
    }
    if (slots[i].buffer == NULL) {
      return ESP_ERR_NO_MEM;
    }
    if ((((uintptr_t)slots[i].buffer) % UVC_PSRAM_CACHE_ALIGNMENT) != 0 ||
        (actual_size % UVC_PSRAM_CACHE_ALIGNMENT) != 0) {
      if (jpeg_output) {
        heap_caps_free(slots[i].buffer);
      } else {
        esp_h264_free(slots[i].buffer);
      }
      slots[i].buffer = NULL;
      return ESP_ERR_INVALID_STATE;
    }
    slots[i].capacity = actual_size;
    hbprobe_uvc_output_slot_t *slot = &slots[i];
    if (xQueueSend(pump->free_slots, &slot, 0) != pdTRUE) {
      return ESP_FAIL;
    }
  }
  return ESP_OK;
}

static void hbprobe_uvc_log_spiram(const char *phase) {
  ESP_LOGI(TAG, "PSRAM %s: free=%u largest=%u", phase,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

static esp_err_t hbprobe_uvc_init_mjpeg(void) {
  s_mjpeg_lock = xSemaphoreCreateMutex();
  if (s_mjpeg_lock == NULL) {
    return ESP_ERR_NO_MEM;
  }

  const jpeg_encode_engine_cfg_t jpeg_config = {
      .timeout_ms = UVC_MJPEG_TIMEOUT_MS,
  };
  return jpeg_new_encoder_engine(&jpeg_config, &s_mjpeg_encoder);
}

static void hbprobe_uvc_deinit_mjpeg(void) {
  if (s_mjpeg_encoder != NULL) {
    (void)jpeg_del_encoder_engine(s_mjpeg_encoder);
    s_mjpeg_encoder = NULL;
  }
  if (s_mjpeg_lock != NULL) {
    vSemaphoreDelete(s_mjpeg_lock);
    s_mjpeg_lock = NULL;
  }
}

static void hbprobe_uvc_deinit_output_pumps(void) {
  if (s_still_tx_task != NULL) {
    vTaskDelete(s_still_tx_task);
    s_still_tx_task = NULL;
  }
  if (s_still_ready_queue != NULL) {
    vQueueDelete(s_still_ready_queue);
    s_still_ready_queue = NULL;
  }
  for (uint_fast8_t stm_idx = 0; stm_idx < UVC_STREAM_COUNT; ++stm_idx) {
    if (s_pump_tasks[stm_idx] != NULL) {
      vTaskDelete(s_pump_tasks[stm_idx]);
      s_pump_tasks[stm_idx] = NULL;
    }
    if (s_pump[stm_idx].free_slots != NULL) {
      vQueueDelete(s_pump[stm_idx].free_slots);
      s_pump[stm_idx].free_slots = NULL;
    }
    if (s_pump[stm_idx].ready_slots != NULL) {
      vQueueDelete(s_pump[stm_idx].ready_slots);
      s_pump[stm_idx].ready_slots = NULL;
    }
  }
  for (size_t i = 0; i < UVC_H264_OUTPUT_SLOTS; ++i) {
    esp_h264_free(s_h264_slots[i].buffer);
    memset(&s_h264_slots[i], 0, sizeof(s_h264_slots[i]));
  }
  for (size_t i = 0; i < UVC_PREVIEW_OUTPUT_SLOTS; ++i) {
    heap_caps_free(s_preview_slots[i].buffer);
    memset(&s_preview_slots[i], 0, sizeof(s_preview_slots[i]));
  }
  esp_h264_free(s_h264_keepalive_buffer);
  s_h264_keepalive_buffer = NULL;
  s_h264_keepalive_length = 0;
  esp_h264_free(s_still_buffer);
  s_still_buffer = NULL;
  s_still_buffer_capacity = 0;
  hbprobe_uvc_deinit_mjpeg();
  portENTER_CRITICAL(&s_state_lock);
  s_still_requested = false;
  s_still_buffer_owned = false;
  s_still_generation++;
  s_still_owner_generation = 0;
  s_still_owner_format_index = 0;
  s_still_owner_expected_max_bytes = 0;
  s_still_cache_valid = false;
  s_still_cache_size = 0;
  s_still_cache_format_index = 0;
  s_still_cache_completed_us = 0;
  s_live_capture_route = HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
  s_requested_capture_route = HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
  portEXIT_CRITICAL(&s_state_lock);
}

static void hbprobe_uvc_output_pump_task(void *arg) {
  hbprobe_uvc_pump_context_t *pump = arg;
  for (;;) {
    hbprobe_uvc_output_slot_t *slot = NULL;
    if (xQueueReceive(pump->ready_slots, &slot, portMAX_DELAY) != pdTRUE ||
        slot == NULL) {
      continue;
    }

    bool const current_epoch =
        slot->session_epoch == hbprobe_uvc_session_epoch(pump->stm_idx);
    bool encoded_h264_dropped = false;
    if (current_epoch && tud_video_n_streaming(0, pump->stm_idx) &&
        !s_usb_suspended) {
      esp_err_t const result =
          hbprobe_uvc_submit_frame(pump->stm_idx, slot->buffer, slot->length,
                                   slot->session_epoch, false);
      if (result == ESP_ERR_NOT_FINISHED) {
        /* An activity change detached this waiter while TinyUSB still
         * owns the slot.  Quarantine it until complete/error/reset
         * closes the ownership interval. */
        while (hbprobe_uvc_frame_in_flight(pump->stm_idx)) {
          vTaskDelay(pdMS_TO_TICKS(10));
        }
      }
      encoded_h264_dropped =
          pump->stm_idx == UVC_H264_STREAM && result != ESP_OK;
    } else {
      encoded_h264_dropped = pump->stm_idx == UVC_H264_STREAM && current_epoch;
    }
    if (encoded_h264_dropped) {
      hbprobe_uvc_invalidate_h264_chain(slot->session_epoch);
    }

    slot->length = 0;
    (void)xQueueSend(pump->free_slots, &slot, portMAX_DELAY);
  }
}

static void hbprobe_uvc_still_tx_task(void *arg) {
  (void)arg;
  for (;;) {
    hbprobe_uvc_still_ready_t ready = {0};
    if (xQueueReceive(s_still_ready_queue, &ready, portMAX_DELAY) != pdTRUE ||
        ready.buffer == NULL || ready.length == 0) {
      continue;
    }

    int64_t const started_us = esp_timer_get_time();
    esp_err_t const ret = hbprobe_uvc_still_buffer_transfer(
        ready.buffer, ready.length, ready.generation, ready.format_index);
    uint32_t const transfer_us = (uint32_t)(esp_timer_get_time() - started_us);
    if (ret == ESP_OK) {
      ESP_LOGI(TAG, "1080p Still USB transfer complete in %" PRIu32 " us",
               transfer_us);
    } else {
      ESP_LOGW(TAG, "1080p Still USB transfer aborted: %s after %" PRIu32 " us",
               esp_err_to_name(ret), transfer_us);
    }
  }
}

esp_err_t hbprobe_uvc_h264_start(void) {
  const esp_h264_enc_cfg_hw_t config = {
      .pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY,
      .gop = 25,
      .fps = 25,
      .res = {.width = UVC_WIDTH, .height = UVC_HEIGHT},
      .rc = {.bitrate = 4000000, .qp_min = 20, .qp_max = 36},
  };
  hbprobe_uvc_log_spiram("before encoder");
  if (esp_h264_enc_hw_new(&config, &s_encoder) != ESP_H264_ERR_OK ||
      esp_h264_enc_open(s_encoder) != ESP_H264_ERR_OK) {
    return ESP_FAIL;
  }
  hbprobe_uvc_log_spiram("after encoder");
  esp_err_t ret = hbprobe_uvc_init_mjpeg();
  if (ret == ESP_OK) {
    hbprobe_uvc_log_spiram("after MJPEG engine");
  }
  if (ret == ESP_OK) {
    ret = hbprobe_uvc_init_output_pool(UVC_PREVIEW_STREAM, s_preview_slots,
                                       UVC_PREVIEW_OUTPUT_SLOTS,
                                       UVC_PREVIEW_OUTPUT_CAPACITY, true);
  }
  if (ret == ESP_OK) {
    hbprobe_uvc_log_spiram("after Preview pool");
  }
  if (ret == ESP_OK) {
    ret = hbprobe_uvc_init_output_pool(UVC_H264_STREAM, s_h264_slots,
                                       UVC_H264_OUTPUT_SLOTS,
                                       UVC_H264_OUTPUT_CAPACITY, false);
  }
  if (ret == ESP_OK) {
    hbprobe_uvc_log_spiram("after H.264 pool");
  }
  if (ret == ESP_OK) {
    uint32_t actual_size = UVC_H264_OUTPUT_CAPACITY;
    s_h264_keepalive_buffer = esp_h264_aligned_calloc(
        UVC_PSRAM_CACHE_ALIGNMENT, 1, UVC_H264_OUTPUT_CAPACITY, &actual_size,
        ESP_H264_MEM_SPIRAM);
    if (s_h264_keepalive_buffer == NULL ||
        actual_size < UVC_H264_OUTPUT_CAPACITY) {
      esp_h264_free(s_h264_keepalive_buffer);
      s_h264_keepalive_buffer = NULL;
      ret = ESP_ERR_NO_MEM;
    }
  }
  if (ret == ESP_OK) {
    uint32_t actual_size = UVC_STILL_BYTES;
    s_still_buffer =
        esp_h264_aligned_calloc(UVC_PSRAM_CACHE_ALIGNMENT, 1, UVC_STILL_BYTES,
                                &actual_size, ESP_H264_MEM_SPIRAM);
    if (s_still_buffer == NULL || actual_size < UVC_STILL_BYTES ||
        (((uintptr_t)s_still_buffer) % UVC_PSRAM_CACHE_ALIGNMENT) != 0) {
      esp_h264_free(s_still_buffer);
      s_still_buffer = NULL;
      ret = ESP_ERR_NO_MEM;
    } else {
      s_still_buffer_capacity = actual_size;
      hbprobe_uvc_log_spiram("after 1080p Still buffer");
    }
  }
  if (ret == ESP_OK) {
    s_still_ready_queue = xQueueCreate(UVC_STILL_TX_QUEUE_DEPTH,
                                       sizeof(hbprobe_uvc_still_ready_t));
    if (s_still_ready_queue == NULL) {
      ret = ESP_ERR_NO_MEM;
    }
  }
  if (ret == ESP_OK && xTaskCreatePinnedToCore(
                           hbprobe_uvc_output_pump_task, "uvc_preview_tx",
                           UVC_USB_PUMP_STACK_BYTES,
                           &s_pump[UVC_PREVIEW_STREAM], UVC_USB_PUMP_PRIORITY,
                           &s_pump_tasks[UVC_PREVIEW_STREAM], 1) != pdPASS) {
    ret = ESP_ERR_NO_MEM;
  }
  if (ret == ESP_OK &&
      xTaskCreatePinnedToCore(hbprobe_uvc_output_pump_task, "uvc_h264_tx",
                              UVC_USB_PUMP_STACK_BYTES,
                              &s_pump[UVC_H264_STREAM], UVC_USB_PUMP_PRIORITY,
                              &s_pump_tasks[UVC_H264_STREAM], 1) != pdPASS) {
    ret = ESP_ERR_NO_MEM;
  }
  if (ret == ESP_OK &&
      xTaskCreatePinnedToCore(
          hbprobe_uvc_still_tx_task, "uvc_still_tx", UVC_USB_PUMP_STACK_BYTES,
          NULL, UVC_USB_PUMP_PRIORITY, &s_still_tx_task, 1) != pdPASS) {
    ret = ESP_ERR_NO_MEM;
  }
  if (ret != ESP_OK) {
    hbprobe_uvc_deinit_output_pumps();
    (void)esp_h264_enc_close(s_encoder);
    (void)esp_h264_enc_del(s_encoder);
    s_encoder = NULL;
    return ret;
  }

  ESP_LOGI(TAG,
           "UVC H.264 1920x1080@25 plus Preview YUY2/MJPEG ready; "
           "H.264 slots=%u x %u, MJPEG slots=%u x %u quality=%u; "
           "sensor 3A remains disabled",
           UVC_H264_OUTPUT_SLOTS, UVC_H264_OUTPUT_CAPACITY,
           UVC_PREVIEW_OUTPUT_SLOTS, UVC_PREVIEW_OUTPUT_CAPACITY,
           UVC_MJPEG_QUALITY);
  tud_sof_cb_enable(true);
  ret = hbprobe_ov2710_uvc_start();
  if (ret != ESP_OK) {
    hbprobe_uvc_deinit_output_pumps();
    (void)esp_h264_enc_close(s_encoder);
    (void)esp_h264_enc_del(s_encoder);
    s_encoder = NULL;
  }
  return ret;
}

void tud_sof_cb(uint32_t frame_count) {
  s_usb_sof_counter = (uint16_t)frame_count;
}

uint16_t tud_video_h264_sof_counter_cb(void) { return s_usb_sof_counter; }

static esp_err_t hbprobe_uvc_submit_frame(uint_fast8_t stm_idx, uint8_t *frame,
                                          size_t frame_size,
                                          uint32_t expected_epoch,
                                          bool still_image) {
  if (stm_idx >= UVC_STREAM_COUNT || frame == NULL || frame_size == 0) {
    return ESP_ERR_INVALID_ARG;
  }
  if (s_usb_suspended || !tud_video_n_streaming(0, stm_idx)) {
    return ESP_ERR_INVALID_STATE;
  }

  TaskHandle_t const current_task = xTaskGetCurrentTaskHandle();
  int64_t const transfer_started_us = esp_timer_get_time();
  (void)ulTaskNotifyTake(pdTRUE, 0);
  portENTER_CRITICAL(&s_state_lock);
  hbprobe_uvc_stream_state_t *stream = &s_stream[stm_idx];
  if (stream->session_epoch != expected_epoch) {
    portEXIT_CRITICAL(&s_state_lock);
    return ESP_ERR_INVALID_STATE;
  }
  if (stream->xfer_state == HBPROBE_UVC_XFER_PENDING) {
    portEXIT_CRITICAL(&s_state_lock);
    return ESP_ERR_NOT_FINISHED;
  }
  uint32_t const activity_epoch = s_activity_epoch;
  stream->waiter = current_task;
  stream->xfer_state = HBPROBE_UVC_XFER_PENDING;
  stream->pending_since_us = transfer_started_us;
  stream->submitted_frames++;
  stream->expected_packet_bytes = 0;
  stream->actual_packet_bytes = 0;
  portEXIT_CRITICAL(&s_state_lock);

  bool const submitted =
      still_image
          ? (stm_idx == UVC_PREVIEW_STREAM &&
             tud_video_n_still_frame_xfer(0, stm_idx, frame, frame_size))
          : tud_video_n_frame_xfer(0, stm_idx, frame, frame_size);
  if (!submitted) {
    hbprobe_uvc_finish_xfer(stm_idx, HBPROBE_UVC_XFER_FAILED, 0, 0);
  }

  int64_t last_warning_us = 0;
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
    hbprobe_uvc_xfer_state_t state;
    int64_t pending_since_us;
    uint32_t completed_frames;
    uint32_t failed_frames;
    uint32_t current_activity_epoch;
    portENTER_CRITICAL(&s_state_lock);
    state = stream->xfer_state;
    pending_since_us = stream->pending_since_us;
    completed_frames = stream->completed_frames;
    failed_frames = stream->failed_frames;
    current_activity_epoch = s_activity_epoch;
    if (state != HBPROBE_UVC_XFER_PENDING) {
      stream->waiter = NULL;
      stream->xfer_state = HBPROBE_UVC_XFER_IDLE;
    }
    portEXIT_CRITICAL(&s_state_lock);

    if (!still_image && state == HBPROBE_UVC_XFER_PENDING &&
        current_activity_epoch != activity_epoch) {
      bool detached = false;
      portENTER_CRITICAL(&s_state_lock);
      if (stream->xfer_state == HBPROBE_UVC_XFER_PENDING &&
          stream->waiter == current_task) {
        stream->waiter = NULL;
        detached = true;
      }
      portEXIT_CRITICAL(&s_state_lock);
      if (detached) {
        return ESP_ERR_NOT_FINISHED;
      }
    }

    if (state == HBPROBE_UVC_XFER_COMPLETE) {
      if ((completed_frames % 100U) == 0U) {
        ESP_LOGI(TAG,
                 "stream=%u stats epoch=%" PRIu32 " complete=%" PRIu32
                 " failed=%" PRIu32,
                 (unsigned)stm_idx, hbprobe_uvc_session_epoch(stm_idx),
                 completed_frames, failed_frames);
      }
      return ESP_OK;
    }
    if (state == HBPROBE_UVC_XFER_FAILED || state == HBPROBE_UVC_XFER_RESET) {
      return ESP_ERR_INVALID_STATE;
    }

    int64_t const now_us = esp_timer_get_time();
    if (now_us - pending_since_us >= 5000000 &&
        now_us - last_warning_us >= 5000000) {
      ESP_LOGW(TAG,
               "stream=%u bulk transfer pending for %" PRId64
               " ms; buffer remains USB-owned",
               (unsigned)stm_idx, (now_us - pending_since_us) / 1000);
      last_warning_us = now_us;
    }
  }
}

esp_err_t hbprobe_uvc_h264_submit_yuv420(uint8_t *frame, size_t frame_size) {
  if (frame == NULL || frame_size != UVC_YUV_BYTES || s_encoder == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  if (s_usb_suspended || !tud_video_n_streaming(0, UVC_H264_STREAM)) {
    return ESP_ERR_INVALID_STATE;
  }

  hbprobe_uvc_output_slot_t *slot = NULL;
  if (xQueueReceive(s_pump[UVC_H264_STREAM].free_slots, &slot, 0) != pdTRUE ||
      slot == NULL) {
    return ESP_ERR_NOT_FINISHED;
  }
  esp_err_t ret = hbprobe_uvc_restart_encoder_if_requested();
  if (ret != ESP_OK) {
    (void)xQueueSend(s_pump[UVC_H264_STREAM].free_slots, &slot, 0);
    return ret;
  }

  const uint32_t encode_epoch = hbprobe_uvc_session_epoch(UVC_H264_STREAM);
  esp_h264_enc_in_frame_t input = {
      .raw_data = {.buffer = frame, .len = frame_size},
  };
  esp_h264_enc_out_frame_t encoded = {
      .raw_data =
          {
              .buffer = slot->buffer,
              .len = (uint32_t)slot->capacity,
          },
  };
  int64_t const encode_started_us = esp_timer_get_time();
  esp_h264_err_t const encode_result =
      esp_h264_enc_process(s_encoder, &input, &encoded);
  uint32_t const encode_us =
      (uint32_t)(esp_timer_get_time() - encode_started_us);
  s_encode_count++;
  s_encode_total_us += encode_us;
  if (encode_us > s_encode_max_us) {
    s_encode_max_us = encode_us;
  }
  if (encode_result == ESP_H264_ERR_OK && encoded.length <= slot->capacity &&
      encoded.length > s_encoded_au_max_bytes) {
    s_encoded_au_max_bytes = encoded.length;
  }
  if ((s_encode_count % 100U) == 0U) {
    ESP_LOGI(TAG,
             "encoder stats frames=%" PRIu32 " avg_us=%" PRIu64
             " max_us=%" PRIu32 " max_au=%" PRIu32 " output_overflows=%" PRIu32,
             s_encode_count, s_encode_total_us / s_encode_count,
             s_encode_max_us, s_encoded_au_max_bytes, s_h264_output_overflows);
  }
  if (encode_result != ESP_H264_ERR_OK || encoded.length == 0 ||
      encoded.length > slot->capacity) {
    bool const output_overflow = encode_result == ESP_H264_ERR_TIMEOUT ||
                                 encode_result == ESP_H264_ERR_MEM ||
                                 encode_result == ESP_H264_ERR_OVERFLOW ||
                                 encoded.length > slot->capacity;
    if (output_overflow) {
      s_h264_output_overflows++;
      ESP_LOGW(TAG,
               "H.264 AU exceeded %u-byte output slot or timed out "
               "result=%d length=%" PRIu32 "; dropping AU and forcing IDR",
               (unsigned)slot->capacity, (int)encode_result, encoded.length);
    }
    hbprobe_uvc_invalidate_h264_chain(encode_epoch);
    (void)xQueueSend(s_pump[UVC_H264_STREAM].free_slots, &slot, 0);
    return output_overflow ? ESP_ERR_NOT_FINISHED : ESP_FAIL;
  }
  if (encode_epoch != hbprobe_uvc_session_epoch(UVC_H264_STREAM) ||
      hbprobe_uvc_encoder_restart_pending()) {
    (void)xQueueSend(s_pump[UVC_H264_STREAM].free_slots, &slot, 0);
    return ESP_ERR_INVALID_STATE;
  }

  if (encoded.frame_type == ESP_H264_FRAME_TYPE_IDR &&
      s_h264_keepalive_buffer != NULL &&
      encoded.length <= UVC_H264_OUTPUT_CAPACITY) {
    memcpy(s_h264_keepalive_buffer, slot->buffer, encoded.length);
    s_h264_keepalive_length = encoded.length;
  }

  slot->length = encoded.length;
  slot->session_epoch = encode_epoch;
  if (xQueueSend(s_pump[UVC_H264_STREAM].ready_slots, &slot, 0) != pdTRUE) {
    hbprobe_uvc_invalidate_h264_chain(encode_epoch);
    slot->length = 0;
    (void)xQueueSend(s_pump[UVC_H264_STREAM].free_slots, &slot, 0);
    return ESP_ERR_NOT_FINISHED;
  }
  return ESP_OK;
}

esp_err_t hbprobe_uvc_h264_keepalive_submit(void) {
  if (s_h264_keepalive_buffer == NULL || s_h264_keepalive_length == 0 ||
      s_usb_suspended || !tud_video_n_streaming(0, UVC_H264_STREAM)) {
    return ESP_ERR_INVALID_STATE;
  }
  hbprobe_uvc_output_slot_t *slot = NULL;
  if (xQueueReceive(s_pump[UVC_H264_STREAM].free_slots, &slot, 0) != pdTRUE ||
      slot == NULL) {
    return ESP_ERR_NOT_FINISHED;
  }
  const size_t length = s_h264_keepalive_length;
  if (length > slot->capacity) {
    (void)xQueueSend(s_pump[UVC_H264_STREAM].free_slots, &slot, 0);
    return ESP_ERR_INVALID_SIZE;
  }
  memcpy(slot->buffer, s_h264_keepalive_buffer, length);
  esp_err_t const sync_ret = esp_cache_msync(
      slot->buffer, length,
      ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  if (sync_ret != ESP_OK) {
    (void)xQueueSend(s_pump[UVC_H264_STREAM].free_slots, &slot, 0);
    return sync_ret;
  }
  slot->length = length;
  slot->session_epoch = hbprobe_uvc_session_epoch(UVC_H264_STREAM);
  if (xQueueSend(s_pump[UVC_H264_STREAM].ready_slots, &slot, 0) != pdTRUE) {
    slot->length = 0;
    (void)xQueueSend(s_pump[UVC_H264_STREAM].free_slots, &slot, 0);
    return ESP_ERR_NOT_FINISHED;
  }
  return ESP_OK;
}

static hbprobe_uvc_output_slot_t *
hbprobe_uvc_preview_slot_from_buffer(uint8_t *frame) {
  for (size_t i = 0; i < UVC_PREVIEW_OUTPUT_SLOTS; ++i) {
    if (s_preview_slots[i].buffer == frame) {
      return &s_preview_slots[i];
    }
  }
  return NULL;
}

static bool hbprobe_uvc_preview_config_is_current(
    const hbprobe_uvc_preview_config_t *config) {
  bool current;
  portENTER_CRITICAL(&s_state_lock);
  const hbprobe_uvc_stream_state_t *stream = &s_stream[UVC_PREVIEW_STREAM];
  current = config != NULL && stream->committed_valid &&
            stream->session_epoch == config->session_epoch &&
            stream->committed.bFormatIndex == config->format_index &&
            stream->committed.bFrameIndex == config->frame_index &&
            stream->committed.dwFrameInterval == config->interval_100ns &&
            stream->committed.dwMaxVideoFrameSize == config->max_frame_size;
  portEXIT_CRITICAL(&s_state_lock);
  return current;
}

hbprobe_uvc_capture_route_t hbprobe_uvc_capture_route_snapshot(void) {
  hbprobe_uvc_capture_route_t route;
  portENTER_CRITICAL(&s_state_lock);
  route = s_requested_capture_route;
  portEXIT_CRITICAL(&s_state_lock);
  return route;
}

esp_err_t
hbprobe_uvc_preview_config_snapshot(hbprobe_uvc_preview_config_t *config) {
  if (config == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  memset(config, 0, sizeof(*config));
  if (s_usb_suspended || !tud_video_n_streaming(0, UVC_PREVIEW_STREAM)) {
    return ESP_ERR_INVALID_STATE;
  }

  esp_err_t ret = ESP_ERR_INVALID_STATE;
  portENTER_CRITICAL(&s_state_lock);
  const hbprobe_uvc_stream_state_t *stream = &s_stream[UVC_PREVIEW_STREAM];
  if (stream->committed_valid &&
      (stream->committed.bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_YUY2 ||
       stream->committed.bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG)) {
    config->format_index = stream->committed.bFormatIndex;
    config->frame_index = stream->committed.bFrameIndex;
    config->interval_100ns = stream->committed.dwFrameInterval;
    config->max_frame_size = stream->committed.dwMaxVideoFrameSize;
    config->session_epoch = stream->session_epoch;
    ret = ESP_OK;
  }
  portEXIT_CRITICAL(&s_state_lock);
  return ret;
}

esp_err_t
hbprobe_uvc_preview_buffer_acquire(const hbprobe_uvc_preview_config_t *config,
                                   uint8_t **frame, size_t *capacity) {
  if (config == NULL || frame == NULL || capacity == NULL ||
      (config->format_index != HBPROBE_UVC_PREVIEW_FORMAT_YUY2 &&
       config->format_index != HBPROBE_UVC_PREVIEW_FORMAT_MJPEG)) {
    return ESP_ERR_INVALID_ARG;
  }
  *frame = NULL;
  *capacity = 0;
  if (s_usb_suspended || !tud_video_n_streaming(0, UVC_PREVIEW_STREAM) ||
      !hbprobe_uvc_preview_config_is_current(config)) {
    return ESP_ERR_INVALID_STATE;
  }

  hbprobe_uvc_output_slot_t *slot = NULL;
  if (xQueueReceive(s_pump[UVC_PREVIEW_STREAM].free_slots, &slot, 0) !=
          pdTRUE ||
      slot == NULL) {
    return ESP_ERR_NOT_FINISHED;
  }

  size_t const required =
      config->format_index == HBPROBE_UVC_PREVIEW_FORMAT_YUY2
          ? UVC_PREVIEW_BYTES
          : 4U;
  if (slot->capacity < required ||
      !hbprobe_uvc_preview_config_is_current(config)) {
    (void)xQueueSend(s_pump[UVC_PREVIEW_STREAM].free_slots, &slot, 0);
    return ESP_ERR_INVALID_STATE;
  }

  *frame = slot->buffer;
  *capacity = slot->capacity;
  if (config->format_index == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG &&
      config->max_frame_size < *capacity) {
    *capacity = config->max_frame_size;
  }
  return ESP_OK;
}

void hbprobe_uvc_preview_buffer_cancel(uint8_t *frame) {
  hbprobe_uvc_output_slot_t *slot = hbprobe_uvc_preview_slot_from_buffer(frame);
  if (slot != NULL) {
    slot->length = 0;
    (void)xQueueSend(s_pump[UVC_PREVIEW_STREAM].free_slots, &slot, 0);
  }
}

esp_err_t
hbprobe_uvc_preview_buffer_submit(const hbprobe_uvc_preview_config_t *config,
                                  uint8_t *frame, size_t frame_size) {
  hbprobe_uvc_output_slot_t *slot = hbprobe_uvc_preview_slot_from_buffer(frame);
  bool const format_size_valid =
      slot != NULL && config != NULL &&
      ((config->format_index == HBPROBE_UVC_PREVIEW_FORMAT_YUY2 &&
        frame_size == UVC_PREVIEW_BYTES) ||
       (config->format_index == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG &&
        frame_size >= 4U && frame_size <= slot->capacity));
  if (slot == NULL || !format_size_valid) {
    return ESP_ERR_INVALID_ARG;
  }
  if (s_usb_suspended || !tud_video_n_streaming(0, UVC_PREVIEW_STREAM) ||
      !hbprobe_uvc_preview_config_is_current(config)) {
    (void)xQueueSend(s_pump[UVC_PREVIEW_STREAM].free_slots, &slot, 0);
    return ESP_ERR_INVALID_STATE;
  }

  if (config->format_index == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG &&
      (frame[0] != 0xFFU || frame[1] != 0xD8U ||
       frame[frame_size - 2U] != 0xFFU || frame[frame_size - 1U] != 0xD9U)) {
    (void)xQueueSend(s_pump[UVC_PREVIEW_STREAM].free_slots, &slot, 0);
    return ESP_ERR_INVALID_RESPONSE;
  }

  esp_err_t const sync_ret = esp_cache_msync(
      slot->buffer, frame_size,
      ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  if (sync_ret != ESP_OK) {
    (void)xQueueSend(s_pump[UVC_PREVIEW_STREAM].free_slots, &slot, 0);
    return sync_ret;
  }
  slot->length = frame_size;
  slot->session_epoch = config->session_epoch;
  if (xQueueSend(s_pump[UVC_PREVIEW_STREAM].ready_slots, &slot, 0) != pdTRUE) {
    slot->length = 0;
    (void)xQueueSend(s_pump[UVC_PREVIEW_STREAM].free_slots, &slot, 0);
    return ESP_ERR_NOT_FINISHED;
  }
  return ESP_OK;
}

esp_err_t hbprobe_uvc_jpeg_encode_rgb565_quality(
    const uint8_t *source, size_t source_size, uint8_t *output,
    size_t output_capacity, uint8_t quality, size_t *output_size,
    uint32_t *encode_us) {
  if (source == NULL || source_size != UVC_RGB565_BYTES || output == NULL ||
      output_capacity == 0 || output_capacity > UINT32_MAX ||
      output_size == NULL || encode_us == NULL || s_mjpeg_encoder == NULL ||
      s_mjpeg_lock == NULL || quality == 0U || quality > 100U) {
    return ESP_ERR_INVALID_ARG;
  }
  *output_size = 0;
  *encode_us = 0;
  if (xSemaphoreTake(s_mjpeg_lock, pdMS_TO_TICKS(UVC_MJPEG_TIMEOUT_MS)) !=
      pdTRUE) {
    return ESP_ERR_TIMEOUT;
  }

  esp_err_t ret = ESP_OK;
  uint32_t jpeg_size = 0;
  const jpeg_encode_cfg_t jpeg_config = {
      .width = UVC_WIDTH,
      .height = UVC_HEIGHT,
      /* ESP32-P4 rev1.x IDF accepts YUV422 -> YUV420, but its enc_hb_tbl
       * entry is zero.  That produces a zero-width DMA2D block and no EOF,
       * so MJPEG capture must route RGB565 into the JPEG engine instead. */
      .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
      .sub_sample = JPEG_DOWN_SAMPLING_YUV420,
      .image_quality = quality,
      .pixel_reverse = false,
  };
  int64_t started_us = esp_timer_get_time();
  ret = jpeg_encoder_process(s_mjpeg_encoder, &jpeg_config, source,
                             UVC_RGB565_BYTES, output,
                             (uint32_t)output_capacity, &jpeg_size);
  *encode_us = (uint32_t)(esp_timer_get_time() - started_us);

  if (ret == ESP_OK &&
      (jpeg_size < 4U || jpeg_size > output_capacity || output[0] != 0xFFU ||
       output[1] != 0xD8U || output[jpeg_size - 2U] != 0xFFU ||
       output[jpeg_size - 1U] != 0xD9U)) {
    ret = ESP_ERR_INVALID_RESPONSE;
  }
  if (ret == ESP_OK) {
    *output_size = jpeg_size;
    s_mjpeg_count++;
    s_mjpeg_encode_total_us += *encode_us;
    if (*encode_us > s_mjpeg_encode_max_us) {
      s_mjpeg_encode_max_us = *encode_us;
    }
    if (jpeg_size > s_mjpeg_max_bytes) {
      s_mjpeg_max_bytes = jpeg_size;
    }
    if ((s_mjpeg_count % 25U) == 0U) {
      ESP_LOGI(TAG,
               "MJPEG stats frames=%" PRIu32 " jpeg_avg_us=%" PRIu64
               " jpeg_max_us=%" PRIu32 " max_bytes=%" PRIu32
               " failures=%" PRIu32,
               s_mjpeg_count, s_mjpeg_encode_total_us / s_mjpeg_count,
               s_mjpeg_encode_max_us, s_mjpeg_max_bytes, s_mjpeg_failures);
    }
  } else {
    s_mjpeg_failures++;
    ESP_LOGW(TAG,
             "MJPEG encode dropped: %s jpeg_us=%" PRIu32
             " capacity=%u failures=%" PRIu32,
             esp_err_to_name(ret), *encode_us, (unsigned)output_capacity,
             s_mjpeg_failures);
  }
  xSemaphoreGive(s_mjpeg_lock);
  return ret;
}

esp_err_t hbprobe_uvc_mjpeg_encode_rgb565(const uint8_t *source,
                                          size_t source_size, uint8_t *output,
                                          size_t output_capacity,
                                          size_t *output_size,
                                          uint32_t *encode_us) {
  return hbprobe_uvc_jpeg_encode_rgb565_quality(
      source, source_size, output, output_capacity, UVC_MJPEG_QUALITY,
      output_size, encode_us);
}

esp_err_t hbprobe_uvc_still_buffer_acquire(hbprobe_uvc_still_frame_t *frame) {
  if (frame == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  memset(frame, 0, sizeof(*frame));

  esp_err_t ret = ESP_ERR_NOT_FINISHED;
  portENTER_CRITICAL(&s_state_lock);
  if (s_usb_suspended || s_still_buffer == NULL) {
    ret = ESP_ERR_INVALID_STATE;
  } else if (s_still_requested && !s_still_buffer_owned) {
    s_still_buffer_owned = true;
    s_still_owner_generation = s_still_generation;
    s_still_owner_format_index = s_still_format_index;
    s_still_owner_expected_max_bytes = s_still_expected_max_bytes;
    frame->buffer = s_still_buffer;
    frame->capacity = s_still_buffer_capacity;
    if (s_still_owner_expected_max_bytes != 0 &&
        s_still_owner_expected_max_bytes < frame->capacity) {
      frame->capacity = s_still_owner_expected_max_bytes;
    }
    frame->format_index = s_still_owner_format_index;
    frame->frame_index = s_still_frame_index;
    frame->expected_max_bytes = s_still_owner_expected_max_bytes;
    frame->generation = s_still_owner_generation;
    ret = ESP_OK;
  }
  portEXIT_CRITICAL(&s_state_lock);
  return ret;
}

esp_err_t
hbprobe_uvc_still_buffer_submit(const hbprobe_uvc_still_frame_t *frame,
                                size_t frame_size) {
  if (frame == NULL || frame->buffer == NULL ||
      frame->buffer != s_still_buffer || frame_size == 0 ||
      frame_size > frame->capacity || frame_size > s_still_buffer_capacity ||
      s_still_ready_queue == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  if ((frame->format_index == HBPROBE_UVC_PREVIEW_FORMAT_YUY2 &&
       frame_size != UVC_STILL_BYTES) ||
      (frame->format_index == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG &&
       (frame_size < 4U || frame->buffer[0] != 0xFFU ||
        frame->buffer[1] != 0xD8U || frame->buffer[frame_size - 2U] != 0xFFU ||
        frame->buffer[frame_size - 1U] != 0xD9U)) ||
      (frame->format_index != HBPROBE_UVC_PREVIEW_FORMAT_YUY2 &&
       frame->format_index != HBPROBE_UVC_PREVIEW_FORMAT_MJPEG)) {
    hbprobe_uvc_still_buffer_cancel(frame->buffer);
    return ESP_ERR_INVALID_ARG;
  }

  bool owned;
  portENTER_CRITICAL(&s_state_lock);
  owned =
      s_still_buffer_owned && s_still_owner_generation == frame->generation &&
      s_still_owner_generation == s_still_generation &&
      s_still_owner_format_index == frame->format_index && s_still_requested;
  portEXIT_CRITICAL(&s_state_lock);
  if (!owned) {
    hbprobe_uvc_still_buffer_cancel(frame->buffer);
    return ESP_ERR_INVALID_STATE;
  }
  const hbprobe_uvc_still_ready_t ready = {
      .buffer = frame->buffer,
      .length = frame_size,
      .generation = frame->generation,
      .format_index = frame->format_index,
  };
  if (xQueueSend(s_still_ready_queue, &ready, 0) != pdTRUE) {
    hbprobe_uvc_still_buffer_cancel(frame->buffer);
    return ESP_ERR_NOT_FINISHED;
  }
  return ESP_OK;
}

static esp_err_t hbprobe_uvc_still_buffer_transfer(uint8_t *frame,
                                                   size_t frame_size,
                                                   uint32_t owner_generation,
                                                   uint8_t format_index) {
  if (frame == NULL || frame != s_still_buffer || frame_size == 0 ||
      frame_size > s_still_buffer_capacity ||
      (format_index != HBPROBE_UVC_PREVIEW_FORMAT_YUY2 &&
       format_index != HBPROBE_UVC_PREVIEW_FORMAT_MJPEG)) {
    return ESP_ERR_INVALID_ARG;
  }

  bool owner_is_current;
  portENTER_CRITICAL(&s_state_lock);
  owner_is_current = s_still_buffer_owned && s_still_requested &&
                     s_still_generation == owner_generation &&
                     s_still_owner_generation == owner_generation &&
                     s_still_owner_format_index == format_index;
  portEXIT_CRITICAL(&s_state_lock);
  if (!owner_is_current) {
    hbprobe_uvc_still_buffer_cancel(frame);
    return ESP_ERR_INVALID_STATE;
  }

  esp_err_t ret = esp_cache_msync(frame, frame_size,
                                  ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                                      ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  if (ret != ESP_OK) {
    hbprobe_uvc_still_buffer_cancel(frame);
    return ret;
  }

  int64_t const deadline_us = esp_timer_get_time() + 2000000;
  for (;;) {
    bool requested;
    bool owned;
    uint32_t epoch;
    portENTER_CRITICAL(&s_state_lock);
    requested = s_still_requested && s_still_generation == owner_generation;
    owned =
        s_still_buffer_owned && s_still_owner_generation == owner_generation;
    epoch = s_stream[UVC_PREVIEW_STREAM].session_epoch;
    portEXIT_CRITICAL(&s_state_lock);
    if (!requested || !owned || s_usb_suspended) {
      ret = ESP_ERR_INVALID_STATE;
      break;
    }

    ret = hbprobe_uvc_submit_frame(UVC_PREVIEW_STREAM, frame, frame_size, epoch,
                                   true);
    if (ret != ESP_ERR_NOT_FINISHED || esp_timer_get_time() >= deadline_us) {
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(1));
  }

  bool cancel_current_request = false;
  portENTER_CRITICAL(&s_state_lock);
  if (s_still_buffer_owned && s_still_owner_generation == owner_generation) {
    if (ret == ESP_OK && format_index == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG) {
      s_still_cache_valid = true;
      s_still_cache_size = frame_size;
      s_still_cache_format_index = format_index;
      s_still_cache_completed_us = esp_timer_get_time();
    } else if (ret != ESP_OK) {
      s_still_cache_valid = false;
    }
    s_still_buffer_owned = false;
    s_still_owner_generation = 0;
    s_still_owner_format_index = 0;
    s_still_owner_expected_max_bytes = 0;
    if (s_still_generation == owner_generation) {
      cancel_current_request = ret != ESP_OK && s_still_requested;
      s_still_requested = false;
    }
  }
  portEXIT_CRITICAL(&s_state_lock);
  if (cancel_current_request) {
    (void)tud_video_n_still_cancel(0, UVC_PREVIEW_STREAM);
  }
  return ret;
}

void hbprobe_uvc_still_buffer_cancel(uint8_t *frame) {
  bool cancel = false;
  portENTER_CRITICAL(&s_state_lock);
  if ((frame == NULL || frame == s_still_buffer) && s_still_buffer_owned) {
    uint32_t const owner_generation = s_still_owner_generation;
    s_still_buffer_owned = false;
    s_still_owner_generation = 0;
    s_still_owner_format_index = 0;
    s_still_owner_expected_max_bytes = 0;
    if (s_still_generation == owner_generation) {
      cancel = s_still_requested;
      s_still_requested = false;
    }
  }
  portEXIT_CRITICAL(&s_state_lock);
  if (cancel) {
    (void)tud_video_n_still_cancel(0, UVC_PREVIEW_STREAM);
  }
}

void hbprobe_uvc_still_capture_finished(uint32_t generation) {
  portENTER_CRITICAL(&s_state_lock);
  if (generation == s_still_generation) {
    s_requested_capture_route = s_live_capture_route;
  }
  portEXIT_CRITICAL(&s_state_lock);
  hbprobe_uvc_signal_activity();
}

void hbprobe_uvc_h264_source_discontinuity(void) {
  portENTER_CRITICAL(&s_state_lock);
  s_encoder_restart_requested = true;
  for (uint_fast8_t i = 0; i < UVC_STREAM_COUNT; ++i) {
    s_stream[i].session_epoch++;
  }
  portEXIT_CRITICAL(&s_state_lock);

  /* Wake USB pumps so queued frames from the failed source generation are
   * discarded.  Any buffer already owned by TinyUSB remains quarantined
   * until its completion/error callback closes that ownership interval. */
  hbprobe_uvc_signal_activity();
}

void tud_video_frame_xfer_complete_cb(uint_fast8_t ctl_idx,
                                      uint_fast8_t stm_idx) {
  if (ctl_idx != 0 || stm_idx >= UVC_STREAM_COUNT) {
    return;
  }
  hbprobe_uvc_finish_xfer(stm_idx, HBPROBE_UVC_XFER_COMPLETE, 0, 0);
}

void tud_video_frame_xfer_error_cb(uint_fast8_t ctl_idx, uint_fast8_t stm_idx,
                                   xfer_result_t result,
                                   uint32_t expected_bytes,
                                   uint32_t actual_bytes) {
  if (ctl_idx != 0 || stm_idx >= UVC_STREAM_COUNT) {
    return;
  }
  ESP_LOGE(TAG,
           "USB video xfer failed stream=%u result=%u expected=%" PRIu32
           " actual=%" PRIu32,
           (unsigned)stm_idx, (unsigned)result, expected_bytes, actual_bytes);
  hbprobe_uvc_finish_xfer(stm_idx, HBPROBE_UVC_XFER_FAILED, expected_bytes,
                          actual_bytes);
}

void tud_video_stream_reset_cb(uint_fast8_t ctl_idx, uint_fast8_t stm_idx) {
  if (ctl_idx != 0 || stm_idx >= UVC_STREAM_COUNT) {
    return;
  }
  portENTER_CRITICAL(&s_state_lock);
  s_stream[stm_idx].session_epoch++;
  if (stm_idx == UVC_H264_STREAM) {
    s_encoder_restart_requested = true;
  } else {
    s_still_generation++;
    s_still_requested = false;
    s_still_cache_valid = false;
    s_requested_capture_route = s_live_capture_route;
  }
  portEXIT_CRITICAL(&s_state_lock);
  hbprobe_uvc_finish_xfer(stm_idx, HBPROBE_UVC_XFER_RESET, 0, 0);
}

void tud_video_still_trigger_cb(
    uint_fast8_t ctl_idx, uint_fast8_t stm_idx, uint8_t trigger,
    video_still_probe_and_commit_control_t const *parameters) {
  if (ctl_idx != 0 || stm_idx != UVC_PREVIEW_STREAM || parameters == NULL) {
    return;
  }

  bool const format_valid =
      parameters->bFrameIndex == 1U &&
      (parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_YUY2 ||
       parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG);
  bool const size_valid =
      (parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_YUY2 &&
       parameters->dwMaxVideoFrameSize >= UVC_STILL_BYTES) ||
      (parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG &&
       parameters->dwMaxVideoFrameSize >= 4U &&
       parameters->dwMaxVideoFrameSize <= UVC_STILL_BYTES);
  bool const accepted = trigger == 1U && format_valid && size_valid;
  bool queue_cached = false;
  hbprobe_uvc_still_ready_t cached = {0};
  int64_t const now_us = esp_timer_get_time();
  uint32_t epoch;
  portENTER_CRITICAL(&s_state_lock);
  s_stream[UVC_PREVIEW_STREAM].session_epoch++;
  epoch = s_stream[UVC_PREVIEW_STREAM].session_epoch;
  s_still_generation++;
  s_still_requested = accepted;
  if (accepted) {
    s_still_format_index = parameters->bFormatIndex;
    s_still_frame_index = parameters->bFrameIndex;
    s_still_expected_max_bytes = parameters->dwMaxVideoFrameSize;
    bool const cache_hit =
        parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG &&
        s_still_cache_valid && !s_still_buffer_owned &&
        s_still_cache_format_index == parameters->bFormatIndex &&
        s_still_cache_size <= parameters->dwMaxVideoFrameSize &&
        now_us >= s_still_cache_completed_us &&
        now_us - s_still_cache_completed_us <= UVC_STILL_DUPLICATE_CACHE_US;
    if (cache_hit) {
      s_still_buffer_owned = true;
      s_still_owner_generation = s_still_generation;
      s_still_owner_format_index = s_still_format_index;
      s_still_owner_expected_max_bytes = s_still_expected_max_bytes;
      cached.buffer = s_still_buffer;
      cached.length = s_still_cache_size;
      cached.generation = s_still_generation;
      cached.format_index = s_still_format_index;
      queue_cached = true;
      s_requested_capture_route = s_live_capture_route;
    } else {
      s_still_cache_valid = false;
      s_requested_capture_route =
          parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG
              ? HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10
              : HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
    }
  } else {
    s_requested_capture_route = s_live_capture_route;
  }
  portEXIT_CRITICAL(&s_state_lock);

  ESP_LOGI(TAG,
           "still trigger=%u epoch=%" PRIu32
           " fmt=%u frame=%u compression=%u frame_bytes=%" PRIu32
           " payload=%" PRIu32,
           trigger, epoch, parameters->bFormatIndex, parameters->bFrameIndex,
           parameters->bCompressionIndex, parameters->dwMaxVideoFrameSize,
           parameters->dwMaxPayloadTransferSize);
  if (queue_cached) {
    if (s_still_ready_queue == NULL ||
        xQueueSend(s_still_ready_queue, &cached, 0) != pdTRUE) {
      hbprobe_uvc_still_buffer_cancel(cached.buffer);
      ESP_LOGW(TAG, "duplicate Still cache queue busy; canceled generation");
    } else {
      ESP_LOGI(TAG,
               "duplicate Windows Still trigger reuses cached HDR JPEG (%u "
               "bytes)",
               (unsigned)cached.length);
    }
  }
  if (trigger == 1U && !accepted) {
    ESP_LOGE(TAG,
             "reject still trigger: unsupported fmt/frame/max bytes "
             "(%u/%u/%" PRIu32 ")",
             parameters->bFormatIndex, parameters->bFrameIndex,
             parameters->dwMaxVideoFrameSize);
    (void)tud_video_n_still_cancel(0, UVC_PREVIEW_STREAM);
  }
  hbprobe_uvc_signal_activity();
}

int tud_video_commit_cb(uint_fast8_t ctl_idx, uint_fast8_t stm_idx,
                        video_probe_and_commit_control_t const *parameters) {
  if (parameters == NULL || ctl_idx != 0 || stm_idx >= UVC_STREAM_COUNT ||
      parameters->bFrameIndex != 1) {
    return VIDEO_ERROR_OUT_OF_RANGE;
  }

  uint32_t expected_interval;
  if (stm_idx == UVC_H264_STREAM) {
    if (parameters->bFormatIndex != 1U) {
      return VIDEO_ERROR_OUT_OF_RANGE;
    }
    expected_interval = UVC_H264_INTERVAL_100NS;
  } else if (parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_YUY2) {
    expected_interval = tud_speed_get() == TUSB_SPEED_HIGH
                            ? UVC_PREVIEW_INTERVAL_100NS
                            : 10000000U;
    if (parameters->dwMaxVideoFrameSize < UVC_PREVIEW_BYTES) {
      return VIDEO_ERROR_OUT_OF_RANGE;
    }
  } else if (parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG &&
             tud_speed_get() == TUSB_SPEED_HIGH) {
    expected_interval = UVC_MJPEG_INTERVAL_100NS;
    if (parameters->dwMaxVideoFrameSize < 4U ||
        parameters->dwMaxVideoFrameSize > UVC_PREVIEW_OUTPUT_CAPACITY) {
      return VIDEO_ERROR_OUT_OF_RANGE;
    }
  } else {
    return VIDEO_ERROR_OUT_OF_RANGE;
  }
  if (parameters->dwFrameInterval != expected_interval) {
    return VIDEO_ERROR_OUT_OF_RANGE;
  }
  hbprobe_uvc_capture_route_t const requested_route =
      stm_idx == UVC_PREVIEW_STREAM &&
              parameters->bFormatIndex == HBPROBE_UVC_PREVIEW_FORMAT_MJPEG
          ? HBPROBE_UVC_CAPTURE_ROUTE_RGB565
          : HBPROBE_UVC_CAPTURE_ROUTE_YUV420;

  bool changed;
  uint32_t epoch;
  uint32_t commit_count;
  portENTER_CRITICAL(&s_state_lock);
  hbprobe_uvc_stream_state_t *stream = &s_stream[stm_idx];
  changed = hbprobe_uvc_commit_changed(stream, parameters);
  memcpy(&stream->committed, parameters, sizeof(stream->committed));
  stream->committed_valid = true;
  stream->commit_count++;
  stream->session_epoch++;
  epoch = stream->session_epoch;
  commit_count = stream->commit_count;
  if (stm_idx == UVC_H264_STREAM) {
    s_encoder_restart_requested = true;
  }
  s_live_capture_route = requested_route;
  if (!s_still_requested) {
    s_requested_capture_route = requested_route;
  }
  s_usb_suspended = false;
  portEXIT_CRITICAL(&s_state_lock);

  ESP_LOGI(TAG,
           "host commit ctl=%u stream=%u epoch=%" PRIu32 " count=%" PRIu32
           " changed=%u fmt=%u frame=%u interval=%" PRIu32
           " frame_bytes=%" PRIu32 " payload=%" PRIu32,
           (unsigned)ctl_idx, (unsigned)stm_idx, epoch, commit_count,
           changed ? 1U : 0U, parameters->bFormatIndex, parameters->bFrameIndex,
           parameters->dwFrameInterval, parameters->dwMaxVideoFrameSize,
           parameters->dwMaxPayloadTransferSize);
  hbprobe_uvc_signal_activity();
  return VIDEO_ERROR_NONE;
}

void hbprobe_uvc_h264_usb_event(hbprobe_uvc_usb_event_t event) {
  switch (event) {
  case HBPROBE_UVC_USB_DETACHED:
    portENTER_CRITICAL(&s_state_lock);
    s_usb_suspended = false;
    s_encoder_restart_requested = true;
    s_still_generation++;
    s_still_requested = false;
    s_still_cache_valid = false;
    s_live_capture_route = HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
    s_requested_capture_route = HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
    for (uint_fast8_t i = 0; i < UVC_STREAM_COUNT; ++i) {
      s_stream[i].session_epoch++;
      s_stream[i].committed_valid = false;
    }
    portEXIT_CRITICAL(&s_state_lock);
    for (uint_fast8_t i = 0; i < UVC_STREAM_COUNT; ++i) {
      hbprobe_uvc_finish_xfer(i, HBPROBE_UVC_XFER_RESET, 0, 0);
    }
    break;
  case HBPROBE_UVC_USB_SUSPENDED:
    portENTER_CRITICAL(&s_state_lock);
    s_usb_suspended = true;
    s_encoder_restart_requested = true;
    s_still_generation++;
    s_still_requested = false;
    s_still_cache_valid = false;
    s_live_capture_route = HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
    s_requested_capture_route = HBPROBE_UVC_CAPTURE_ROUTE_YUV420;
    for (uint_fast8_t i = 0; i < UVC_STREAM_COUNT; ++i) {
      s_stream[i].session_epoch++;
    }
    portEXIT_CRITICAL(&s_state_lock);
    hbprobe_uvc_signal_activity();
    break;
  case HBPROBE_UVC_USB_RESUMED:
    portENTER_CRITICAL(&s_state_lock);
    s_usb_suspended = false;
    s_encoder_restart_requested = true;
    portEXIT_CRITICAL(&s_state_lock);
    hbprobe_uvc_signal_activity();
    break;
  default:
    break;
  }
}
