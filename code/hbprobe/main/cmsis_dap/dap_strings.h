#pragma once

#include <stdint.h>
#include <string.h>

#include "cmsis_compiler.h"
#include "info.h"

#define MAX_DAP_STR_LEN 60

static uint8_t return_dap_string(char *dst, const char *src)
{
    uint8_t length = (uint8_t)strlen(src) + 1U;
    if (length > MAX_DAP_STR_LEN) {
        length = MAX_DAP_STR_LEN;
    }
    memcpy(dst, src, length);
    dst[MAX_DAP_STR_LEN - 1] = 0;
    return length;
}

__STATIC_INLINE uint8_t DAP_GetVendorString(char *str)
{
    return return_dap_string(str, "Arm");
}

__STATIC_INLINE uint8_t DAP_GetProductString(char *str)
{
    return return_dap_string(str, "DAPLink CMSIS-DAP");
}

__STATIC_INLINE uint8_t DAP_GetSerNumString(char *str)
{
    return return_dap_string(str, info_get_unique_id());
}

__STATIC_INLINE uint8_t DAP_GetTargetDeviceVendorString(char *str)
{
    return return_dap_string(str, "STMicroelectronics");
}

__STATIC_INLINE uint8_t DAP_GetTargetDeviceNameString(char *str)
{
    return return_dap_string(str, "STM32H750");
}

__STATIC_INLINE uint8_t DAP_GetTargetBoardVendorString(char *str)
{
    return return_dap_string(str, "HBProbe");
}

__STATIC_INLINE uint8_t DAP_GetTargetBoardNameString(char *str)
{
    return return_dap_string(str, "h750tb");
}

__STATIC_INLINE uint8_t DAP_GetProductFirmwareVersionString(char *str)
{
    return return_dap_string(str, info_get_version());
}
