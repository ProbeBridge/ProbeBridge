#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "tusb.h"

#ifdef __cplusplus
extern "C" {
#endif

void hbprobe_dsi_tx_init(void);
void hbprobe_dsi_tx_request_stop(void);
bool hbprobe_dsi_tx_blocks_fpga_spi_control(void);
bool hbprobe_dsi_tx_blocks_fpga_mutation(void);
bool hbprobe_dsi_tx_control_xfer_cb(
    uint8_t rhport, uint8_t stage,
    tusb_control_request_t const *request);

#ifdef __cplusplus
}
#endif
