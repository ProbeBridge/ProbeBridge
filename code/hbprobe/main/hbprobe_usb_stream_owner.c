#include "hbprobe_usb_stream_owner.h"

#include "freertos/FreeRTOS.h"

static portMUX_TYPE s_owner_lock = portMUX_INITIALIZER_UNLOCKED;
static hbprobe_usb_stream_owner_t s_owner = HBPROBE_USB_STREAM_OWNER_NONE;

bool hbprobe_usb_stream_owner_try_acquire(hbprobe_usb_stream_owner_t owner)
{
    if (owner == HBPROBE_USB_STREAM_OWNER_NONE) {
        return false;
    }
    portENTER_CRITICAL(&s_owner_lock);
    const bool acquired = s_owner == HBPROBE_USB_STREAM_OWNER_NONE ||
                          s_owner == owner;
    if (acquired) {
        s_owner = owner;
    }
    portEXIT_CRITICAL(&s_owner_lock);
    return acquired;
}

void IRAM_ATTR hbprobe_usb_stream_owner_release(
    hbprobe_usb_stream_owner_t owner)
{
    portENTER_CRITICAL_SAFE(&s_owner_lock);
    if (s_owner == owner) {
        s_owner = HBPROBE_USB_STREAM_OWNER_NONE;
    }
    portEXIT_CRITICAL_SAFE(&s_owner_lock);
}

hbprobe_usb_stream_owner_t IRAM_ATTR hbprobe_usb_stream_owner_get(void)
{
    portENTER_CRITICAL_SAFE(&s_owner_lock);
    const hbprobe_usb_stream_owner_t owner = s_owner;
    portEXIT_CRITICAL_SAFE(&s_owner_lock);
    return owner;
}
