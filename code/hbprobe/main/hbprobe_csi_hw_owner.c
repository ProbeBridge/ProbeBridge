#include "hbprobe_csi_hw_owner.h"

#include "freertos/FreeRTOS.h"

static portMUX_TYPE s_owner_lock = portMUX_INITIALIZER_UNLOCKED;
static hbprobe_csi_hw_owner_t s_owner = HBPROBE_CSI_HW_OWNER_NONE;

bool hbprobe_csi_hw_owner_try_acquire(hbprobe_csi_hw_owner_t owner)
{
    if (owner == HBPROBE_CSI_HW_OWNER_NONE) {
        return false;
    }
    portENTER_CRITICAL(&s_owner_lock);
    const bool acquired = s_owner == HBPROBE_CSI_HW_OWNER_NONE;
    if (acquired) {
        s_owner = owner;
    }
    portEXIT_CRITICAL(&s_owner_lock);
    return acquired;
}

void hbprobe_csi_hw_owner_release(hbprobe_csi_hw_owner_t owner)
{
    portENTER_CRITICAL(&s_owner_lock);
    if (s_owner == owner) {
        s_owner = HBPROBE_CSI_HW_OWNER_NONE;
    }
    portEXIT_CRITICAL(&s_owner_lock);
}

hbprobe_csi_hw_owner_t hbprobe_csi_hw_owner_get(void)
{
    portENTER_CRITICAL(&s_owner_lock);
    const hbprobe_csi_hw_owner_t owner = s_owner;
    portEXIT_CRITICAL(&s_owner_lock);
    return owner;
}
