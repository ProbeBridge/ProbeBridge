#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "hbprobe_dsi_fpga_safety.h"
#include "hbprobe_usb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HBPROBE_DSI_PAYLOAD_DATA_TYPE 0x0eU

void hbprobe_dsi_payload_default_config(hbprobe_dsi_tx_config_t *config);
uint32_t hbprobe_dsi_payload_actual_pclk_hz(
    const hbprobe_dsi_tx_config_t *config);
size_t hbprobe_dsi_payload_frame_bytes(
    const hbprobe_dsi_tx_config_t *config);
esp_err_t hbprobe_dsi_payload_validate(const hbprobe_dsi_tx_config_t *config);
esp_err_t hbprobe_dsi_payload_fill(void *frame_buffer,
                                   size_t frame_buffer_size,
                                   const hbprobe_dsi_tx_config_t *config);
esp_err_t hbprobe_dsi_payload_fpga_configure(
    const hbprobe_dsi_tx_config_t *config);
esp_err_t hbprobe_dsi_payload_stats_clear(void);
esp_err_t hbprobe_dsi_payload_stats_snapshot(hbprobe_dsi_tx_stats_t *stats,
                                             uint8_t fpga_version);
esp_err_t hbprobe_dsi_payload_wait_active(uint32_t timeout_ms,
                                         hbprobe_dsi_tx_stats_t *stats,
                                         uint8_t fpga_version);

#ifdef __cplusplus
}
#endif
