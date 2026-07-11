#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hbprobe_usb.h"
#include "tusb.h"

#ifdef __cplusplus
extern "C" {
#endif

bool hbprobe_csi_rx_smoke_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                          tusb_control_request_t const *request);

#ifdef __cplusplus
}
#endif
