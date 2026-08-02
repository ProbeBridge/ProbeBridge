#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t hbprobe_ov2710_csi_test_start(void);
esp_err_t hbprobe_ov2710_uvc_start(void);

#ifdef __cplusplus
}
#endif
