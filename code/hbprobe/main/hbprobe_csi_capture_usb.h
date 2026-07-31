#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_attr.h"
#include "tusb.h"

#ifdef __cplusplus
extern "C" {
#endif

bool hbprobe_csi_capture_usb_control_xfer_cb(
    uint8_t rhport, uint8_t stage,
    tusb_control_request_t const *request);
bool hbprobe_csi_capture_usb_in_complete(uint8_t ep_addr,
                                         uint32_t xferred_bytes);
bool hbprobe_csi_capture_usb_stream_active(void);
void hbprobe_csi_capture_usb_reset(void);

#ifdef __cplusplus
}
#endif
