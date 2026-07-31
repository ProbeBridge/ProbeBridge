#pragma once

#include <stdbool.h>

#include "esp_attr.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HBPROBE_USB_STREAM_OWNER_NONE = 0,
    HBPROBE_USB_STREAM_OWNER_SOURCE = 1,
    HBPROBE_USB_STREAM_OWNER_LA_PRLE = 2,
    HBPROBE_USB_STREAM_OWNER_CSI_E3 = 3,
} hbprobe_usb_stream_owner_t;

bool hbprobe_usb_stream_owner_try_acquire(hbprobe_usb_stream_owner_t owner);
void hbprobe_usb_stream_owner_release(hbprobe_usb_stream_owner_t owner);
hbprobe_usb_stream_owner_t hbprobe_usb_stream_owner_get(void);

#ifdef __cplusplus
}
#endif
