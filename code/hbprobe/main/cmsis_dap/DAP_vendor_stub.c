#include <stdint.h>

#include "DAP.h"

uint32_t DAP_ProcessVendorCommand(const uint8_t *request, uint8_t *response)
{
    *response = *request;
    return (1U << 16) | 1U;
}
