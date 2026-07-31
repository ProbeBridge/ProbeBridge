#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "hbprobe_usb.h"
#include "tusb.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t hbprobe_la_init(void);
bool hbprobe_la_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *request);
void hbprobe_la_set_usb_open(bool open);
void hbprobe_la_usb_reset(void);
bool hbprobe_la_usb_in_complete(uint8_t ep_addr, uint32_t xferred_bytes);
bool hbprobe_la_usb_out_complete(uint8_t ep_addr, uint32_t xferred_bytes);

#ifdef __cplusplus
}
#endif
