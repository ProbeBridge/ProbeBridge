#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hbprobe_csi_capture_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HBPROBE_CSI_CAPTURE_CONTROL_CONFIG_MAGIC 0x43433345U
#define HBPROBE_CSI_CAPTURE_CONTROL_VERSION 1U

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t sample_rate_hz;
    hbprobe_csi_capture_config_t capture;
} hbprobe_csi_capture_control_config_t;

#if defined(__cplusplus)
static_assert(sizeof(hbprobe_csi_capture_control_config_t) == 100,
              "CSI capture control config ABI changed");
#else
_Static_assert(sizeof(hbprobe_csi_capture_control_config_t) == 100,
               "CSI capture control config ABI changed");
_Static_assert(offsetof(hbprobe_csi_capture_control_config_t, capture) == 12,
               "CSI capture control payload offset changed");
#endif

#ifdef __cplusplus
}
#endif
