#pragma once

#include <stdbool.h>
#include <stdint.h>

#define HBPROBE_DSI_FPGA_ID                  0xd5U
#define HBPROBE_DSI_FPGA_SMOKE_VERSION       0x22U
#define HBPROBE_DSI_FPGA_PAYLOAD_VERSION     0x23U
#define HBPROBE_DSI_FPGA_RAW_FMAX_VERSION    0x24U
#define HBPROBE_DSI_FPGA_CRC16_FMAX_VERSION  0x25U
#define HBPROBE_DSI_FPGA_CLOCK_DELAY_VERSION 0x26U
#define HBPROBE_DSI_FPGA_SESSION_RESET_VERSION 0x27U
#define HBPROBE_DSI_FPGA_PHASE_CALIB_VERSION 0x28U
#define HBPROBE_DSI_FPGA_VERSION_MAX         HBPROBE_DSI_FPGA_PHASE_CALIB_VERSION
#define HBPROBE_DSI_FPGA_STATUS_ALIVE        0x01U
#define HBPROBE_DSI_FPGA_STATUS_HS_ACTIVE    0x08U
#define HBPROBE_DSI_FPGA_TERM_RELEASE_HELD   0x04U

static inline bool hbprobe_dsi_fpga_image_recognized(uint8_t id,
                                                      uint8_t version)
{
    return id == HBPROBE_DSI_FPGA_ID &&
           (version == HBPROBE_DSI_FPGA_SMOKE_VERSION ||
            version == HBPROBE_DSI_FPGA_PAYLOAD_VERSION ||
            version == HBPROBE_DSI_FPGA_RAW_FMAX_VERSION ||
            version == HBPROBE_DSI_FPGA_CRC16_FMAX_VERSION ||
            version == HBPROBE_DSI_FPGA_CLOCK_DELAY_VERSION ||
            version == HBPROBE_DSI_FPGA_SESSION_RESET_VERSION ||
            version == HBPROBE_DSI_FPGA_PHASE_CALIB_VERSION);
}

static inline bool hbprobe_dsi_fpga_startup_release_required(
    uint8_t id, uint8_t version, uint8_t status, uint8_t term)
{
    return hbprobe_dsi_fpga_image_recognized(id, version) &&
           (status & HBPROBE_DSI_FPGA_STATUS_ALIVE) != 0U &&
           ((status & HBPROBE_DSI_FPGA_STATUS_HS_ACTIVE) != 0U ||
            term != HBPROBE_DSI_FPGA_TERM_RELEASE_HELD);
}
