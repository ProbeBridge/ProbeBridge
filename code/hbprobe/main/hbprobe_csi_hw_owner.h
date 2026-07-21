#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HBPROBE_CSI_HW_OWNER_NONE = 0,
    HBPROBE_CSI_HW_OWNER_SMOKE = 1,
    HBPROBE_CSI_HW_OWNER_CAPTURE = 2,
    HBPROBE_CSI_HW_OWNER_DSI_TX = 3,
    HBPROBE_CSI_HW_OWNER_GOWIN_PROGRAM = 4,
    HBPROBE_CSI_HW_OWNER_OV2710_DIAG = 5,
} hbprobe_csi_hw_owner_t;

bool hbprobe_csi_hw_owner_try_acquire(hbprobe_csi_hw_owner_t owner);
void hbprobe_csi_hw_owner_release(hbprobe_csi_hw_owner_t owner);
hbprobe_csi_hw_owner_t hbprobe_csi_hw_owner_get(void);

#ifdef __cplusplus
}
#endif
