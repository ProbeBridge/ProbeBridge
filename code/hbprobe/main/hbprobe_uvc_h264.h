#pragma once

#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

/* VideoStreaming collection order in usb_descriptors.c.  CSI producers and
 * the UVC transport must share these indices; swapping them makes H.264-only
 * capture wait for the Preview pin to have been committed first. */
#define HBPROBE_UVC_H264_STREAM_INDEX 0U
#define HBPROBE_UVC_PREVIEW_STREAM_INDEX 1U

#define HBPROBE_UVC_PREVIEW_FORMAT_YUY2 1U
#define HBPROBE_UVC_PREVIEW_FORMAT_MJPEG 2U
#define HBPROBE_UVC_STILL_JPEG_QUALITY 94U

typedef enum {
  HBPROBE_UVC_CAPTURE_ROUTE_YUV420 = 0,
  HBPROBE_UVC_CAPTURE_ROUTE_RGB565,
  HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10,
} hbprobe_uvc_capture_route_t;

typedef struct {
  uint8_t format_index;
  uint8_t frame_index;
  uint32_t interval_100ns;
  uint32_t max_frame_size;
  uint32_t session_epoch;
} hbprobe_uvc_preview_config_t;

typedef struct {
  uint8_t *buffer;
  size_t capacity;
  uint8_t format_index;
  uint8_t frame_index;
  uint32_t expected_max_bytes;
  uint32_t generation;
} hbprobe_uvc_still_frame_t;

typedef enum {
  HBPROBE_UVC_USB_DETACHED = 0,
  HBPROBE_UVC_USB_SUSPENDED,
  HBPROBE_UVC_USB_RESUMED,
} hbprobe_uvc_usb_event_t;

esp_err_t hbprobe_uvc_h264_start(void);
esp_err_t hbprobe_uvc_h264_submit_yuv420(uint8_t *frame, size_t frame_size);
/* Repeat the most recent IDR access unit while a one-shot RAW Still route
 * temporarily owns CSI.  This keeps Windows' concurrently opened H.264 pin
 * alive without running the encoder against unavailable YUV input. */
esp_err_t hbprobe_uvc_h264_keepalive_submit(void);
hbprobe_uvc_capture_route_t hbprobe_uvc_capture_route_snapshot(void);
esp_err_t
hbprobe_uvc_preview_config_snapshot(hbprobe_uvc_preview_config_t *config);
esp_err_t
hbprobe_uvc_preview_buffer_acquire(const hbprobe_uvc_preview_config_t *config,
                                   uint8_t **frame, size_t *capacity);
esp_err_t
hbprobe_uvc_preview_buffer_submit(const hbprobe_uvc_preview_config_t *config,
                                  uint8_t *frame, size_t frame_size);
void hbprobe_uvc_preview_buffer_cancel(uint8_t *frame);
esp_err_t hbprobe_uvc_mjpeg_encode_rgb565(const uint8_t *source,
                                          size_t source_size, uint8_t *output,
                                          size_t output_capacity,
                                          size_t *output_size,
                                          uint32_t *encode_us);
esp_err_t hbprobe_uvc_jpeg_encode_rgb565_quality(
    const uint8_t *source, size_t source_size, uint8_t *output,
    size_t output_capacity, uint8_t quality, size_t *output_size,
    uint32_t *encode_us);
esp_err_t hbprobe_uvc_still_buffer_acquire(hbprobe_uvc_still_frame_t *frame);
esp_err_t
hbprobe_uvc_still_buffer_submit(const hbprobe_uvc_still_frame_t *frame,
                                size_t frame_size);
void hbprobe_uvc_still_buffer_cancel(uint8_t *frame);
/* Restore the last live Preview/H.264 route as soon as an HDR producer has
 * queued or canceled this generation.  USB may continue transferring the
 * independent Still buffer while CSI is rebuilt for live video. */
void hbprobe_uvc_still_capture_finished(uint32_t generation);
void hbprobe_uvc_h264_source_discontinuity(void);
void hbprobe_uvc_h264_usb_event(hbprobe_uvc_usb_event_t event);
