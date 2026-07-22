#include "hbprobe_csi_rx_smoke.h"

#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/isp.h"
#include "esp_cache.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_csi.h"
#include "esp_heap_caps.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/cam_ctlr_types.h"
#include "hbprobe_csi_hw_owner.h"
#include "soc/mipi_csi_bridge_struct.h"
#include "soc/mipi_csi_host_struct.h"

#define HBPROBE_CSI_RX_DEFAULT_CTLR_ID 0U
#define HBPROBE_CSI_RX_DEFAULT_LANE_BIT_RATE_MBPS 200U
#define HBPROBE_CSI_RX_DEFAULT_DATA_LANES 2U
#define HBPROBE_CSI_RX_DEFAULT_H_RES 64U
#define HBPROBE_CSI_RX_DEFAULT_V_RES 16U
#define HBPROBE_CSI_RX_DEFAULT_TIMEOUT_MS 1000U
#define HBPROBE_CSI_RX_DEFAULT_QUEUE_ITEMS 1U
#define HBPROBE_CSI_RX_LDO_CHANNEL 3U
#define HBPROBE_CSI_RX_LDO_MV 2500U
#define HBPROBE_CSI_RX_TASK_STACK_BYTES 4096U
#define HBPROBE_CSI_RX_TASK_PRIORITY 5U
#define HBPROBE_CSI_RX_BUFFER_ALIGNMENT 64U
#define HBPROBE_CSI_RX_DIAG_POLL_MS 10U
#define HBPROBE_CSI_RX_STRESS_POLL_MS 100U
#define HBPROBE_CSI_RX_DEFAULT_STRESS_BUFFERS 4U
#define HBPROBE_CSI_RX_MIN_STRESS_BUFFERS 2U
#define HBPROBE_CSI_RX_MAX_STRESS_BUFFERS 8U
#define HBPROBE_CSI_RX_MAX_H_RES (4095U * 8U)
#define HBPROBE_CSI_RX_MAX_V_RES 4095U
#define HBPROBE_CSI_RX_ISP_WORKAROUND_MAX_H_RES 1920U

typedef enum {
    HBPROBE_CSI_RX_STATE_IDLE = 0,
    HBPROBE_CSI_RX_STATE_RUNNING = 1,
    HBPROBE_CSI_RX_STATE_DONE = 2,
    HBPROBE_CSI_RX_STATE_ERROR = 3,
} hbprobe_csi_rx_state_t;

typedef struct {
    uint32_t ctlr_id;
    uint32_t lane_bit_rate_mbps;
    uint32_t data_lane_num;
    uint32_t h_res;
    uint32_t v_res;
    uint32_t timeout_ms;
    uint32_t queue_items;
    uint32_t hsfreq_override_valid;
    uint32_t hsfreq_override;
    uint32_t phy_clk_25m;
    uint32_t stress_buffer_count;
} hbprobe_csi_rx_config_t;

typedef struct {
    uint8_t *buffers[HBPROBE_CSI_RX_MAX_STRESS_BUFFERS];
    uint8_t in_use[HBPROBE_CSI_RX_MAX_STRESS_BUFFERS];
    uint32_t buffer_count;
    uint32_t next_buffer;
    uint32_t buffers_in_use;
    size_t frame_bytes;
} hbprobe_csi_rx_stress_ring_t;

_Static_assert(sizeof(hbprobe_csi_rx_ext_config_t) == 28,
               "CSI RX extended config ABI size changed");
_Static_assert(sizeof(hbprobe_csi_rx_stress_status_t) == 96,
               "CSI RX stress status ABI size changed");
_Static_assert(sizeof(hbprobe_csi_rx_smoke_status_t) == 268,
               "CSI RX smoke status ABI size changed");

typedef struct {
    uint16_t start_mbps;
    uint16_t end_mbps;
    uint8_t hsfreq;
} hbprobe_csi_rx_hsfreq_range_t;

static const hbprobe_csi_rx_hsfreq_range_t s_trm_hsfreq_ranges[] = {
    {80, 89, 0x00},    {90, 99, 0x10},    {100, 109, 0x20},
    {110, 129, 0x01},  {130, 139, 0x11},  {140, 149, 0x21},
    {150, 169, 0x02},  {170, 179, 0x12},  {180, 199, 0x22},
    {200, 219, 0x03},  {220, 239, 0x13},  {240, 249, 0x23},
    {250, 269, 0x04},  {270, 299, 0x14},  {300, 329, 0x05},
    {330, 359, 0x15},  {360, 399, 0x25},  {400, 449, 0x06},
    {450, 499, 0x16},  {500, 549, 0x07},  {550, 599, 0x17},
    {600, 649, 0x08},  {650, 699, 0x18},  {700, 749, 0x09},
    {750, 799, 0x19},  {800, 849, 0x29},  {850, 899, 0x39},
    {900, 949, 0x0A},  {950, 999, 0x1A},  {1000, 1049, 0x2A},
    {1050, 1099, 0x3A}, {1100, 1149, 0x0B}, {1150, 1199, 0x1B},
    {1200, 1249, 0x2B}, {1250, 1299, 0x3B}, {1300, 1349, 0x0C},
    {1350, 1399, 0x1C}, {1400, 1449, 0x2C}, {1450, 1500, 0x3C},
};

static const char *TAG = "hbprobe_csi_rx";
static portMUX_TYPE s_status_lock = portMUX_INITIALIZER_UNLOCKED;
static hbprobe_csi_rx_config_t s_config = {
    .ctlr_id = HBPROBE_CSI_RX_DEFAULT_CTLR_ID,
    .lane_bit_rate_mbps = HBPROBE_CSI_RX_DEFAULT_LANE_BIT_RATE_MBPS,
    .data_lane_num = HBPROBE_CSI_RX_DEFAULT_DATA_LANES,
    .h_res = HBPROBE_CSI_RX_DEFAULT_H_RES,
    .v_res = HBPROBE_CSI_RX_DEFAULT_V_RES,
    .timeout_ms = HBPROBE_CSI_RX_DEFAULT_TIMEOUT_MS,
    .queue_items = HBPROBE_CSI_RX_DEFAULT_QUEUE_ITEMS,
    .stress_buffer_count = HBPROBE_CSI_RX_DEFAULT_STRESS_BUFFERS,
};
static hbprobe_csi_rx_smoke_status_t s_status = {
    .magic = HBPROBE_CSI_RX_SMOKE_STATUS_MAGIC,
    .version = 5,
    .state = HBPROBE_CSI_RX_STATE_IDLE,
    .enabled = 1,
    .ctlr_id = HBPROBE_CSI_RX_DEFAULT_CTLR_ID,
    .lane_bit_rate_mbps = HBPROBE_CSI_RX_DEFAULT_LANE_BIT_RATE_MBPS,
    .data_lane_num = HBPROBE_CSI_RX_DEFAULT_DATA_LANES,
    .h_res = HBPROBE_CSI_RX_DEFAULT_H_RES,
    .v_res = HBPROBE_CSI_RX_DEFAULT_V_RES,
    .frame_bytes = HBPROBE_CSI_RX_DEFAULT_H_RES * HBPROBE_CSI_RX_DEFAULT_V_RES,
    .timeout_ms = HBPROBE_CSI_RX_DEFAULT_TIMEOUT_MS,
    .queue_items = HBPROBE_CSI_RX_DEFAULT_QUEUE_ITEMS,
    .ldo_channel = HBPROBE_CSI_RX_LDO_CHANNEL,
    .ldo_voltage_mv = HBPROBE_CSI_RX_LDO_MV,
};
static TaskHandle_t s_task;
static TaskHandle_t s_wait_task;
static bool s_stop_requested;
static bool s_stress_discard_clear_requested;
static bool s_stress_discard_clear_available;
static int64_t s_stress_start_us;
static hbprobe_csi_rx_ext_config_t s_ext_config_request;
static hbprobe_csi_rx_stress_status_t s_stress_status = {
    .magic = HBPROBE_CSI_RX_STRESS_STATUS_MAGIC,
    .version = HBPROBE_CSI_RX_STRESS_STATUS_VERSION,
    .state = HBPROBE_CSI_RX_STATE_IDLE,
    .ring_buffer_count = HBPROBE_CSI_RX_DEFAULT_STRESS_BUFFERS,
};

static uint32_t hbprobe_csi_rx_frame_bytes(const hbprobe_csi_rx_config_t *config)
{
    return config->h_res * config->v_res;
}

static void hbprobe_csi_rx_apply_bridge_geometry(const hbprobe_csi_rx_config_t *config)
{
    // CSI_BRIG_HADR_NUM is measured in 64-bit words; this smoke path is RAW8.
    MIPI_CSI_BRIDGE.frame_cfg.hadr_num = config->h_res / 8U;
    MIPI_CSI_BRIDGE.frame_cfg.vadr_num_check = 0;
    MIPI_CSI_BRIDGE.frame_cfg.has_hsync_e = 0;
}

static esp_err_t hbprobe_csi_rx_create_isp_clock_workaround(
    const hbprobe_csi_rx_config_t *config,
    isp_proc_handle_t *isp)
{
    // The processor is never enabled; creating it initializes the shared CSI/ISP
    // input clock path. Keep its placeholder geometry within the ISP's 1920-pixel
    // limit while CSI bridge and DW-GDMA retain the real frame geometry.
    const uint32_t isp_h_res = config->h_res > HBPROBE_CSI_RX_ISP_WORKAROUND_MAX_H_RES ?
                               HBPROBE_CSI_RX_ISP_WORKAROUND_MAX_H_RES : config->h_res;
    const esp_isp_processor_cfg_t isp_config = {
        .clk_hz = 80000000,
        .input_data_source = ISP_INPUT_DATA_SOURCE_CSI,
        .input_data_color_type = ISP_COLOR_RAW8,
        .output_data_color_type = ISP_COLOR_RAW8,
        .has_line_start_packet = false,
        .has_line_end_packet = false,
        .h_res = isp_h_res,
        .v_res = config->v_res,
        .flags.bypass_isp = 1,
    };
    return esp_isp_new_processor(&isp_config, isp);
}

static uint64_t hbprobe_csi_rx_rate_per_second(uint64_t count, uint64_t elapsed_us)
{
    if (elapsed_us == 0) {
        return 0;
    }
    return (count / elapsed_us) * 1000000ULL +
           ((count % elapsed_us) * 1000000ULL) / elapsed_us;
}

static void hbprobe_csi_rx_update_stress_time_locked(int64_t now_us)
{
    if (s_stress_start_us <= 0 || now_us <= s_stress_start_us) {
        return;
    }
    s_stress_status.elapsed_us = (uint64_t)(now_us - s_stress_start_us);
    s_stress_status.throughput_bytes_per_sec = hbprobe_csi_rx_rate_per_second(
        s_stress_status.completed_bytes, s_stress_status.elapsed_us);
    s_status.elapsed_us = s_stress_status.elapsed_us > UINT32_MAX ?
                          UINT32_MAX : (uint32_t)s_stress_status.elapsed_us;
}

static bool hbprobe_csi_rx_trm_hsfreq(uint32_t lane_bit_rate_mbps, uint32_t *out)
{
    for (size_t i = 0; i < sizeof(s_trm_hsfreq_ranges) / sizeof(s_trm_hsfreq_ranges[0]); i++) {
        if (lane_bit_rate_mbps >= s_trm_hsfreq_ranges[i].start_mbps &&
            lane_bit_rate_mbps <= s_trm_hsfreq_ranges[i].end_mbps) {
            *out = s_trm_hsfreq_ranges[i].hsfreq;
            return true;
        }
    }
    return false;
}

static void hbprobe_csi_rx_phy_write_test_code(uint8_t code, uint8_t value)
{
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
    MIPI_CSI_HOST.phy_test_ctrl1.val = (1U << 16) | code;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 2;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
    MIPI_CSI_HOST.phy_test_ctrl1.val = value;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 2;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
}

static uint32_t hbprobe_csi_rx_phy_read_test_code(uint8_t code)
{
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
    MIPI_CSI_HOST.phy_test_ctrl1.val = (1U << 16) | code;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 2;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
    MIPI_CSI_HOST.phy_test_ctrl1.val = 0;
    return MIPI_CSI_HOST.phy_test_ctrl1.phy_testdout;
}

static void hbprobe_csi_rx_update_heap_status_locked(void)
{
    s_status.psram_free_bytes = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s_status.psram_largest_free_block = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    s_status.internal_free_bytes = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_status.internal_largest_free_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
}

static void hbprobe_csi_rx_clear_hw_diag_locked(void)
{
    s_status.csi_host_version = 0;
    s_status.csi_host_n_lanes = 0;
    s_status.csi_host_phy_rx = 0;
    s_status.csi_host_phy_stopstate = 0;
    s_status.csi_host_int_st_main = 0;
    s_status.csi_host_int_st_phy_fatal = 0;
    s_status.csi_host_int_st_pkt_fatal = 0;
    s_status.csi_host_int_st_phy = 0;
    s_status.csi_host_int_st_bndry_frame_fatal = 0;
    s_status.csi_host_int_st_seq_frame_fatal = 0;
    s_status.csi_host_int_st_crc_frame_fatal = 0;
    s_status.csi_host_int_st_pld_crc_fatal = 0;
    s_status.csi_host_int_st_data_id = 0;
    s_status.csi_host_int_st_ecc_corrected = 0;
    s_status.csi_brg_csi_en = 0;
    s_status.csi_brg_frame_cfg = 0;
    s_status.csi_brg_int_raw = 0;
    s_status.csi_brg_int_st = 0;
    s_status.csi_brg_buf_flow_ctl = 0;
    s_status.csi_brg_dma_req_cfg = 0;
    s_status.csi_brg_dmablk_size = 0;
    s_status.csi_host_csi2_resetn = 0;
    s_status.csi_host_phy_shutdownz = 0;
    s_status.csi_host_dphy_rstz = 0;
    s_status.csi_host_phy_test_ctrl0 = 0;
    s_status.csi_host_phy_test_ctrl1 = 0;
    s_status.csi_host_phy_test44_dout = 0;
    s_status.csi_host_phy_test44_hsfreq = 0;
    s_status.csi_phy_hsfreq_trm = 0xFFFFFFFFU;
    s_status.csi_phy_hsfreq_override_valid = s_config.hsfreq_override_valid;
    s_status.csi_phy_hsfreq_override = s_config.hsfreq_override;
    s_status.csi_phy_hsfreq_applied = 0xFFFFFFFFU;
    s_status.csi_brg_host_ctrl = 0;
    s_status.csi_brg_data_type_cfg = 0;
    s_status.csi_brg_endian_mode = 0;
}

static void hbprobe_csi_rx_sample_hw_diag(bool sample_phy_test)
{
    hbprobe_csi_rx_config_t config;
    portENTER_CRITICAL(&s_status_lock);
    config = s_config;
    portEXIT_CRITICAL(&s_status_lock);

    uint32_t trm_hsfreq = 0xFFFFFFFFU;
    (void)hbprobe_csi_rx_trm_hsfreq(config.lane_bit_rate_mbps, &trm_hsfreq);
    uint32_t test44_dout = 0;
    uint32_t test44_hsfreq = 0;
    if (sample_phy_test) {
        test44_dout = hbprobe_csi_rx_phy_read_test_code(0x44);
        test44_hsfreq = (test44_dout >> 1) & 0x3FU;
        (void)hbprobe_csi_rx_phy_read_test_code(0x00);
    }
    const uint32_t host_phy_test_ctrl0 = MIPI_CSI_HOST.phy_test_ctrl0.val;
    const uint32_t host_phy_test_ctrl1 = MIPI_CSI_HOST.phy_test_ctrl1.val;
    const uint32_t host_version = MIPI_CSI_HOST.version.val;
    const uint32_t host_n_lanes = MIPI_CSI_HOST.n_lanes.val;
    const uint32_t host_csi2_resetn = MIPI_CSI_HOST.csi2_resetn.val;
    const uint32_t host_phy_shutdownz = MIPI_CSI_HOST.phy_shutdownz.val;
    const uint32_t host_dphy_rstz = MIPI_CSI_HOST.dphy_rstz.val;
    const uint32_t host_phy_rx = MIPI_CSI_HOST.phy_rx.val;
    const uint32_t host_phy_stopstate = MIPI_CSI_HOST.phy_stopstate.val;
    const uint32_t host_int_st_main = MIPI_CSI_HOST.int_st_main.val;
    const uint32_t host_int_st_phy_fatal = MIPI_CSI_HOST.int_st_phy_fatal.val;
    const uint32_t host_int_st_pkt_fatal = MIPI_CSI_HOST.int_st_pkt_fatal.val;
    const uint32_t host_int_st_phy = MIPI_CSI_HOST.int_st_phy.val;
    const uint32_t host_int_st_bndry_frame_fatal = MIPI_CSI_HOST.int_st_bndry_frame_fatal.val;
    const uint32_t host_int_st_seq_frame_fatal = MIPI_CSI_HOST.int_st_seq_frame_fatal.val;
    const uint32_t host_int_st_crc_frame_fatal = MIPI_CSI_HOST.int_st_crc_frame_fatal.val;
    const uint32_t host_int_st_pld_crc_fatal = MIPI_CSI_HOST.int_st_pld_crc_fatal.val;
    const uint32_t host_int_st_data_id = MIPI_CSI_HOST.int_st_data_id.val;
    const uint32_t host_int_st_ecc_corrected = MIPI_CSI_HOST.int_st_ecc_corrected.val;
    const uint32_t brg_csi_en = MIPI_CSI_BRIDGE.csi_en.val;
    const uint32_t brg_frame_cfg = MIPI_CSI_BRIDGE.frame_cfg.val;
    const uint32_t brg_int_raw = MIPI_CSI_BRIDGE.int_raw.val;
    const uint32_t brg_int_st = MIPI_CSI_BRIDGE.int_st.val;
    const uint32_t brg_buf_flow_ctl = MIPI_CSI_BRIDGE.buf_flow_ctl.val;
    const uint32_t brg_dma_req_cfg = MIPI_CSI_BRIDGE.dma_req_cfg.val;
    const uint32_t brg_dmablk_size = MIPI_CSI_BRIDGE.dmablk_size.val;
    const uint32_t brg_host_ctrl = MIPI_CSI_BRIDGE.host_ctrl.val;
    const uint32_t brg_data_type_cfg = MIPI_CSI_BRIDGE.data_type_cfg.val;
    const uint32_t brg_endian_mode = MIPI_CSI_BRIDGE.endian_mode.val;

    portENTER_CRITICAL(&s_status_lock);
    s_status.csi_host_version = host_version;
    s_status.csi_host_n_lanes = host_n_lanes;
    s_status.csi_host_csi2_resetn = host_csi2_resetn;
    s_status.csi_host_phy_shutdownz = host_phy_shutdownz;
    s_status.csi_host_dphy_rstz = host_dphy_rstz;
    s_status.csi_host_phy_test_ctrl0 = host_phy_test_ctrl0;
    s_status.csi_host_phy_test_ctrl1 = host_phy_test_ctrl1;
    if (sample_phy_test) {
        s_status.csi_host_phy_test44_dout = test44_dout;
        s_status.csi_host_phy_test44_hsfreq = test44_hsfreq;
    }
    s_status.csi_phy_hsfreq_trm = trm_hsfreq;
    s_status.csi_phy_hsfreq_override_valid = config.hsfreq_override_valid;
    s_status.csi_phy_hsfreq_override = config.hsfreq_override;
    s_status.csi_host_phy_rx = host_phy_rx;
    s_status.csi_host_phy_stopstate = host_phy_stopstate;
    s_status.csi_host_int_st_main |= host_int_st_main;
    s_status.csi_host_int_st_phy_fatal |= host_int_st_phy_fatal;
    s_status.csi_host_int_st_pkt_fatal |= host_int_st_pkt_fatal;
    s_status.csi_host_int_st_phy |= host_int_st_phy;
    s_status.csi_host_int_st_bndry_frame_fatal |= host_int_st_bndry_frame_fatal;
    s_status.csi_host_int_st_seq_frame_fatal |= host_int_st_seq_frame_fatal;
    s_status.csi_host_int_st_crc_frame_fatal |= host_int_st_crc_frame_fatal;
    s_status.csi_host_int_st_pld_crc_fatal |= host_int_st_pld_crc_fatal;
    s_status.csi_host_int_st_data_id |= host_int_st_data_id;
    s_status.csi_host_int_st_ecc_corrected |= host_int_st_ecc_corrected;
    s_status.csi_brg_csi_en = brg_csi_en;
    s_status.csi_brg_frame_cfg = brg_frame_cfg;
    s_status.csi_brg_int_raw |= brg_int_raw;
    s_status.csi_brg_int_st |= brg_int_st;
    s_status.csi_brg_buf_flow_ctl = brg_buf_flow_ctl;
    s_status.csi_brg_dma_req_cfg = brg_dma_req_cfg;
    s_status.csi_brg_dmablk_size = brg_dmablk_size;
    s_status.csi_brg_host_ctrl = brg_host_ctrl;
    s_status.csi_brg_data_type_cfg = brg_data_type_cfg;
    s_status.csi_brg_endian_mode = brg_endian_mode;
    portEXIT_CRITICAL(&s_status_lock);
}

static void hbprobe_csi_rx_set_state(hbprobe_csi_rx_state_t state, esp_err_t err)
{
    portENTER_CRITICAL(&s_status_lock);
    s_status.state = (uint16_t)state;
    s_status.active = state == HBPROBE_CSI_RX_STATE_RUNNING ? 1U : 0U;
    s_status.last_error = (int32_t)err;
    hbprobe_csi_rx_update_heap_status_locked();
    portEXIT_CRITICAL(&s_status_lock);
}

static uint32_t hbprobe_csi_rx_checksum(const uint8_t *data, size_t len)
{
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < len; i++) {
        hash ^= data[i];
        hash *= 16777619U;
    }
    return hash;
}

static bool IRAM_ATTR hbprobe_csi_rx_get_new_trans(esp_cam_ctlr_handle_t handle,
                                                   esp_cam_ctlr_trans_t *trans,
                                                   void *user_data)
{
    (void)handle;
    esp_cam_ctlr_trans_t *next = (esp_cam_ctlr_trans_t *)user_data;
    trans->buffer = next->buffer;
    trans->buflen = next->buflen;
    portENTER_CRITICAL_ISR(&s_status_lock);
    s_status.new_trans_count++;
    portEXIT_CRITICAL_ISR(&s_status_lock);
    return false;
}

static bool IRAM_ATTR hbprobe_csi_rx_trans_finished(esp_cam_ctlr_handle_t handle,
                                                    esp_cam_ctlr_trans_t *trans,
                                                    void *user_data)
{
    (void)handle;
    (void)user_data;
    TaskHandle_t wait_task;
    portENTER_CRITICAL_ISR(&s_status_lock);
    s_status.trans_done_count++;
    if (trans != NULL) {
        s_status.last_received_size = (uint32_t)trans->received_size;
    }
    wait_task = s_wait_task;
    portEXIT_CRITICAL_ISR(&s_status_lock);

    BaseType_t higher_priority_task_woken = pdFALSE;
    if (wait_task != NULL) {
        vTaskNotifyGiveFromISR(wait_task, &higher_priority_task_woken);
    }
    return higher_priority_task_woken == pdTRUE;
}

// Finished buffers are recycled immediately. This measures CSI-to-PSRAM DMA
// capture sustainability, not the backlog capacity of a downstream consumer.
static bool IRAM_ATTR hbprobe_csi_rx_stress_get_new_trans(esp_cam_ctlr_handle_t handle,
                                                          esp_cam_ctlr_trans_t *trans,
                                                          void *user_data)
{
    (void)handle;
    hbprobe_csi_rx_stress_ring_t *ring = (hbprobe_csi_rx_stress_ring_t *)user_data;
    uint8_t *buffer = NULL;

    portENTER_CRITICAL_ISR(&s_status_lock);
    s_status.new_trans_count++;
    for (uint32_t offset = 0; offset < ring->buffer_count; offset++) {
        const uint32_t index = (ring->next_buffer + offset) % ring->buffer_count;
        if (ring->in_use[index] == 0U) {
            ring->in_use[index] = 1U;
            ring->next_buffer = (index + 1U) % ring->buffer_count;
            ring->buffers_in_use++;
            buffer = ring->buffers[index];
            s_stress_status.ring_buffers_in_use = ring->buffers_in_use;
            if (ring->buffers_in_use > s_stress_status.ring_high_watermark) {
                s_stress_status.ring_high_watermark = ring->buffers_in_use;
            }
            break;
        }
    }
    if (buffer == NULL) {
        s_stress_status.buffer_starvation_count++;
        s_stress_status.dropped_frame_count++;
    }
    portEXIT_CRITICAL_ISR(&s_status_lock);

    if (buffer != NULL) {
        trans->buffer = buffer;
        trans->buflen = ring->frame_bytes;
    }
    return false;
}

static bool IRAM_ATTR hbprobe_csi_rx_stress_trans_finished(esp_cam_ctlr_handle_t handle,
                                                           esp_cam_ctlr_trans_t *trans,
                                                           void *user_data)
{
    (void)handle;
    hbprobe_csi_rx_stress_ring_t *ring = (hbprobe_csi_rx_stress_ring_t *)user_data;
    bool matched = false;
    uint32_t received = 0;
    if (trans != NULL) {
        received = (uint32_t)trans->received_size;
    }

    portENTER_CRITICAL_ISR(&s_status_lock);
    s_status.trans_done_count++;
    if (trans != NULL) {
        for (uint32_t index = 0; index < ring->buffer_count; index++) {
            if (ring->buffers[index] == trans->buffer && ring->in_use[index] != 0U) {
                ring->in_use[index] = 0U;
                if (ring->buffers_in_use > 0U) {
                    ring->buffers_in_use--;
                }
                matched = true;
                break;
            }
        }
    }
    s_stress_status.ring_buffers_in_use = ring->buffers_in_use;
    s_status.last_received_size = received;
    s_stress_status.last_received_size = received;
    if (matched && received == ring->frame_bytes) {
        s_status.completed_count++;
        s_stress_status.completed_frames++;
        s_stress_status.completed_bytes += received;
    } else {
        s_stress_status.dropped_frame_count++;
    }
    portEXIT_CRITICAL_ISR(&s_status_lock);
    return false;
}

static esp_err_t hbprobe_csi_rx_stress_ring_alloc(hbprobe_csi_rx_stress_ring_t *ring,
                                                   uint32_t buffer_count,
                                                   size_t frame_bytes)
{
    memset(ring, 0, sizeof(*ring));
    ring->buffer_count = buffer_count;
    ring->frame_bytes = frame_bytes;
    for (uint32_t index = 0; index < buffer_count; index++) {
        ring->buffers[index] = heap_caps_aligned_calloc(HBPROBE_CSI_RX_BUFFER_ALIGNMENT,
                                                        1, frame_bytes,
                                                        MALLOC_CAP_SPIRAM |
                                                        MALLOC_CAP_8BIT);
        if (ring->buffers[index] == NULL) {
            for (uint32_t allocated = 0; allocated < index; allocated++) {
                heap_caps_free(ring->buffers[allocated]);
                ring->buffers[allocated] = NULL;
            }
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

static void hbprobe_csi_rx_stress_ring_free(hbprobe_csi_rx_stress_ring_t *ring)
{
    for (uint32_t index = 0; index < ring->buffer_count; index++) {
        heap_caps_free(ring->buffers[index]);
        ring->buffers[index] = NULL;
    }
}

static esp_err_t hbprobe_csi_rx_acquire_ldo(esp_ldo_channel_handle_t *ldo)
{
    const esp_ldo_channel_config_t ldo_config = {
        .chan_id = HBPROBE_CSI_RX_LDO_CHANNEL,
        .voltage_mv = HBPROBE_CSI_RX_LDO_MV,
    };
    esp_err_t ret = esp_ldo_acquire_channel(&ldo_config, ldo);
    portENTER_CRITICAL(&s_status_lock);
    s_status.ldo_acquired = ret == ESP_OK ? 1U : 0U;
    portEXIT_CRITICAL(&s_status_lock);
    return ret;
}

static void hbprobe_csi_rx_release_ldo(esp_ldo_channel_handle_t ldo)
{
    if (ldo != NULL) {
        (void)esp_ldo_release_channel(ldo);
    }
    portENTER_CRITICAL(&s_status_lock);
    s_status.ldo_acquired = 0;
    portEXIT_CRITICAL(&s_status_lock);
}

static void hbprobe_csi_rx_task(void *arg)
{
    (void)arg;
    hbprobe_csi_rx_config_t config;
    portENTER_CRITICAL(&s_status_lock);
    config = s_config;
    s_status.start_count++;
    s_status.completed_count = 0;
    s_status.timeout_count = 0;
    s_status.error_count = 0;
    s_status.new_trans_count = 0;
    s_status.trans_done_count = 0;
    s_status.last_received_size = 0;
    s_status.checksum = 0;
    s_status.first_word = 0;
    s_status.elapsed_us = 0;
    s_status.alloc_bytes = hbprobe_csi_rx_frame_bytes(&config);
    hbprobe_csi_rx_clear_hw_diag_locked();
    portEXIT_CRITICAL(&s_status_lock);

    hbprobe_csi_rx_set_state(HBPROBE_CSI_RX_STATE_RUNNING, ESP_OK);

    const int64_t start_us = esp_timer_get_time();
    const size_t frame_bytes = hbprobe_csi_rx_frame_bytes(&config);
    uint8_t *frame_buffer = heap_caps_aligned_calloc(HBPROBE_CSI_RX_BUFFER_ALIGNMENT, 1,
                                                     frame_bytes,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA |
                                                     MALLOC_CAP_8BIT);
    if (frame_buffer == NULL) {
        frame_buffer = heap_caps_aligned_calloc(HBPROBE_CSI_RX_BUFFER_ALIGNMENT, 1,
                                                frame_bytes,
                                                MALLOC_CAP_SPIRAM |
                                                MALLOC_CAP_8BIT);
    }
    if (frame_buffer == NULL) {
        ESP_LOGE(TAG, "CSI RX buffer alloc failed: %u bytes", (unsigned)frame_bytes);
        portENTER_CRITICAL(&s_status_lock);
        s_status.error_count++;
        portEXIT_CRITICAL(&s_status_lock);
        hbprobe_csi_rx_set_state(HBPROBE_CSI_RX_STATE_ERROR, ESP_ERR_NO_MEM);
        portENTER_CRITICAL(&s_status_lock);
        s_task = NULL;
        portEXIT_CRITICAL(&s_status_lock);
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_SMOKE);
        vTaskDelete(NULL);
        return;
    }

    esp_ldo_channel_handle_t ldo = NULL;
    esp_cam_ctlr_handle_t cam = NULL;
    isp_proc_handle_t isp = NULL;
    esp_err_t ret = hbprobe_csi_rx_acquire_ldo(&ldo);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "MIPI CSI LDO acquire failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    esp_cam_ctlr_csi_config_t csi_config = {
        .ctlr_id = (int)config.ctlr_id,
        .h_res = config.h_res,
        .v_res = config.v_res,
        .lane_bit_rate_mbps = (int)config.lane_bit_rate_mbps,
        .input_data_color_type = CAM_CTLR_COLOR_RAW8,
        .output_data_color_type = CAM_CTLR_COLOR_RAW8,
        .data_lane_num = (uint8_t)config.data_lane_num,
        .queue_items = (int)config.queue_items,
        .bk_buffer_dis = 1,
        .clk_src = config.phy_clk_25m ? MIPI_CSI_PHY_CLK_SRC_PLL_F25M :
                                       MIPI_CSI_PHY_CLK_SRC_PLL_F20M,
    };
    ret = esp_cam_new_csi_ctlr(&csi_config, &cam);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_cam_new_csi_ctlr failed: %s", esp_err_to_name(ret));
        goto fail;
    }
    uint32_t trm_hsfreq = 0;
    const bool trm_hsfreq_valid = hbprobe_csi_rx_trm_hsfreq(config.lane_bit_rate_mbps, &trm_hsfreq);
    bool verify_late_phy_override = false;
    if (config.hsfreq_override_valid) {
        if (!trm_hsfreq_valid || config.hsfreq_override != trm_hsfreq) {
            hbprobe_csi_rx_phy_write_test_code(0x44, (uint8_t)((config.hsfreq_override & 0x3FU) << 1));
            verify_late_phy_override = true;
        }
        portENTER_CRITICAL(&s_status_lock);
        s_status.csi_phy_hsfreq_applied = config.hsfreq_override & 0x3FU;
        portEXIT_CRITICAL(&s_status_lock);
    }
    hbprobe_csi_rx_apply_bridge_geometry(&config);
    hbprobe_csi_rx_sample_hw_diag(verify_late_phy_override);

    esp_cam_ctlr_trans_t trans = {
        .buffer = frame_buffer,
        .buflen = frame_bytes,
    };
    const esp_cam_ctlr_evt_cbs_t cbs = {
        .on_get_new_trans = hbprobe_csi_rx_get_new_trans,
        .on_trans_finished = hbprobe_csi_rx_trans_finished,
    };
    ret = esp_cam_ctlr_register_event_callbacks(cam, &cbs, &trans);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "register CSI callbacks failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    ret = hbprobe_csi_rx_create_isp_clock_workaround(&config, &isp);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "create RAW8 ISP bypass failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    hbprobe_csi_rx_apply_bridge_geometry(&config);

    ret = esp_cam_ctlr_enable(cam);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "CSI enable failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    (void)ulTaskNotifyTake(pdTRUE, 0);
    portENTER_CRITICAL(&s_status_lock);
    s_wait_task = xTaskGetCurrentTaskHandle();
    const bool stop_before_start = s_stop_requested;
    portEXIT_CRITICAL(&s_status_lock);

    ret = stop_before_start ? ESP_ERR_INVALID_STATE : esp_cam_ctlr_start(cam);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "CSI start failed: %s", esp_err_to_name(ret));
        (void)esp_cam_ctlr_disable(cam);
        portENTER_CRITICAL(&s_status_lock);
        s_wait_task = NULL;
        portEXIT_CRITICAL(&s_status_lock);
        goto fail;
    }
    hbprobe_csi_rx_sample_hw_diag(false);

    ret = esp_cam_ctlr_receive(cam, &trans, config.timeout_ms);
    if (ret == ESP_OK) {
        const TickType_t wait_ticks = pdMS_TO_TICKS(config.timeout_ms);
        const TickType_t wait_start = xTaskGetTickCount();
        while (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(HBPROBE_CSI_RX_DIAG_POLL_MS)) == 0) {
            hbprobe_csi_rx_sample_hw_diag(false);
            if ((xTaskGetTickCount() - wait_start) >= wait_ticks) {
                if (ulTaskNotifyTake(pdTRUE, 0) == 0) {
                    ret = ESP_ERR_TIMEOUT;
                }
                break;
            }
        }
        portENTER_CRITICAL(&s_status_lock);
        const bool stopped = s_stop_requested;
        portEXIT_CRITICAL(&s_status_lock);
        if (stopped) {
            ret = ESP_ERR_INVALID_STATE;
        }
    }
    hbprobe_csi_rx_sample_hw_diag(false);
    (void)esp_cam_ctlr_stop(cam);
    (void)esp_cam_ctlr_disable(cam);
    hbprobe_csi_rx_sample_hw_diag(false);
    portENTER_CRITICAL(&s_status_lock);
    s_wait_task = NULL;
    portEXIT_CRITICAL(&s_status_lock);

    uint32_t received_from_callback;
    portENTER_CRITICAL(&s_status_lock);
    received_from_callback = s_status.last_received_size;
    portEXIT_CRITICAL(&s_status_lock);

    const size_t received = received_from_callback <= frame_bytes ? received_from_callback : frame_bytes;
    if (received > 0) {
        (void)esp_cache_msync(frame_buffer, received,
                              ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                                  ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    } else if (ret == ESP_OK) {
        ret = ESP_ERR_INVALID_RESPONSE;
    }

    portENTER_CRITICAL(&s_status_lock);
    s_status.last_received_size = (uint32_t)received;
    s_status.elapsed_us = (uint32_t)(esp_timer_get_time() - start_us);
    if (received >= sizeof(uint32_t)) {
        uint32_t first_word;
        memcpy(&first_word, frame_buffer, sizeof(first_word));
        s_status.first_word = first_word;
    }
    s_status.checksum = received > 0 ? hbprobe_csi_rx_checksum(frame_buffer, received) : 0;
    if (ret == ESP_OK && received > 0) {
        s_status.completed_count++;
    } else if (ret == ESP_ERR_TIMEOUT) {
        s_status.timeout_count++;
    } else {
        s_status.error_count++;
    }
    portEXIT_CRITICAL(&s_status_lock);

fail:
    if (cam != NULL) {
        hbprobe_csi_rx_sample_hw_diag(false);
        (void)esp_cam_ctlr_del(cam);
    }
    if (isp != NULL) {
        (void)esp_isp_del_processor(isp);
    }
    hbprobe_csi_rx_release_ldo(ldo);
    heap_caps_free(frame_buffer);

    if (ret == ESP_OK || ret == ESP_ERR_TIMEOUT) {
        hbprobe_csi_rx_set_state(HBPROBE_CSI_RX_STATE_DONE, ret);
    } else {
        portENTER_CRITICAL(&s_status_lock);
        s_status.error_count++;
        s_status.elapsed_us = (uint32_t)(esp_timer_get_time() - start_us);
        portEXIT_CRITICAL(&s_status_lock);
        hbprobe_csi_rx_set_state(HBPROBE_CSI_RX_STATE_ERROR, ret);
    }
    ESP_LOGI(TAG, "CSI RX smoke done: err=%s received=%" PRIu32 " timeout=%" PRIu32,
             esp_err_to_name(ret), s_status.last_received_size, s_status.timeout_count);
    portENTER_CRITICAL(&s_status_lock);
    s_task = NULL;
    portEXIT_CRITICAL(&s_status_lock);
    hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_SMOKE);
    vTaskDelete(NULL);
}

static void hbprobe_csi_rx_stress_task(void *arg)
{
    (void)arg;
    hbprobe_csi_rx_config_t config;
    portENTER_CRITICAL(&s_status_lock);
    config = s_config;
    s_stress_start_us = 0;
    s_stress_discard_clear_requested = false;
    s_stress_discard_clear_available = true;
    s_status.start_count++;
    s_status.completed_count = 0;
    s_status.timeout_count = 0;
    s_status.error_count = 0;
    s_status.new_trans_count = 0;
    s_status.trans_done_count = 0;
    s_status.last_received_size = 0;
    s_status.checksum = 0;
    s_status.first_word = 0;
    s_status.elapsed_us = 0;
    s_status.alloc_bytes = 0;
    hbprobe_csi_rx_clear_hw_diag_locked();
    s_stress_status = (hbprobe_csi_rx_stress_status_t) {
        .magic = HBPROBE_CSI_RX_STRESS_STATUS_MAGIC,
        .version = HBPROBE_CSI_RX_STRESS_STATUS_VERSION,
        .state = HBPROBE_CSI_RX_STATE_RUNNING,
        .active = 1,
        .last_error = ESP_OK,
        .ring_buffer_count = config.stress_buffer_count,
    };
    portEXIT_CRITICAL(&s_status_lock);

    hbprobe_csi_rx_set_state(HBPROBE_CSI_RX_STATE_RUNNING, ESP_OK);

    const size_t frame_bytes = hbprobe_csi_rx_frame_bytes(&config);
    hbprobe_csi_rx_stress_ring_t ring;
    esp_err_t ret = hbprobe_csi_rx_stress_ring_alloc(&ring,
                                                      config.stress_buffer_count,
                                                      frame_bytes);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "CSI RX stress ring alloc failed: %" PRIu32 " x %u bytes",
                 config.stress_buffer_count, (unsigned)frame_bytes);
        goto finish;
    }

    const uint64_t ring_alloc_bytes = (uint64_t)config.stress_buffer_count * frame_bytes;
    portENTER_CRITICAL(&s_status_lock);
    s_status.alloc_bytes = ring_alloc_bytes > UINT32_MAX ? UINT32_MAX :
                           (uint32_t)ring_alloc_bytes;
    s_stress_status.alloc_bytes = ring_alloc_bytes;
    portEXIT_CRITICAL(&s_status_lock);

    esp_ldo_channel_handle_t ldo = NULL;
    esp_cam_ctlr_handle_t cam = NULL;
    isp_proc_handle_t isp = NULL;
    bool cam_enabled = false;
    bool cam_started = false;

    ret = hbprobe_csi_rx_acquire_ldo(&ldo);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "MIPI CSI LDO acquire failed for stress: %s", esp_err_to_name(ret));
        goto cleanup;
    }

    esp_cam_ctlr_csi_config_t csi_config = {
        .ctlr_id = (int)config.ctlr_id,
        .h_res = config.h_res,
        .v_res = config.v_res,
        .lane_bit_rate_mbps = (int)config.lane_bit_rate_mbps,
        .input_data_color_type = CAM_CTLR_COLOR_RAW8,
        .output_data_color_type = CAM_CTLR_COLOR_RAW8,
        .data_lane_num = (uint8_t)config.data_lane_num,
        .queue_items = (int)config.queue_items,
        .bk_buffer_dis = 0,
        .clk_src = config.phy_clk_25m ? MIPI_CSI_PHY_CLK_SRC_PLL_F25M :
                                       MIPI_CSI_PHY_CLK_SRC_PLL_F20M,
    };
    ret = esp_cam_new_csi_ctlr(&csi_config, &cam);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_cam_new_csi_ctlr failed for stress: %s", esp_err_to_name(ret));
        goto cleanup;
    }

    uint32_t trm_hsfreq = 0;
    const bool trm_hsfreq_valid = hbprobe_csi_rx_trm_hsfreq(config.lane_bit_rate_mbps,
                                                            &trm_hsfreq);
    bool verify_late_phy_override = false;
    if (config.hsfreq_override_valid) {
        if (!trm_hsfreq_valid || config.hsfreq_override != trm_hsfreq) {
            hbprobe_csi_rx_phy_write_test_code(0x44,
                                               (uint8_t)((config.hsfreq_override & 0x3FU) << 1));
            verify_late_phy_override = true;
        }
        portENTER_CRITICAL(&s_status_lock);
        s_status.csi_phy_hsfreq_applied = config.hsfreq_override & 0x3FU;
        portEXIT_CRITICAL(&s_status_lock);
    }
    hbprobe_csi_rx_apply_bridge_geometry(&config);
    hbprobe_csi_rx_sample_hw_diag(verify_late_phy_override);

    const esp_cam_ctlr_evt_cbs_t cbs = {
        .on_get_new_trans = hbprobe_csi_rx_stress_get_new_trans,
        .on_trans_finished = hbprobe_csi_rx_stress_trans_finished,
    };
    ret = esp_cam_ctlr_register_event_callbacks(cam, &cbs, &ring);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "register CSI stress callbacks failed: %s", esp_err_to_name(ret));
        goto cleanup;
    }

    ret = hbprobe_csi_rx_create_isp_clock_workaround(&config, &isp);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "create RAW8 ISP bypass failed for stress: %s", esp_err_to_name(ret));
        goto cleanup;
    }

    hbprobe_csi_rx_apply_bridge_geometry(&config);
    ret = esp_cam_ctlr_enable(cam);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "CSI stress enable failed: %s", esp_err_to_name(ret));
        goto cleanup;
    }
    cam_enabled = true;

    (void)ulTaskNotifyTake(pdTRUE, 0);
    portENTER_CRITICAL(&s_status_lock);
    s_wait_task = xTaskGetCurrentTaskHandle();
    const bool stop_before_start = s_stop_requested;
    portEXIT_CRITICAL(&s_status_lock);

    if (!stop_before_start) {
        ret = esp_cam_ctlr_start(cam);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "CSI stress start failed: %s", esp_err_to_name(ret));
            goto cleanup;
        }
        cam_started = true;
        portENTER_CRITICAL(&s_status_lock);
        s_stress_start_us = esp_timer_get_time();
        portEXIT_CRITICAL(&s_status_lock);
        hbprobe_csi_rx_sample_hw_diag(false);

        for (;;) {
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(HBPROBE_CSI_RX_STRESS_POLL_MS));
            portENTER_CRITICAL(&s_status_lock);
            const bool stopped = s_stop_requested;
            const bool clear_discard = s_stress_discard_clear_requested;
            s_stress_discard_clear_requested = false;
            hbprobe_csi_rx_update_stress_time_locked(esp_timer_get_time());
            portEXIT_CRITICAL(&s_status_lock);
            if (clear_discard) {
                // Drain all other diagnostics into the software OR-latches before
                // excluding the known receiver-start discard event.
                hbprobe_csi_rx_sample_hw_diag(false);
                MIPI_CSI_BRIDGE.int_clr.val = 1U << 2;
                portENTER_CRITICAL(&s_status_lock);
                s_status.csi_brg_int_raw &= ~(1U << 2);
                s_status.csi_brg_int_st &= ~(1U << 2);
                s_stress_status.startup_discard_clear_count++;
                portEXIT_CRITICAL(&s_status_lock);
            } else {
                hbprobe_csi_rx_sample_hw_diag(false);
            }
            if (stopped) {
                break;
            }
        }
    }
    ret = ESP_OK;

cleanup:
    if (cam_started) {
        hbprobe_csi_rx_sample_hw_diag(false);
        (void)esp_cam_ctlr_stop(cam);
        cam_started = false;
    }
    if (cam_enabled) {
        (void)esp_cam_ctlr_disable(cam);
        cam_enabled = false;
    }
    if (cam != NULL) {
        hbprobe_csi_rx_sample_hw_diag(false);
        (void)esp_cam_ctlr_del(cam);
    }
    if (isp != NULL) {
        (void)esp_isp_del_processor(isp);
    }
    hbprobe_csi_rx_release_ldo(ldo);
    portENTER_CRITICAL(&s_status_lock);
    s_wait_task = NULL;
    portEXIT_CRITICAL(&s_status_lock);
    hbprobe_csi_rx_stress_ring_free(&ring);

finish:
    portENTER_CRITICAL(&s_status_lock);
    hbprobe_csi_rx_update_stress_time_locked(esp_timer_get_time());
    s_stress_status.active = 0;
    s_stress_status.last_error = ret;
    s_stress_status.state = ret == ESP_OK ? HBPROBE_CSI_RX_STATE_DONE :
                                           HBPROBE_CSI_RX_STATE_ERROR;
    s_stress_status.ring_buffers_in_use = 0;
    if (ret != ESP_OK) {
        s_status.error_count++;
    }
    portEXIT_CRITICAL(&s_status_lock);
    hbprobe_csi_rx_set_state(ret == ESP_OK ? HBPROBE_CSI_RX_STATE_DONE :
                                            HBPROBE_CSI_RX_STATE_ERROR,
                             ret);
    ESP_LOGI(TAG, "CSI RX stress done: err=%s frames=%" PRIu64
             " bytes=%" PRIu64 " drops=%" PRIu64,
             esp_err_to_name(ret), s_stress_status.completed_frames,
             s_stress_status.completed_bytes, s_stress_status.dropped_frame_count);
    portENTER_CRITICAL(&s_status_lock);
    s_task = NULL;
    portEXIT_CRITICAL(&s_status_lock);
    hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_SMOKE);
    vTaskDelete(NULL);
}

static esp_err_t hbprobe_csi_rx_apply_config(uint32_t lane_bit_rate_mbps,
                                             uint32_t data_lane_num,
                                             uint32_t h_res,
                                             uint32_t v_res,
                                             uint32_t stress_buffer_count)
{
    if (s_task != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (data_lane_num < 1U || data_lane_num > 2U ||
        lane_bit_rate_mbps < 80U || lane_bit_rate_mbps > 1500U ||
        h_res < 8U || h_res > HBPROBE_CSI_RX_MAX_H_RES || (h_res % 8U) != 0U ||
        v_res < 1U || v_res > HBPROBE_CSI_RX_MAX_V_RES ||
        stress_buffer_count < HBPROBE_CSI_RX_MIN_STRESS_BUFFERS ||
        stress_buffer_count > HBPROBE_CSI_RX_MAX_STRESS_BUFFERS) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint64_t frame_bytes = (uint64_t)h_res * v_res;
    if (frame_bytes == 0 || frame_bytes > UINT32_MAX ||
        (frame_bytes % HBPROBE_CSI_RX_BUFFER_ALIGNMENT) != 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t hsfreq_override_valid;
    uint32_t hsfreq_override;
    portENTER_CRITICAL(&s_status_lock);
    hsfreq_override_valid = s_config.hsfreq_override_valid;
    hsfreq_override = s_config.hsfreq_override;
    portEXIT_CRITICAL(&s_status_lock);

    hbprobe_csi_rx_config_t next = {
        .ctlr_id = HBPROBE_CSI_RX_DEFAULT_CTLR_ID,
        .lane_bit_rate_mbps = lane_bit_rate_mbps,
        .data_lane_num = data_lane_num,
        .h_res = h_res,
        .v_res = v_res,
        .timeout_ms = HBPROBE_CSI_RX_DEFAULT_TIMEOUT_MS,
        .queue_items = HBPROBE_CSI_RX_DEFAULT_QUEUE_ITEMS,
        .hsfreq_override_valid = hsfreq_override_valid,
        .hsfreq_override = hsfreq_override,
        .stress_buffer_count = stress_buffer_count,
    };

    portENTER_CRITICAL(&s_status_lock);
    s_config = next;
    s_status.ctlr_id = next.ctlr_id;
    s_status.lane_bit_rate_mbps = next.lane_bit_rate_mbps;
    s_status.data_lane_num = next.data_lane_num;
    s_status.h_res = next.h_res;
    s_status.v_res = next.v_res;
    s_status.frame_bytes = hbprobe_csi_rx_frame_bytes(&next);
    s_status.timeout_ms = next.timeout_ms;
    s_status.queue_items = next.queue_items;
    s_status.csi_phy_hsfreq_override_valid = next.hsfreq_override_valid;
    s_status.csi_phy_hsfreq_override = next.hsfreq_override;
    s_status.csi_phy_hsfreq_applied = 0xFFFFFFFFU;
    s_status.last_error = ESP_OK;
    s_status.state = HBPROBE_CSI_RX_STATE_IDLE;
    hbprobe_csi_rx_clear_hw_diag_locked();
    hbprobe_csi_rx_update_heap_status_locked();
    s_stress_start_us = 0;
    s_stress_status = (hbprobe_csi_rx_stress_status_t) {
        .magic = HBPROBE_CSI_RX_STRESS_STATUS_MAGIC,
        .version = HBPROBE_CSI_RX_STRESS_STATUS_VERSION,
        .state = HBPROBE_CSI_RX_STATE_IDLE,
        .ring_buffer_count = next.stress_buffer_count,
    };
    portEXIT_CRITICAL(&s_status_lock);

    return ESP_OK;
}

static esp_err_t hbprobe_csi_rx_configure(uint16_t w_value, uint16_t w_index)
{
    uint32_t lane_bit_rate_mbps = w_value & 0x0FFFU;
    uint32_t data_lane_num = (w_value >> 12) & 0x3U;
    uint32_t h_units = w_index & 0x00FFU;
    uint32_t v_res = (w_index >> 8) & 0x00FFU;

    if (lane_bit_rate_mbps == 0) {
        lane_bit_rate_mbps = HBPROBE_CSI_RX_DEFAULT_LANE_BIT_RATE_MBPS;
    }
    if (data_lane_num == 0) {
        data_lane_num = HBPROBE_CSI_RX_DEFAULT_DATA_LANES;
    }
    if (h_units == 0) {
        h_units = HBPROBE_CSI_RX_DEFAULT_H_RES / 8U;
    }
    if (v_res == 0) {
        v_res = HBPROBE_CSI_RX_DEFAULT_V_RES;
    }

    uint32_t stress_buffer_count;
    portENTER_CRITICAL(&s_status_lock);
    stress_buffer_count = s_config.stress_buffer_count;
    portEXIT_CRITICAL(&s_status_lock);
    return hbprobe_csi_rx_apply_config(lane_bit_rate_mbps, data_lane_num,
                                       h_units * 8U, v_res,
                                       stress_buffer_count);
}

static esp_err_t hbprobe_csi_rx_configure_extended(
    const hbprobe_csi_rx_ext_config_t *request)
{
    if (request->magic != HBPROBE_CSI_RX_EXT_CONFIG_MAGIC ||
        request->version != HBPROBE_CSI_RX_EXT_CONFIG_VERSION ||
        request->size != sizeof(*request)) {
        return ESP_ERR_INVALID_ARG;
    }
    return hbprobe_csi_rx_apply_config(request->lane_bit_rate_mbps,
                                       request->data_lane_num,
                                       request->h_res,
                                       request->v_res,
                                       request->stress_buffer_count);
}

static esp_err_t hbprobe_csi_rx_phy_debug(uint16_t w_value, uint16_t w_index)
{
    if (s_task != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint32_t enable_override = (w_value >> 15) & 0x1U;
    const uint32_t hsfreq = w_value & 0x3FU;
    const uint32_t phy_clk_25m = w_index & 0x1U;

    portENTER_CRITICAL(&s_status_lock);
    s_config.hsfreq_override_valid = enable_override;
    s_config.hsfreq_override = hsfreq;
    s_config.phy_clk_25m = phy_clk_25m;
    s_status.csi_phy_hsfreq_override_valid = enable_override;
    s_status.csi_phy_hsfreq_override = hsfreq;
    s_status.csi_phy_hsfreq_applied = 0xFFFFFFFFU;
    portEXIT_CRITICAL(&s_status_lock);

    return ESP_OK;
}

static esp_err_t hbprobe_csi_rx_start(uint16_t timeout_ms)
{
    if (s_task != NULL ||
        !hbprobe_csi_hw_owner_try_acquire(HBPROBE_CSI_HW_OWNER_SMOKE)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (timeout_ms == 0) {
        timeout_ms = HBPROBE_CSI_RX_DEFAULT_TIMEOUT_MS;
    }

    portENTER_CRITICAL(&s_status_lock);
    s_config.timeout_ms = timeout_ms;
    s_status.timeout_ms = timeout_ms;
    s_stop_requested = false;
    portEXIT_CRITICAL(&s_status_lock);

    BaseType_t ok = xTaskCreatePinnedToCore(hbprobe_csi_rx_task, "csi_rx_smoke",
                                            HBPROBE_CSI_RX_TASK_STACK_BYTES,
                                            NULL, HBPROBE_CSI_RX_TASK_PRIORITY,
                                            &s_task, 0);
    if (ok != pdPASS) {
        s_task = NULL;
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_SMOKE);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t hbprobe_csi_rx_stress_start(void)
{
    if (s_task != NULL ||
        !hbprobe_csi_hw_owner_try_acquire(HBPROBE_CSI_HW_OWNER_SMOKE)) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_status_lock);
    s_stop_requested = false;
    s_stress_status.state = HBPROBE_CSI_RX_STATE_RUNNING;
    s_stress_status.active = 1;
    s_stress_status.last_error = ESP_OK;
    s_stress_status.stop_requested = 0;
    portEXIT_CRITICAL(&s_status_lock);

    BaseType_t ok = xTaskCreatePinnedToCore(hbprobe_csi_rx_stress_task,
                                            "csi_rx_stress",
                                            HBPROBE_CSI_RX_TASK_STACK_BYTES,
                                            NULL, HBPROBE_CSI_RX_TASK_PRIORITY,
                                            &s_task, 0);
    if (ok != pdPASS) {
        portENTER_CRITICAL(&s_status_lock);
        s_task = NULL;
        s_stress_status.state = HBPROBE_CSI_RX_STATE_ERROR;
        s_stress_status.active = 0;
        s_stress_status.last_error = ESP_ERR_NO_MEM;
        portEXIT_CRITICAL(&s_status_lock);
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_SMOKE);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t hbprobe_csi_rx_stop(void)
{
    TaskHandle_t wait_task;
    portENTER_CRITICAL(&s_status_lock);
    s_status.stop_count++;
    s_stop_requested = true;
    if (s_stress_status.active != 0U) {
        s_stress_status.stop_requested = 1;
    }
    wait_task = s_wait_task;
    portEXIT_CRITICAL(&s_status_lock);
    if (wait_task != NULL) {
        xTaskNotifyGive(wait_task);
    }
    return ESP_OK;
}

static esp_err_t hbprobe_csi_rx_stress_clear_startup_discard(void)
{
    TaskHandle_t wait_task;
    portENTER_CRITICAL(&s_status_lock);
    if (s_task == NULL || s_stress_status.active == 0U ||
        s_stress_status.state != HBPROBE_CSI_RX_STATE_RUNNING ||
        s_stress_status.completed_frames == 0U ||
        !s_stress_discard_clear_available) {
        portEXIT_CRITICAL(&s_status_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_stress_discard_clear_available = false;
    s_stress_discard_clear_requested = true;
    wait_task = s_wait_task;
    portEXIT_CRITICAL(&s_status_lock);
    if (wait_task != NULL) {
        xTaskNotifyGive(wait_task);
    }
    return ESP_OK;
}

static void hbprobe_csi_rx_get_status(hbprobe_csi_rx_smoke_status_t *out)
{
    portENTER_CRITICAL(&s_status_lock);
    hbprobe_csi_rx_update_heap_status_locked();
    s_status.active = s_task != NULL ? 1U : 0U;
    *out = s_status;
    portEXIT_CRITICAL(&s_status_lock);
}

static void hbprobe_csi_rx_get_stress_status(hbprobe_csi_rx_stress_status_t *out)
{
    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_status_lock);
    if (s_stress_status.active != 0U) {
        hbprobe_csi_rx_update_stress_time_locked(now_us);
    }
    *out = s_stress_status;
    portEXIT_CRITICAL(&s_status_lock);
}

bool hbprobe_csi_rx_smoke_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                          tusb_control_request_t const *request)
{
    if (request->bRequest == HBPROBE_REQ_CSI_RX_EXT_CONFIG) {
        if (stage == CONTROL_STAGE_SETUP) {
            if (request->wLength != sizeof(s_ext_config_request)) {
                return false;
            }
            memset(&s_ext_config_request, 0, sizeof(s_ext_config_request));
            return tud_control_xfer(rhport, request, &s_ext_config_request,
                                    sizeof(s_ext_config_request));
        }
        if (stage == CONTROL_STAGE_DATA) {
            return hbprobe_csi_rx_configure_extended(&s_ext_config_request) == ESP_OK;
        }
        return true;
    }

    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }

    esp_err_t ret;
    switch (request->bRequest) {
    case HBPROBE_REQ_CSI_RX_SMOKE_CONFIG:
        ret = hbprobe_csi_rx_configure(request->wValue, request->wIndex);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_CSI_RX_SMOKE_START:
        ret = hbprobe_csi_rx_start(request->wValue);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_CSI_RX_SMOKE_STOP:
        ret = hbprobe_csi_rx_stop();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_CSI_RX_SMOKE_PHY_DEBUG:
        ret = hbprobe_csi_rx_phy_debug(request->wValue, request->wIndex);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_CSI_RX_STRESS_START:
        ret = hbprobe_csi_rx_stress_start();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_CSI_RX_STRESS_DISCARD_CLEAR:
        if (request->bmRequestType_bit.direction != TUSB_DIR_OUT ||
            request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_DEVICE ||
            request->wValue != 0U || request->wIndex != 0U ||
            request->wLength != 0U) {
            return false;
        }
        ret = hbprobe_csi_rx_stress_clear_startup_discard();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_CSI_RX_SMOKE_STATUS: {
        static hbprobe_csi_rx_smoke_status_t status;
        hbprobe_csi_rx_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_CSI_RX_STRESS_STATUS: {
        static hbprobe_csi_rx_stress_status_t status;
        hbprobe_csi_rx_get_stress_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    default:
        return false;
    }
}
