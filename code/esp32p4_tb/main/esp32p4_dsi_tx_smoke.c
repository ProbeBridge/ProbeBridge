/*
 * SPDX-License-Identifier: CC0-1.0
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/mipi_dsi_brg_ll.h"
#include "hal/mipi_dsi_host_ll.h"

#include "esp32p4_dsi_fpga_spi.h"
#include "esp32p4_dsi_tx_smoke.h"

#define DSI_SMOKE_PAD_LDO_CHANNEL   4
#define DSI_SMOKE_PAD_LDO_MV        3300
#define DSI_SMOKE_LDO_CHANNEL       3
#define DSI_SMOKE_LDO_VOLTAGE_MV    2500
#define DSI_SMOKE_DATA_LANES        2
#define DSI_SMOKE_LANE_RATE_MBPS    80.0f
#define DSI_SMOKE_DPI_CLOCK_MHZ     4.0f
#define DSI_SMOKE_H_ACTIVE          64
#define DSI_SMOKE_H_SYNC            4
#define DSI_SMOKE_H_BACK_PORCH      8
#define DSI_SMOKE_H_FRONT_PORCH     8
#define DSI_SMOKE_V_ACTIVE          16
#define DSI_SMOKE_V_SYNC            1
#define DSI_SMOKE_V_BACK_PORCH      1
#define DSI_SMOKE_V_FRONT_PORCH     1
#define DSI_SMOKE_TRACE_WORDS       512U
#define DSI_SMOKE_TRACE_BURST_BYTES 56U
#define DSI_SMOKE_FPGA_ID            0xd5U
#define DSI_SMOKE_FPGA_VERSION       0x22U
#define DSI_SMOKE_FPGA_REG_CONTROL   0x02U
#define DSI_SMOKE_FPGA_REG_STATUS    0x03U
#define DSI_SMOKE_FPGA_REG_LP        0x05U
#define DSI_SMOKE_FPGA_REG_BYTE_COUNT 0x08U
#define DSI_SMOKE_FPGA_REG_HS_ENTRY   0x10U
#define DSI_SMOKE_FPGA_REG_B8_LANE0   0x12U
#define DSI_SMOKE_FPGA_REG_B8_LANE1   0x14U
#define DSI_SMOKE_FPGA_REG_TERM      0x28U
#define DSI_SMOKE_FPGA_CONTROL_ARM   0x01U
#define DSI_SMOKE_FPGA_CONTROL_CLEAR 0x02U
#define DSI_SMOKE_FPGA_CONTROL_FORCE 0x04U
#define DSI_SMOKE_FPGA_CONTROL_RELEASE_HOLD 0x10U
#define DSI_SMOKE_FPGA_STATUS_HS_ACTIVE     0x08U
#define DSI_SMOKE_FPGA_STATUS_BYTECLK_SEEN  0x02U
#define DSI_SMOKE_FPGA_STATUS_CAPTURE_ACTIVE 0x10U
#define DSI_SMOKE_FPGA_STATUS_CAPTURE_DONE   0x20U
#define DSI_SMOKE_FPGA_STATUS_READ_SAFE      0x80U
#define DSI_SMOKE_FPGA_TRACE_STATE_MASK      \
    (DSI_SMOKE_FPGA_STATUS_READ_SAFE | DSI_SMOKE_FPGA_STATUS_CAPTURE_DONE | \
     DSI_SMOKE_FPGA_STATUS_CAPTURE_ACTIVE)
#define DSI_SMOKE_FPGA_TRACE_STATE_READY     \
    (DSI_SMOKE_FPGA_STATUS_READ_SAFE | DSI_SMOKE_FPGA_STATUS_CAPTURE_DONE)
#define DSI_SMOKE_FPGA_LP_IDLE               0x3fU
#define DSI_SMOKE_FPGA_TERM_ACTIVE           0x03U
#define DSI_SMOKE_FPGA_TERM_RELEASE_HELD    0x04U
#define DSI_SMOKE_FPGA_CAPTURE_TIMEOUT_MS    50U

static esp_ldo_channel_handle_t s_pad_ldo;
static esp_ldo_channel_handle_t s_dsi_ldo;
static esp_lcd_dsi_bus_handle_t s_dsi_bus;
static esp_lcd_panel_handle_t s_dsi_panel;
static esp_err_t s_last_error;

static esp_err_t dsi_smoke_fpga_prepare_for_start(void);
static esp_err_t dsi_smoke_fpga_release_and_hold_termination(void);

static void dsi_smoke_dump_registers(void)
{
    if (s_dsi_bus == NULL) {
        printf("status running=0 last_error=0x%08" PRIx32 "\n",
               (uint32_t)s_last_error);
        return;
    }

    dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
    dsi_brg_dev_t *bridge = MIPI_DSI_LL_GET_BRG(0);
    const uint32_t int_st0 = host->int_st0.val;
    const uint32_t int_st1 = host->int_st1.val;

    printf("status running=1 lanes=%d lane_mbps=80 dpi_mhz=4 "
           "dpi_format=rgb565 pattern=vertical_ber "
           "expected_vpg_dt=0x3e expected_vpg_wc=192 "
           "last_error=0x%08" PRIx32 "\n",
           DSI_SMOKE_DATA_LANES, (uint32_t)s_last_error);
    printf("dsi_host version=0x%08" PRIx32
           " pwr_up=0x%08" PRIx32
           " mode_cfg=0x%08" PRIx32
           " vid_mode_cfg=0x%08" PRIx32
           " dpi_color=0x%08" PRIx32
           " vid_pkt_size=0x%08" PRIx32 "\n",
           host->version.val,
           host->pwr_up.val,
           host->mode_cfg.val,
           host->vid_mode_cfg.val,
           host->dpi_color_coding.val,
           host->vid_pkt_size.val);
    printf("dsi_active vid_mode=0x%08" PRIx32
           " pkt_size=0x%08" PRIx32
           " hsa=0x%08" PRIx32
           " hbp=0x%08" PRIx32
           " hline=0x%08" PRIx32
           " vsa=0x%08" PRIx32
           " vbp=0x%08" PRIx32
           " vfp=0x%08" PRIx32
           " vactive=0x%08" PRIx32 "\n",
           host->vid_mode_cfg_act.val,
           host->vid_pkt_size_act.val,
           host->vid_hsa_time_act.val,
           host->vid_hbp_time_act.val,
           host->vid_hline_time_act.val,
           host->vid_vsa_lines_act.val,
           host->vid_vbp_lines_act.val,
           host->vid_vfp_lines_act.val,
           host->vid_vactive_lines_act.val);
    printf("dsi_phy clkmgr=0x%08" PRIx32
           " txesc_div=%u"
           " lpclk_ctrl=0x%08" PRIx32
           " phy_rstz=0x%08" PRIx32
           " phy_if_cfg=0x%08" PRIx32
           " phy_status=0x%08" PRIx32
           " lock=%u clk_stop=%u d0_stop=%u d1_stop=%u\n",
           host->clkmgr_cfg.val,
           host->clkmgr_cfg.tx_esc_clk_division,
           host->lpclk_ctrl.val,
           host->phy_rstz.val,
           host->phy_if_cfg.val,
           host->phy_status.val,
           host->phy_status.phy_lock,
           host->phy_status.phy_stopstateclklane,
           host->phy_status.phy_stopstate0lane,
           host->phy_status.phy_stopstate1lane);
    printf("dsi_status cmd_pkt=0x%08" PRIx32
           " vid_pkt=0x%08" PRIx32
           " int_st0=0x%08" PRIx32
           " int_st1=0x%08" PRIx32
           " hs_tx_timeout=%u dpi_write_error=%u dpi_underflow=%u\n",
           host->cmd_pkt_status.val,
           host->vid_pkt_status.val,
           int_st0,
           int_st1,
           (unsigned)((int_st1 >> 0) & 1U),
           (unsigned)((int_st1 >> 7) & 1U),
           (unsigned)((int_st1 >> 19) & 1U));
    printf("dsi_ack frame=%u frame_act=%u cmd=%u te=%u bta=%u vpg=%u\n",
           host->vid_mode_cfg.frame_bta_ack_en,
           host->vid_mode_cfg_act.frame_bta_ack_en_act,
           host->cmd_mode_cfg.ack_rqst_en,
           host->cmd_mode_cfg.tear_fx_en,
           host->pckhdl_cfg.bta_en,
           host->vid_mode_cfg.vpg_en);
    printf("dsi_bridge en=0x%08" PRIx32
           " fifo=0x%08" PRIx32
           " dpi_ctl=0x%08" PRIx32
           " v_cfg0=0x%08" PRIx32
           " v_cfg1=0x%08" PRIx32
           " h_cfg0=0x%08" PRIx32
           " h_cfg1=0x%08" PRIx32
           " int_raw=0x%08" PRIx32
           " int_st=0x%08" PRIx32 "\n",
           bridge->en.val,
           bridge->fifo_flow_status.val,
           bridge->dpi_lcd_ctl.val,
           bridge->dpi_v_cfg0.val,
           bridge->dpi_v_cfg1.val,
           bridge->dpi_h_cfg0.val,
           bridge->dpi_h_cfg1.val,
           bridge->int_raw.val,
           bridge->int_st.val);
}

static esp_err_t dsi_smoke_stop(void)
{
    const bool dsi_locally_active = s_dsi_bus != NULL || s_dsi_ldo != NULL;
    esp_err_t release_ret =
        dsi_smoke_fpga_release_and_hold_termination();
    if (release_ret != ESP_OK) {
        if (dsi_locally_active) {
            printf("error FPGA termination release failed; DSI remains powered: %s\n",
                   esp_err_to_name(release_ret));
            return release_ret;
        }
        printf("warning DSI is already off; FPGA release-hold recovery"
               " was not confirmed: %s\n", esp_err_to_name(release_ret));
    }

    if (s_dsi_bus != NULL) {
        dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
        dsi_brg_dev_t *bridge = MIPI_DSI_LL_GET_BRG(0);
        mipi_dsi_brg_ll_enable_dpi_output(bridge, false);
        mipi_dsi_brg_ll_update_dpi_config(bridge);
        mipi_dsi_host_ll_dpi_set_pattern_type(host, MIPI_DSI_PATTERN_NONE);
    }

    if (s_dsi_panel != NULL) {
        esp_err_t ret = esp_lcd_panel_del(s_dsi_panel);
        if (ret != ESP_OK) {
            printf("warning panel_del ret=0x%08" PRIx32 "\n", (uint32_t)ret);
            return ret;
        }
        s_dsi_panel = NULL;
    }
    if (s_dsi_bus != NULL) {
        esp_err_t ret = esp_lcd_del_dsi_bus(s_dsi_bus);
        if (ret != ESP_OK) {
            printf("warning bus_del ret=0x%08" PRIx32 "\n", (uint32_t)ret);
            return ret;
        }
        s_dsi_bus = NULL;
    }
    if (s_dsi_ldo != NULL) {
        esp_err_t ret = esp_ldo_release_channel(s_dsi_ldo);
        if (ret != ESP_OK) {
            printf("warning ldo_release ret=0x%08" PRIx32 "\n", (uint32_t)ret);
            return ret;
        }
        s_dsi_ldo = NULL;
    }
    return ESP_OK;
}

static bool dsi_smoke_fpga_trace_ready(uint8_t status)
{
    return (status & DSI_SMOKE_FPGA_TRACE_STATE_MASK) ==
           DSI_SMOKE_FPGA_TRACE_STATE_READY;
}

static esp_err_t dsi_smoke_fpga_read_u16(uint8_t address, uint16_t *value)
{
    uint8_t low = 0;
    uint8_t high = 0;
    esp_err_t ret = esp32p4_dsi_fpga_spi_read8(address, &low);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8((uint8_t)(address + 1U), &high);
    }
    if (ret == ESP_OK) {
        *value = (uint16_t)low | ((uint16_t)high << 8);
    }
    return ret;
}

static esp_err_t dsi_smoke_fpga_read_u24(uint8_t address, uint32_t *value)
{
    uint8_t bytes[3] = {0};
    esp_err_t ret = ESP_OK;
    for (size_t i = 0; i < sizeof(bytes) && ret == ESP_OK; i++) {
        ret = esp32p4_dsi_fpga_spi_read8((uint8_t)(address + i), &bytes[i]);
    }
    if (ret == ESP_OK) {
        *value = (uint32_t)bytes[0] |
                 ((uint32_t)bytes[1] << 8) |
                 ((uint32_t)bytes[2] << 16);
    }
    return ret;
}

static esp_err_t dsi_smoke_fpga_check_natural_entry(uint32_t *byte_count)
{
    uint8_t status = 0;
    uint8_t term = 0;
    uint16_t hs_entry_count = 0;
    uint16_t b8_lane0_count = 0;
    uint16_t b8_lane1_count = 0;
    esp_err_t ret = esp32p4_dsi_fpga_spi_read8(
        DSI_SMOKE_FPGA_REG_STATUS, &status);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(DSI_SMOKE_FPGA_REG_TERM, &term);
    }
    if (ret == ESP_OK) {
        ret = dsi_smoke_fpga_read_u16(DSI_SMOKE_FPGA_REG_HS_ENTRY,
                                      &hs_entry_count);
    }
    if (ret == ESP_OK) {
        ret = dsi_smoke_fpga_read_u16(DSI_SMOKE_FPGA_REG_B8_LANE0,
                                      &b8_lane0_count);
    }
    if (ret == ESP_OK) {
        ret = dsi_smoke_fpga_read_u16(DSI_SMOKE_FPGA_REG_B8_LANE1,
                                      &b8_lane1_count);
    }
    if (ret == ESP_OK) {
        ret = dsi_smoke_fpga_read_u24(DSI_SMOKE_FPGA_REG_BYTE_COUNT,
                                      byte_count);
    }
    if (ret != ESP_OK) {
        return ret;
    }
    if ((status & DSI_SMOKE_FPGA_STATUS_HS_ACTIVE) == 0U ||
        (status & DSI_SMOKE_FPGA_STATUS_BYTECLK_SEEN) == 0U ||
        term != DSI_SMOKE_FPGA_TERM_ACTIVE || hs_entry_count == 0U ||
        b8_lane0_count == 0U || b8_lane1_count == 0U) {
        printf("error FPGA natural LP-to-HS entry not proven:"
               " status=%02x term=%02x entries=%u b8=%u/%u"
               " byte_count=%" PRIu32 "\n",
               status, term, (unsigned)hs_entry_count,
               (unsigned)b8_lane0_count, (unsigned)b8_lane1_count,
               *byte_count);
        return ESP_ERR_INVALID_STATE;
    }
    printf("ok FPGA natural LP-to-HS entry proven:"
           " status=%02x term=%02x entries=%u b8=%u/%u"
           " byte_count=%" PRIu32 "\n",
           status, term, (unsigned)hs_entry_count,
           (unsigned)b8_lane0_count, (unsigned)b8_lane1_count, *byte_count);
    return ESP_OK;
}

static esp_err_t dsi_smoke_fpga_wait_stable_capture(uint32_t byte_count_before)
{
    uint8_t status = 0;
    uint8_t term = 0;
    uint32_t byte_count_after = byte_count_before;
    for (uint32_t elapsed_ms = 0;
         elapsed_ms < DSI_SMOKE_FPGA_CAPTURE_TIMEOUT_MS;
         elapsed_ms++) {
        esp_err_t ret = esp32p4_dsi_fpga_spi_read8(
            DSI_SMOKE_FPGA_REG_STATUS, &status);
        if (ret == ESP_OK) {
            ret = esp32p4_dsi_fpga_spi_read8(DSI_SMOKE_FPGA_REG_TERM,
                                             &term);
        }
        if (ret != ESP_OK) {
            return ret;
        }
        if (dsi_smoke_fpga_trace_ready(status) &&
            (status & DSI_SMOKE_FPGA_STATUS_HS_ACTIVE) != 0U &&
            term == DSI_SMOKE_FPGA_TERM_ACTIVE) {
            ret = dsi_smoke_fpga_read_u24(DSI_SMOKE_FPGA_REG_BYTE_COUNT,
                                          &byte_count_after);
            if (ret != ESP_OK) {
                return ret;
            }
            const uint32_t byte_count_delta =
                (byte_count_after - byte_count_before) & 0x00ffffffU;
            if (byte_count_delta < DSI_SMOKE_TRACE_WORDS) {
                vTaskDelay(pdMS_TO_TICKS(1));
                continue;
            }
            printf("ok FPGA stable BER capture ready:"
                   " status=%02x term=%02x byte_delta=%" PRIu32 "\n",
                   status, term, byte_count_delta);
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    printf("error FPGA stable BER capture timeout:"
           " status=%02x term=%02x byte_before=%" PRIu32
           " byte_after=%" PRIu32 "\n",
           status, term, byte_count_before, byte_count_after);
    return ESP_ERR_TIMEOUT;
}

static esp_err_t dsi_smoke_start(void)
{
    if (s_dsi_bus != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);
    printf("chip ESP32-P4 revision=v%u.%u\n",
           chip_info.revision / 100U, chip_info.revision % 100U);

    esp_err_t ret = dsi_smoke_fpga_prepare_for_start();
    if (ret != ESP_OK) {
        printf("error refusing DSI start: FPGA RX safety check failed\n");
        s_last_error = ret;
        return ret;
    }

    const esp_ldo_channel_config_t ldo_config = {
        .chan_id = DSI_SMOKE_LDO_CHANNEL,
        .voltage_mv = DSI_SMOKE_LDO_VOLTAGE_MV,
    };
    ret = esp_ldo_acquire_channel(&ldo_config, &s_dsi_ldo);
    if (ret != ESP_OK) {
        goto fail;
    }

    const esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id = 0,
        .num_data_lanes = DSI_SMOKE_DATA_LANES,
        .lane_bit_rate_mbps = DSI_SMOKE_LANE_RATE_MBPS,
        .flags = {
            .clock_lane_force_hs = true,
        },
    };
    ret = esp_lcd_new_dsi_bus(&bus_config, &s_dsi_bus);
    if (ret != ESP_OK) {
        goto fail;
    }

    const esp_lcd_dpi_panel_config_t dpi_config = {
        .virtual_channel = 0,
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = DSI_SMOKE_DPI_CLOCK_MHZ,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = 1,
        .video_timing = {
            .h_size = DSI_SMOKE_H_ACTIVE,
            .v_size = DSI_SMOKE_V_ACTIVE,
            .hsync_back_porch = DSI_SMOKE_H_BACK_PORCH,
            .hsync_pulse_width = DSI_SMOKE_H_SYNC,
            .hsync_front_porch = DSI_SMOKE_H_FRONT_PORCH,
            .vsync_back_porch = DSI_SMOKE_V_BACK_PORCH,
            .vsync_pulse_width = DSI_SMOKE_V_SYNC,
            .vsync_front_porch = DSI_SMOKE_V_FRONT_PORCH,
        },
        .flags = {
            .disable_lp = true,
        },
    };
    ret = esp_lcd_new_panel_dpi(s_dsi_bus, &dpi_config, &s_dsi_panel);
    if (ret != ESP_OK) {
        goto fail;
    }

    // The DPI driver enables frame ACK by default; this FPGA cannot return BTA.
    dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
    mipi_dsi_host_ll_dpi_enable_frame_ack(host, false);
    mipi_dsi_host_ll_enable_cmd_ack(host, false);
    mipi_dsi_host_ll_enable_te_ack(host, false);
    mipi_dsi_host_ll_enable_bta(host, false);

    ret = esp_lcd_panel_init(s_dsi_panel);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_lcd_dpi_panel_set_pattern(s_dsi_panel,
                                        MIPI_DSI_PATTERN_BER_VERTICAL);
    if (ret != ESP_OK) {
        goto fail;
    }

    vTaskDelay(pdMS_TO_TICKS(20));

    uint32_t byte_count_before = 0;
    ret = dsi_smoke_fpga_check_natural_entry(&byte_count_before);
    if (ret != ESP_OK) {
        goto fail;
    }

    ret = esp32p4_dsi_fpga_spi_write8(DSI_SMOKE_FPGA_REG_CONTROL,
                                      DSI_SMOKE_FPGA_CONTROL_FORCE);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = dsi_smoke_fpga_wait_stable_capture(byte_count_before);
    if (ret != ESP_OK) {
        goto fail;
    }

    s_last_error = ESP_OK;
    printf("ok DSI started: 2 lanes, 80 Mbps/lane, 40 MHz HS clock, "
           "RGB565 DPI config, vertical BER VPG (RGB888 packets)\n");
    dsi_smoke_dump_registers();
    return ESP_OK;

fail:
    s_last_error = ret;
    esp_err_t cleanup_ret = dsi_smoke_stop();
    if (cleanup_ret != ESP_OK) {
        printf("error DSI start cleanup incomplete: %s\n",
               esp_err_to_name(cleanup_ret));
    }
    return ret;
}

static bool dsi_smoke_parse_u32(const char *text, uint32_t *value)
{
    if (text == NULL || value == NULL || *text == '\0') {
        return false;
    }
    char *end = NULL;
    unsigned long long parsed = strtoull(text, &end, 0);
    if (end == text || *end != '\0' || parsed > UINT32_MAX) {
        return false;
    }
    *value = (uint32_t)parsed;
    return true;
}

static void dsi_smoke_fpga_status(void)
{
    uint8_t id = 0;
    uint8_t version = 0;
    uint8_t status = 0;
    uint8_t lp = 0;
    uint8_t term = 0;
    esp_err_t ret = esp32p4_dsi_fpga_spi_read8(0x00, &id);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(0x01, &version);
    }
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(0x03, &status);
    }
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(0x05, &lp);
    }
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(DSI_SMOKE_FPGA_REG_TERM, &term);
    }
    if (ret != ESP_OK) {
        printf("error FPGA status read failed: %s\n", esp_err_to_name(ret));
        return;
    }
    printf("fpga id=0x%02x version=0x%02x status=0x%02x lp=0x%02x"
           " term=0x%02x expected_id=0xd5 expected_version=0x22"
           " idle_lp=0x3f\n",
           id, version, status, lp, term);
}

static esp_err_t dsi_smoke_fpga_read_safety(uint8_t *id, uint8_t *version,
                                            uint8_t *status, uint8_t *lp,
                                            uint8_t *term)
{
    esp_err_t ret = esp32p4_dsi_fpga_spi_read8(0x00, id);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(0x01, version);
    }
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(0x03, status);
    }
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(0x05, lp);
    }
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(DSI_SMOKE_FPGA_REG_TERM, term);
    }
    return ret;
}

static esp_err_t dsi_smoke_fpga_prepare_for_start(void)
{
    uint8_t id = 0;
    uint8_t version = 0;
    uint8_t status = 0;
    uint8_t lp = 0;
    uint8_t term = 0;
    esp_err_t ret = dsi_smoke_fpga_read_safety(&id, &version, &status, &lp,
                                               &term);
    if (ret != ESP_OK) {
        printf("error FPGA RX identity read failed: %s\n", esp_err_to_name(ret));
        return ret;
    }
    if (id != DSI_SMOKE_FPGA_ID || version != DSI_SMOKE_FPGA_VERSION ||
        (status & 0x01U) == 0U) {
        printf("error wrong/unsafe FPGA image: id=%02x version=%02x"
                " status=%02x lp=%02x term=%02x\n",
                id, version, status, lp, term);
        return ESP_ERR_INVALID_STATE;
    }
    if ((status & DSI_SMOKE_FPGA_STATUS_HS_ACTIVE) != 0U ||
        (term != 0U && term != DSI_SMOKE_FPGA_TERM_RELEASE_HELD)) {
        printf("error FPGA receiver is not safe to arm:"
               " status=%02x lp=%02x term=%02x\n", status, lp, term);
        return ESP_ERR_INVALID_STATE;
    }
    if ((status & DSI_SMOKE_FPGA_STATUS_CAPTURE_ACTIVE) != 0U ||
        (lp & DSI_SMOKE_FPGA_LP_IDLE) != DSI_SMOKE_FPGA_LP_IDLE) {
        printf("warning FPGA pre-arm capture/LP state may be stale:"
               " status=%02x lp=%02x term=%02x\n", status, lp, term);
    }

    ret = esp32p4_dsi_fpga_spi_write8(DSI_SMOKE_FPGA_REG_CONTROL,
                                      DSI_SMOKE_FPGA_CONTROL_CLEAR);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_write8(DSI_SMOKE_FPGA_REG_CONTROL,
                                          DSI_SMOKE_FPGA_CONTROL_ARM);
    }
    if (ret != ESP_OK) {
        printf("error FPGA clear/arm failed: %s\n", esp_err_to_name(ret));
        return ret;
    }

    vTaskDelay(pdMS_TO_TICKS(2));
    ret = dsi_smoke_fpga_read_safety(&id, &version, &status, &lp, &term);
    if (ret != ESP_OK) {
        printf("error FPGA post-arm confirmation failed: %s\n",
               esp_err_to_name(ret));
        return ret;
    }
    if (id != DSI_SMOKE_FPGA_ID || version != DSI_SMOKE_FPGA_VERSION ||
        (status & 0x01U) == 0U ||
        (status & DSI_SMOKE_FPGA_STATUS_HS_ACTIVE) != 0U ||
        term != 0U) {
        printf("error FPGA post-arm unsafe: id=%02x version=%02x"
                " status=%02x lp=%02x term=%02x expected_term=00\n",
                id, version, status, lp, term);
        return ESP_ERR_INVALID_STATE;
    }
    if ((status & DSI_SMOKE_FPGA_STATUS_CAPTURE_ACTIVE) != 0U ||
        (lp & DSI_SMOKE_FPGA_LP_IDLE) != DSI_SMOKE_FPGA_LP_IDLE) {
        printf("warning FPGA post-arm capture/LP state may be stale:"
               " status=%02x lp=%02x term=%02x\n", status, lp, term);
    }
    printf("ok FPGA RX verified, trace cleared/armed:"
           " status=%02x lp=%02x term=%02x\n", status, lp, term);
    return ESP_OK;
}

static esp_err_t dsi_smoke_fpga_release_and_hold_termination(void)
{
    uint8_t id = 0;
    uint8_t version = 0;
    esp_err_t ret = esp32p4_dsi_fpga_spi_read8(0x00, &id);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(0x01, &version);
    }
    if (ret != ESP_OK) {
        return ret;
    }
    if (id != DSI_SMOKE_FPGA_ID || version != DSI_SMOKE_FPGA_VERSION) {
        printf("warning FPGA release-hold not sent to unknown image:"
               " id=%02x version=%02x\n", id, version);
        return ESP_ERR_INVALID_STATE;
    }

    ret = esp32p4_dsi_fpga_spi_write8(
        DSI_SMOKE_FPGA_REG_CONTROL, DSI_SMOKE_FPGA_CONTROL_RELEASE_HOLD);
    if (ret != ESP_OK) {
        return ret;
    }
    vTaskDelay(pdMS_TO_TICKS(1));

    uint8_t status = 0;
    uint8_t term = 0;
    ret = esp32p4_dsi_fpga_spi_read8(DSI_SMOKE_FPGA_REG_TERM, &term);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_read8(DSI_SMOKE_FPGA_REG_STATUS, &status);
    }
    if (ret != ESP_OK) {
        return ret;
    }
    if ((status & DSI_SMOKE_FPGA_STATUS_HS_ACTIVE) != 0U ||
        term != DSI_SMOKE_FPGA_TERM_RELEASE_HELD) {
        printf("error FPGA release-hold confirmation failed:"
               " status=%02x term=%02x expected_term=04\n", status, term);
        return ESP_ERR_INVALID_STATE;
    }
    printf("ok FPGA termination released and held before DSI PHY shutdown:"
           " status=%02x term=%02x\n", status, term);
    return ESP_OK;
}

static void dsi_smoke_fpga_arm(void)
{
    if (s_dsi_bus != NULL || s_dsi_ldo != NULL) {
        printf("error arm refused while DSI is running\n");
        return;
    }
    esp_err_t ret = dsi_smoke_fpga_prepare_for_start();
    if (ret != ESP_OK) {
        printf("error FPGA arm safety check failed: %s\n", esp_err_to_name(ret));
    }
}

static void dsi_smoke_trace_dump(uint32_t word_count)
{
    if (word_count == 0U || word_count > DSI_SMOKE_TRACE_WORDS) {
        printf("error trace word count must be 1..%u\n",
               (unsigned)DSI_SMOKE_TRACE_WORDS);
        return;
    }

    uint8_t status = 0;
    esp_err_t ret = esp32p4_dsi_fpga_spi_read8(
        DSI_SMOKE_FPGA_REG_STATUS, &status);
    if (ret != ESP_OK) {
        printf("error trace status read failed: %s\n", esp_err_to_name(ret));
        return;
    }
    if (!dsi_smoke_fpga_trace_ready(status)) {
        printf("error trace is not read-safe: status=%02x"
               " expected_mask=b0 expected_value=a0\n", status);
        return;
    }

    ret = esp32p4_dsi_fpga_spi_write8(0x20, 0x00);
    if (ret == ESP_OK) {
        ret = esp32p4_dsi_fpga_spi_write8(0x21, 0x00);
    }
    if (ret != ESP_OK) {
        printf("error trace address reset failed: %s\n", esp_err_to_name(ret));
        return;
    }

    uint32_t word_index = 0;
    uint8_t data[DSI_SMOKE_TRACE_BURST_BYTES];
    while (word_index < word_count) {
        uint32_t burst_words = word_count - word_index;
        if (burst_words > DSI_SMOKE_TRACE_BURST_BYTES / 4U) {
            burst_words = DSI_SMOKE_TRACE_BURST_BYTES / 4U;
        }
        const uint8_t burst_bytes = (uint8_t)(burst_words * 4U);
        ret = esp32p4_dsi_fpga_spi_burst_read(burst_bytes, data);
        if (ret != ESP_OK) {
            printf("error trace burst at word %" PRIu32 " failed: %s\n",
                   word_index, esp_err_to_name(ret));
            return;
        }
        for (uint32_t i = 0; i < burst_words; i++) {
            const uint32_t offset = i * 4U;
            const uint32_t word = (uint32_t)data[offset] |
                                  ((uint32_t)data[offset + 1U] << 8) |
                                  ((uint32_t)data[offset + 2U] << 16) |
                                  ((uint32_t)data[offset + 3U] << 24);
            if (((word_index + i) % 8U) == 0U) {
                printf("trace %03" PRIu32 ":", word_index + i);
            }
            printf(" %08" PRIx32, word);
            if (((word_index + i) % 8U) == 7U ||
                word_index + i + 1U == word_count) {
                printf("\n");
            }
        }
        word_index += burst_words;
    }
    printf("ok trace words=%" PRIu32 " bytes=%" PRIu32 "\n",
           word_count, word_count * 4U);
}

static bool dsi_smoke_handle_spi_command(char *line)
{
    if (strcmp(line, "spi status") == 0) {
        esp32p4_dsi_fpga_spi_print_status();
        return true;
    }
    if (strcmp(line, "fpga status") == 0) {
        dsi_smoke_fpga_status();
        return true;
    }
    if (strcmp(line, "arm") == 0) {
        dsi_smoke_fpga_arm();
        return true;
    }

    char argument0[32] = {0};
    char argument1[32] = {0};
    if (sscanf(line, "spi init %31s", argument0) == 1) {
        uint32_t clock_hz = 0;
        if (!dsi_smoke_parse_u32(argument0, &clock_hz)) {
            printf("error invalid SPI clock: %s\n", argument0);
        } else {
            esp_err_t ret = esp32p4_dsi_fpga_spi_init(clock_hz);
            printf("%s FPGA SPI init clock_hz=%" PRIu32 ": %s\n",
                   ret == ESP_OK ? "ok" : "error", clock_hz,
                   esp_err_to_name(ret));
        }
        return true;
    }
    if (sscanf(line, "spi r8 %31s", argument0) == 1) {
        uint32_t address = 0;
        if (!dsi_smoke_parse_u32(argument0, &address) || address > UINT8_MAX) {
            printf("error invalid 8-bit address: %s\n", argument0);
        } else {
            uint8_t value = 0;
            esp_err_t ret = esp32p4_dsi_fpga_spi_read8((uint8_t)address,
                                                       &value);
            if (ret == ESP_OK) {
                printf("spi r8 addr=0x%02" PRIx32 " value=0x%02x\n",
                       address, value);
            } else {
                printf("error SPI read failed: %s\n", esp_err_to_name(ret));
            }
        }
        return true;
    }
    if (sscanf(line, "spi w8 %31s %31s", argument0, argument1) == 2) {
        if (s_dsi_bus != NULL || s_dsi_ldo != NULL) {
            printf("error low-level SPI writes are refused while DSI is running\n");
            return true;
        }
        uint32_t address = 0;
        uint32_t value = 0;
        if (!dsi_smoke_parse_u32(argument0, &address) ||
            !dsi_smoke_parse_u32(argument1, &value) ||
            address > UINT8_MAX || value > UINT8_MAX) {
            printf("error invalid 8-bit address/value\n");
        } else {
            esp_err_t ret = esp32p4_dsi_fpga_spi_write8((uint8_t)address,
                                                        (uint8_t)value);
            printf("%s spi w8 addr=0x%02" PRIx32 " value=0x%02" PRIx32
                   ": %s\n",
                   ret == ESP_OK ? "ok" : "error", address, value,
                   esp_err_to_name(ret));
        }
        return true;
    }
    if (strncmp(line, "spi raw ", 8) == 0) {
        if (s_dsi_bus != NULL || s_dsi_ldo != NULL) {
            printf("error raw SPI transfers are refused while DSI is running\n");
            return true;
        }
        uint8_t tx[64] = {0};
        uint8_t rx[64] = {0};
        size_t count = 0;
        char *save = NULL;
        for (char *token = strtok_r(line + 8, " ", &save);
             token != NULL && count < sizeof(tx);
             token = strtok_r(NULL, " ", &save)) {
            uint32_t value = 0;
            if (!dsi_smoke_parse_u32(token, &value) || value > UINT8_MAX) {
                printf("error invalid raw byte: %s\n", token);
                return true;
            }
            tx[count++] = (uint8_t)value;
        }
        if (count == 0U) {
            printf("error raw transfer requires at least one byte\n");
        } else {
            esp_err_t ret = esp32p4_dsi_fpga_spi_raw(tx, rx, count);
            if (ret != ESP_OK) {
                printf("error raw transfer failed: %s\n", esp_err_to_name(ret));
            } else {
                printf("spi raw rx:");
                for (size_t i = 0; i < count; i++) {
                    printf(" %02x", rx[i]);
                }
                printf("\n");
            }
        }
        return true;
    }
    if (strcmp(line, "trace") == 0 || strncmp(line, "trace ", 6) == 0) {
        uint32_t words = DSI_SMOKE_TRACE_WORDS;
        if (sscanf(line, "trace %31s", argument0) == 1 &&
            !dsi_smoke_parse_u32(argument0, &words)) {
            printf("error invalid trace word count: %s\n", argument0);
            return true;
        }
        dsi_smoke_trace_dump(words);
        return true;
    }
    return false;
}

static void dsi_smoke_print_help(void)
{
    printf("commands:\n");
    printf("  start   enable DSI only after FPGA HS pins are inputs/high-Z\n");
    printf("  status  dump DSI host/PHY/error registers\n");
    printf("  stop    disable DSI and release the MIPI PHY LDO\n");
    printf("  fpga status | arm | trace [words]\n");
    printf("  spi status | spi init <hz> | spi r8 <addr> | spi w8 <addr> <value>\n");
    printf("  spi raw <byte> [byte ...]\n");
    printf("  help\n");
}

void esp32p4_dsi_tx_smoke_console(void)
{
    const esp_ldo_channel_config_t pad_ldo_config = {
        .chan_id = DSI_SMOKE_PAD_LDO_CHANNEL,
        .voltage_mv = DSI_SMOKE_PAD_LDO_MV,
        .flags.adjustable = true,
    };
    esp_err_t ret = esp_ldo_acquire_channel(&pad_ldo_config, &s_pad_ldo);
    if (ret != ESP_OK) {
        printf("error LDO4 board pad power failed: %s\n", esp_err_to_name(ret));
    } else {
        printf("ok LDO4 board pad domain=3300mV\n");
    }
    ret = esp32p4_dsi_fpga_spi_init(DSI_FPGA_SPI_DEFAULT_CLOCK_HZ);
    if (ret != ESP_OK) {
        printf("error FPGA SPI init failed: %s\n", esp_err_to_name(ret));
    } else {
        ret = dsi_smoke_fpga_release_and_hold_termination();
        if (ret != ESP_OK) {
            printf("warning boot-time FPGA release-hold recovery failed: %s\n",
                   esp_err_to_name(ret));
        }
    }

    printf("\nESP32-P4 DSI TX smoke console\n");
    printf("DSI is OFF. Do not type start while the FPGA CSI TX image is loaded.\n");
    printf("First load an FPGA image that makes all six former CSI HS pins inputs/high-Z.\n");
    dsi_smoke_print_help();
    printf("dsi> ");
    fflush(stdout);

    char line[512];
    while (true) {
        if (fgets(line, sizeof(line), stdin) == NULL) {
            vTaskDelay(pdMS_TO_TICKS(10));
            clearerr(stdin);
            continue;
        }
        line[strcspn(line, "\r\n")] = '\0';

        if (strcmp(line, "start") == 0) {
            esp_err_t ret = dsi_smoke_start();
            if (ret != ESP_OK) {
                printf("error DSI start failed: 0x%08" PRIx32 " (%s)\n",
                       (uint32_t)ret, esp_err_to_name(ret));
            }
        } else if (strcmp(line, "status") == 0) {
            dsi_smoke_dump_registers();
            esp32p4_dsi_fpga_spi_print_status();
        } else if (strcmp(line, "stop") == 0) {
            esp_err_t ret = dsi_smoke_stop();
            if (ret == ESP_OK) {
                printf("ok DSI stopped\n");
            } else {
                printf("error DSI stop refused/incomplete: %s\n",
                       esp_err_to_name(ret));
            }
        } else if (strcmp(line, "help") == 0 || strcmp(line, "?") == 0) {
            dsi_smoke_print_help();
        } else if (dsi_smoke_handle_spi_command(line)) {
        } else if (line[0] != '\0') {
            printf("error unknown command: %s\n", line);
        }
        printf("dsi> ");
        fflush(stdout);
    }
}
