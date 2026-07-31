#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "hbprobe_csi_capture_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

void hbprobe_csi_capture_default_config(hbprobe_csi_capture_config_t *config);
esp_err_t hbprobe_csi_capture_start(const hbprobe_csi_capture_config_t *config);
esp_err_t hbprobe_csi_capture_request_stop(void);
esp_err_t hbprobe_csi_capture_discard(void);
void hbprobe_csi_capture_get_status(hbprobe_csi_capture_status_t *status);
esp_err_t hbprobe_csi_capture_get_manifest(hbprobe_csi_capture_manifest_t *manifest);
/* Returned data remains valid until hbprobe_csi_capture_discard(). */
esp_err_t hbprobe_csi_capture_get_chunk(uint32_t frame_offset, uint32_t max_frames,
                                        hbprobe_csi_capture_chunk_t *chunk,
                                        const uint8_t **data);

#ifdef __cplusplus
}
#endif
