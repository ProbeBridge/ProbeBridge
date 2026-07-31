#include "hbprobe_csi_capture.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/isp.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_csi.h"
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/cam_ctlr_types.h"
#include "hbprobe_capture_ring.h"
#include "hbprobe_csi_hw_owner.h"
#include "hbprobe_fpga_spi.h"
#include "soc/mipi_csi_bridge_struct.h"
#include "soc/mipi_csi_host_struct.h"

#define HBPROBE_CSI_CAPTURE_CTLR_ID 0
#define HBPROBE_CSI_CAPTURE_QUEUE_ITEMS 1
#define HBPROBE_CSI_CAPTURE_LDO_CHANNEL 3
#define HBPROBE_CSI_CAPTURE_LDO_MV 2500
#define HBPROBE_CSI_CAPTURE_ALIGNMENT 64U
#define HBPROBE_CSI_CAPTURE_TASK_STACK_BYTES 6144U
#define HBPROBE_CSI_CAPTURE_TASK_PRIORITY 6U
#define HBPROBE_CSI_CAPTURE_TASK_CORE 1
// The FPGA register bridge oversamples SPI in its 50 MHz control domain.
// Hardware sweep: 10 MHz was error-free, while 11 MHz already showed read
// errors. Keep the shipped control rate below that boundary.
#define HBPROBE_CSI_CAPTURE_SPI_HZ 8000000U
#define HBPROBE_CSI_CAPTURE_WAIT_POLL_MS 50U
#define HBPROBE_CSI_CAPTURE_SPI_POLL_RETRIES 20U
#define HBPROBE_CSI_CAPTURE_CLEAR_STATUS_TIMEOUT_MS 10U
#define HBPROBE_CSI_CAPTURE_BRIDGE_ERROR_MASK 0x1fU

#define HBPROBE_FPGA_REG_CAPTURE_CTRL 0x04U
#define HBPROBE_FPGA_REG_CHANNEL_ENABLE_LO 0x05U
#define HBPROBE_FPGA_REG_CHANNEL_ENABLE_HI 0x06U
#define HBPROBE_FPGA_REG_INPUT_CTRL 0x07U
#define HBPROBE_FPGA_REG_TRIGGER_CTRL 0x18U
#define HBPROBE_FPGA_REG_TRIGGER_MASK_LO 0x19U
#define HBPROBE_FPGA_REG_TRIGGER_MASK_HI 0x1aU
#define HBPROBE_FPGA_REG_TRIGGER_VALUE_LO 0x1bU
#define HBPROBE_FPGA_REG_TRIGGER_VALUE_HI 0x1cU
#define HBPROBE_FPGA_REG_TRIGGER_STATUS 0x1dU
#define HBPROBE_FPGA_REG_PIPELINE_STATUS 0x20U
#define HBPROBE_FPGA_REG_TRIGGER_COMMAND 0x22U

#define HBPROBE_FPGA_TRIGGER_STATUS_ARMED (1U << 0)
#define HBPROBE_FPGA_TRIGGER_STATUS_FIRED (1U << 1)
#define HBPROBE_FPGA_TRIGGER_COMMAND_ARM (1U << 0)
#define HBPROBE_FPGA_TRIGGER_COMMAND_ACK (1U << 1)

typedef struct {
    hbprobe_csi_capture_config_t config;
    hbprobe_csi_capture_status_t status;
    hbprobe_csi_capture_manifest_t manifest;
    hbprobe_capture_ring_t ring;
    uint8_t *history_base;
    uint8_t *sacrificial_buffer;
    size_t history_bytes;
    TaskHandle_t task;
    bool stop_requested;
    bool callback_error;
    bool prefill_reached;
    bool prefill_notified;
    bool stop_notified;
    bool accept_trigger_irq;
    bool gpio_handler_installed;
    uint8_t fpga_pipeline_status;
} hbprobe_csi_capture_context_t;

static const char *TAG = "hbprobe_csi_capture";
static portMUX_TYPE s_capture_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_next_session_id = 1;
static hbprobe_csi_capture_context_t s_capture = {
    .status = {
        .magic = HBPROBE_CSI_CAPTURE_STATUS_MAGIC,
        .version = HBPROBE_CSI_CAPTURE_ABI_VERSION,
        .size = sizeof(hbprobe_csi_capture_status_t),
        .state = HBPROBE_CSI_CAPTURE_STATE_IDLE,
        .frame_bytes = HBPROBE_CSI_CAPTURE_FRAME_BYTES,
    },
};

static void IRAM_ATTR hbprobe_csi_capture_increment_u32(uint32_t *value)
{
    if (*value != UINT32_MAX) {
        (*value)++;
    }
}

static void hbprobe_csi_capture_set_state_locked(hbprobe_csi_capture_state_t state,
                                                  esp_err_t error)
{
    s_capture.status.state = state;
    s_capture.status.last_error = error;
}

static void hbprobe_csi_capture_refresh_status_locked(void)
{
    s_capture.status.ring_state_flags =
        s_capture.ring.state_flags |
        ((uint32_t)s_capture.fpga_pipeline_status <<
         HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_SHIFT);
    s_capture.status.next_submit_generation = s_capture.ring.next_submit_generation;
    s_capture.status.next_complete_generation = s_capture.ring.next_complete_generation;
    s_capture.status.history_end_generation = s_capture.ring.history_end_generation;
    s_capture.status.irq_anchor_generation = s_capture.ring.irq_anchor_generation;
    s_capture.status.stop_target_generation = s_capture.ring.stop_target_generation;
    s_capture.status.sacrificial_completed_frames =
        s_capture.ring.sacrificial_completed_frames;
    s_capture.status.invalid_completed_frames = s_capture.ring.invalid_completed_frames;
    s_capture.status.stop_race_history_frames = s_capture.ring.stop_race_history_frames;
    s_capture.status.prefill_ready = s_capture.prefill_reached ? 1U : 0U;
    s_capture.status.trigger_seen = s_capture.ring.trigger_seen ? 1U : 0U;
    s_capture.status.stop_target_reached = s_capture.ring.stop_target_reached ? 1U : 0U;
    s_capture.status.irq_count = s_capture.ring.irq_count;
}

static void hbprobe_csi_capture_note_spi_error(esp_err_t error)
{
    portENTER_CRITICAL(&s_capture_lock);
    hbprobe_csi_capture_increment_u32(&s_capture.status.spi_error_count);
    s_capture.status.last_error = error;
    portEXIT_CRITICAL(&s_capture_lock);
}

static esp_err_t hbprobe_csi_capture_reg_write(uint8_t address, uint8_t value)
{
    esp_err_t ret = hbprobe_fpga_spi_reg_write8(address, value);
    if (ret != ESP_OK) {
        hbprobe_csi_capture_note_spi_error(ret);
    }
    return ret;
}

static esp_err_t hbprobe_csi_capture_reg_read(uint8_t address, uint8_t *value)
{
    esp_err_t ret = hbprobe_fpga_spi_reg_read8(address, value);
    if (ret != ESP_OK) {
        hbprobe_csi_capture_note_spi_error(ret);
    }
    return ret;
}

static void hbprobe_csi_capture_note_pipeline_status(uint8_t status)
{
    if (status == 0U) {
        return;
    }
    portENTER_CRITICAL(&s_capture_lock);
    s_capture.fpga_pipeline_status |= status;
    s_capture.status.runtime_flags |=
        HBPROBE_CSI_CAPTURE_RUNTIME_FPGA_PIPELINE_ERROR;
    hbprobe_csi_capture_refresh_status_locked();
    portEXIT_CRITICAL(&s_capture_lock);
}

static esp_err_t hbprobe_csi_capture_wait_pipeline_clear(void)
{
    for (uint32_t elapsed_ms = 0;
         elapsed_ms <= HBPROBE_CSI_CAPTURE_CLEAR_STATUS_TIMEOUT_MS;
         elapsed_ms++) {
        uint8_t status = 0;
        esp_err_t ret = hbprobe_csi_capture_reg_read(
            HBPROBE_FPGA_REG_PIPELINE_STATUS, &status);
        if (ret != ESP_OK) {
            return ret;
        }
        if (status == 0U) {
            return ESP_OK;
        }
        if (elapsed_ms != HBPROBE_CSI_CAPTURE_CLEAR_STATUS_TIMEOUT_MS) {
            vTaskDelay(pdMS_TO_TICKS(1));
        } else {
            hbprobe_csi_capture_note_pipeline_status(status);
        }
    }
    return ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t hbprobe_csi_capture_snapshot_pipeline_status(void)
{
    uint8_t status = 0;
    esp_err_t ret = hbprobe_csi_capture_reg_read(
        HBPROBE_FPGA_REG_PIPELINE_STATUS, &status);
    if (ret == ESP_OK) {
        hbprobe_csi_capture_note_pipeline_status(status);
    }
    return ret;
}

static esp_err_t hbprobe_csi_capture_wait_trigger_clear(void)
{
    for (uint32_t retry = 0; retry < HBPROBE_CSI_CAPTURE_SPI_POLL_RETRIES; retry++) {
        uint8_t status = 0;
        esp_err_t ret = hbprobe_csi_capture_reg_read(HBPROBE_FPGA_REG_TRIGGER_STATUS,
                                                     &status);
        if (ret != ESP_OK) {
            return ret;
        }
        if ((status & (HBPROBE_FPGA_TRIGGER_STATUS_ARMED |
                       HBPROBE_FPGA_TRIGGER_STATUS_FIRED)) == 0U) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return ESP_ERR_TIMEOUT;
}

static esp_err_t hbprobe_csi_capture_configure_fpga(
    const hbprobe_csi_capture_config_t *config)
{
    esp_err_t ret = hbprobe_fpga_spi_config(HBPROBE_CSI_CAPTURE_SPI_HZ, 0);
    if (ret != ESP_OK) {
        hbprobe_csi_capture_note_spi_error(ret);
        return ret;
    }

    if ((ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_CAPTURE_CTRL, 0)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_COMMAND,
                                             HBPROBE_FPGA_TRIGGER_COMMAND_ACK)) != ESP_OK ||
        (ret = hbprobe_csi_capture_wait_trigger_clear()) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_CTRL, 0)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_CHANNEL_ENABLE_LO,
                                             (uint8_t)config->channel_enable)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_CHANNEL_ENABLE_HI, 0)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_INPUT_CTRL,
                                             (uint8_t)config->input_source_synthetic)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_MASK_LO,
                                             (uint8_t)config->trigger_mask)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_MASK_HI, 0)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_VALUE_LO,
                                             (uint8_t)config->trigger_value)) != ESP_OK ||
        (ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_VALUE_HI, 0)) != ESP_OK) {
        return ret;
    }

    const uint8_t trigger_ctrl = 1U | ((uint8_t)config->trigger_mode << 1);
    if ((ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_CTRL,
                                             trigger_ctrl)) != ESP_OK) {
        return ret;
    }

    const struct {
        uint8_t address;
        uint8_t expected;
    } readback[] = {
        {HBPROBE_FPGA_REG_CHANNEL_ENABLE_LO, (uint8_t)config->channel_enable},
        {HBPROBE_FPGA_REG_CHANNEL_ENABLE_HI, 0},
        {HBPROBE_FPGA_REG_INPUT_CTRL, (uint8_t)config->input_source_synthetic},
        {HBPROBE_FPGA_REG_TRIGGER_CTRL, trigger_ctrl},
        {HBPROBE_FPGA_REG_TRIGGER_MASK_LO, (uint8_t)config->trigger_mask},
        {HBPROBE_FPGA_REG_TRIGGER_MASK_HI, 0},
        {HBPROBE_FPGA_REG_TRIGGER_VALUE_LO, (uint8_t)config->trigger_value},
        {HBPROBE_FPGA_REG_TRIGGER_VALUE_HI, 0},
    };
    for (size_t i = 0; i < sizeof(readback) / sizeof(readback[0]); i++) {
        uint8_t value = 0;
        ret = hbprobe_csi_capture_reg_read(readback[i].address, &value);
        if (ret != ESP_OK) {
            return ret;
        }
        if (value != readback[i].expected) {
            portENTER_CRITICAL(&s_capture_lock);
            s_capture.status.runtime_flags |=
                HBPROBE_CSI_CAPTURE_RUNTIME_SPI_STATUS_MISMATCH;
            portEXIT_CRITICAL(&s_capture_lock);
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

static esp_err_t hbprobe_csi_capture_arm_fpga(void)
{
    esp_err_t ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_COMMAND,
                                                  HBPROBE_FPGA_TRIGGER_COMMAND_ARM);
    if (ret != ESP_OK) {
        return ret;
    }
    for (uint32_t retry = 0; retry < HBPROBE_CSI_CAPTURE_SPI_POLL_RETRIES; retry++) {
        uint8_t status = 0;
        ret = hbprobe_csi_capture_reg_read(HBPROBE_FPGA_REG_TRIGGER_STATUS, &status);
        if (ret != ESP_OK) {
            return ret;
        }
        if ((status & (HBPROBE_FPGA_TRIGGER_STATUS_ARMED |
                       HBPROBE_FPGA_TRIGGER_STATUS_FIRED)) != 0U) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return ESP_ERR_INVALID_RESPONSE;
}

static void hbprobe_csi_capture_phy_write_test_code(uint8_t code, uint8_t value)
{
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
    MIPI_CSI_HOST.phy_test_ctrl1.val = (1U << 16) | code;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 2;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
    MIPI_CSI_HOST.phy_test_ctrl1.val = value;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 2;
    MIPI_CSI_HOST.phy_test_ctrl0.val = 0;
}

static void hbprobe_csi_capture_apply_bridge_geometry(
    const hbprobe_csi_capture_config_t *config)
{
    MIPI_CSI_BRIDGE.frame_cfg.hadr_num = config->h_res / 8U;
    MIPI_CSI_BRIDGE.frame_cfg.vadr_num_check = 0;
    MIPI_CSI_BRIDGE.frame_cfg.has_hsync_e = 0;
}

static uint32_t hbprobe_csi_capture_popcount32(uint32_t value)
{
    uint32_t count = 0U;
    while (value != 0U) {
        value &= value - 1U;
        count++;
    }
    return count;
}

/* The CSI status registers are sticky indications, not event counters. */
static void hbprobe_csi_capture_snapshot_csi_errors(void)
{
    const uint32_t int_st_main = MIPI_CSI_HOST.int_st_main.val;
    const uint32_t int_st_phy_fatal = MIPI_CSI_HOST.int_st_phy_fatal.val;
    const uint32_t int_st_pkt_fatal = MIPI_CSI_HOST.int_st_pkt_fatal.val;
    const uint32_t int_st_phy = MIPI_CSI_HOST.int_st_phy.val;
    const uint32_t int_st_bndry = MIPI_CSI_HOST.int_st_bndry_frame_fatal.val;
    const uint32_t int_st_seq = MIPI_CSI_HOST.int_st_seq_frame_fatal.val;
    const uint32_t int_st_crc = MIPI_CSI_HOST.int_st_crc_frame_fatal.val;
    const uint32_t int_st_pld_crc = MIPI_CSI_HOST.int_st_pld_crc_fatal.val;
    const uint32_t int_st_data_id = MIPI_CSI_HOST.int_st_data_id.val;
    const uint32_t int_st_ecc = MIPI_CSI_HOST.int_st_ecc_corrected.val;
    const uint32_t bridge_int_raw = MIPI_CSI_BRIDGE.int_raw.val;

    portENTER_CRITICAL(&s_capture_lock);
    s_capture.status.csi_host_int_st_main |= int_st_main;
    s_capture.status.csi_host_int_st_phy_fatal |= int_st_phy_fatal;
    s_capture.status.csi_host_int_st_pkt_fatal |= int_st_pkt_fatal;
    s_capture.status.csi_host_int_st_phy |= int_st_phy;
    s_capture.status.csi_host_int_st_bndry_frame_fatal |= int_st_bndry;
    s_capture.status.csi_host_int_st_seq_frame_fatal |= int_st_seq;
    s_capture.status.csi_host_int_st_crc_frame_fatal |= int_st_crc;
    s_capture.status.csi_host_int_st_pld_crc_fatal |= int_st_pld_crc;
    s_capture.status.csi_host_int_st_data_id |= int_st_data_id;
    s_capture.status.csi_host_int_st_ecc_corrected |= int_st_ecc;
    s_capture.status.csi_bridge_int_raw |= bridge_int_raw;
    uint32_t indications = 0U;
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_phy_fatal);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_pkt_fatal);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_phy);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_bndry_frame_fatal);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_seq_frame_fatal);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_crc_frame_fatal);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_pld_crc_fatal);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_data_id);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_host_int_st_ecc_corrected);
    indications += hbprobe_csi_capture_popcount32(
        s_capture.status.csi_bridge_int_raw &
        HBPROBE_CSI_CAPTURE_BRIDGE_ERROR_MASK);
    s_capture.status.csi_error_indication_count = indications;
    if (indications != 0U) {
        s_capture.status.runtime_flags |=
            HBPROBE_CSI_CAPTURE_RUNTIME_CSI_ERROR_INDICATION;
    }
    portEXIT_CRITICAL(&s_capture_lock);
}

static esp_err_t hbprobe_csi_capture_create_isp(
    const hbprobe_csi_capture_config_t *config,
    isp_proc_handle_t *isp)
{
    const esp_isp_processor_cfg_t isp_config = {
        .clk_hz = 80000000,
        .input_data_source = ISP_INPUT_DATA_SOURCE_CSI,
        .input_data_color_type = ISP_COLOR_RAW8,
        .output_data_color_type = ISP_COLOR_RAW8,
        .has_line_start_packet = false,
        .has_line_end_packet = false,
        .h_res = config->h_res,
        .v_res = config->v_res,
        .flags.bypass_isp = 1,
    };
    return esp_isp_new_processor(&isp_config, isp);
}

static bool IRAM_ATTR hbprobe_csi_capture_get_new_trans(
    esp_cam_ctlr_handle_t handle,
    esp_cam_ctlr_trans_t *trans,
    void *user_data)
{
    (void)handle;
    (void)user_data;
    TaskHandle_t task = NULL;
    bool notify = false;

    portENTER_CRITICAL_ISR(&s_capture_lock);
    hbprobe_csi_capture_increment_u32(&s_capture.status.new_trans_count);
    hbprobe_capture_ring_request_t request =
        hbprobe_capture_ring_request_buffer(&s_capture.ring);
    if (!request.valid || s_capture.sacrificial_buffer == NULL ||
        s_capture.history_base == NULL) {
        s_capture.callback_error = true;
        hbprobe_csi_capture_increment_u32(&s_capture.status.vdma_error_count);
        notify = true;
    } else if (request.destination == HBPROBE_CAPTURE_RING_DEST_HISTORY) {
        trans->buffer = s_capture.history_base +
                        (size_t)request.slot_index * HBPROBE_CSI_CAPTURE_FRAME_BYTES;
        trans->buflen = HBPROBE_CSI_CAPTURE_FRAME_BYTES;
    } else {
        trans->buffer = s_capture.sacrificial_buffer;
        trans->buflen = HBPROBE_CSI_CAPTURE_FRAME_BYTES;
    }
    task = s_capture.task;
    portEXIT_CRITICAL_ISR(&s_capture_lock);

    BaseType_t higher_priority_task_woken = pdFALSE;
    if (notify && task != NULL) {
        vTaskNotifyGiveFromISR(task, &higher_priority_task_woken);
    }
    return higher_priority_task_woken == pdTRUE;
}

static bool IRAM_ATTR hbprobe_csi_capture_trans_finished(
    esp_cam_ctlr_handle_t handle,
    esp_cam_ctlr_trans_t *trans,
    void *user_data)
{
    (void)handle;
    (void)user_data;
    TaskHandle_t task = NULL;
    bool notify = false;
    bool completed = false;
    const uint32_t received = trans != NULL ? (uint32_t)trans->received_size : 0U;

    portENTER_CRITICAL_ISR(&s_capture_lock);
    hbprobe_csi_capture_increment_u32(&s_capture.status.trans_done_count);
    s_capture.status.last_received_size = received;

    hbprobe_capture_ring_destination_t destination =
        HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL;
    uint32_t slot = UINT32_MAX;
    bool pointer_valid = trans != NULL && trans->buffer != NULL;
    if (pointer_valid && trans->buffer == s_capture.sacrificial_buffer) {
        destination = HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL;
    } else if (pointer_valid && s_capture.history_base != NULL) {
        const uintptr_t pointer = (uintptr_t)trans->buffer;
        const uintptr_t base = (uintptr_t)s_capture.history_base;
        const uintptr_t end = base + s_capture.history_bytes;
        if (pointer >= base && pointer < end) {
            const uintptr_t offset = pointer - base;
            if ((offset % HBPROBE_CSI_CAPTURE_FRAME_BYTES) == 0U) {
                destination = HBPROBE_CAPTURE_RING_DEST_HISTORY;
                slot = (uint32_t)(offset / HBPROBE_CSI_CAPTURE_FRAME_BYTES);
            } else {
                pointer_valid = false;
            }
        } else {
            pointer_valid = false;
        }
    } else {
        pointer_valid = false;
    }

    if (pointer_valid) {
        completed = hbprobe_capture_ring_complete_frame(
            &s_capture.ring, destination, slot,
            received == HBPROBE_CSI_CAPTURE_FRAME_BYTES);
    }
    if (!pointer_valid || !completed || received != HBPROBE_CSI_CAPTURE_FRAME_BYTES) {
        s_capture.callback_error = true;
        hbprobe_csi_capture_increment_u32(&s_capture.status.vdma_error_count);
        notify = true;
    }

    if (!s_capture.prefill_notified &&
        hbprobe_capture_ring_ready_to_arm(&s_capture.ring)) {
        s_capture.prefill_reached = true;
        s_capture.prefill_notified = true;
        notify = true;
    }
    if (!s_capture.stop_notified && s_capture.ring.stop_target_reached) {
        s_capture.stop_notified = true;
        notify = true;
    }
    task = s_capture.task;
    portEXIT_CRITICAL_ISR(&s_capture_lock);

    BaseType_t higher_priority_task_woken = pdFALSE;
    if (notify && task != NULL) {
        vTaskNotifyGiveFromISR(task, &higher_priority_task_woken);
    }
    return higher_priority_task_woken == pdTRUE;
}

static void IRAM_ATTR hbprobe_csi_capture_gpio_isr(void *arg)
{
    (void)arg;
    TaskHandle_t task = NULL;
    bool notify = false;

    portENTER_CRITICAL_ISR(&s_capture_lock);
    if (s_capture.accept_trigger_irq) {
        const bool first = hbprobe_capture_ring_on_trigger_irq(&s_capture.ring);
        s_capture.status.runtime_flags |=
            HBPROBE_CSI_CAPTURE_RUNTIME_GPIO_IRQ_SEEN;
        if (first) {
            s_capture.status.state = HBPROBE_CSI_CAPTURE_STATE_TRIGGERED;
        }
        task = s_capture.task;
        notify = true;
    }
    portEXIT_CRITICAL_ISR(&s_capture_lock);

    BaseType_t higher_priority_task_woken = pdFALSE;
    if (notify && task != NULL) {
        vTaskNotifyGiveFromISR(task, &higher_priority_task_woken);
    }
    if (higher_priority_task_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static bool hbprobe_csi_capture_latch_gpio_level(void)
{
    if (gpio_get_level(HBPROBE_FPGA_SPI_IRQ_GPIO) == 0) {
        return false;
    }
    portENTER_CRITICAL(&s_capture_lock);
    bool first = false;
    if (s_capture.accept_trigger_irq && !s_capture.ring.trigger_seen) {
        first = hbprobe_capture_ring_on_trigger_irq(&s_capture.ring);
        s_capture.status.runtime_flags |=
            HBPROBE_CSI_CAPTURE_RUNTIME_GPIO_IRQ_SEEN;
        if (first) {
            s_capture.status.state = HBPROBE_CSI_CAPTURE_STATE_TRIGGERED;
        }
    }
    portEXIT_CRITICAL(&s_capture_lock);
    return first;
}

static esp_err_t hbprobe_csi_capture_install_gpio_isr(void)
{
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << HBPROBE_FPGA_SPI_IRQ_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    esp_err_t ret = gpio_config(&config);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }
    ret = gpio_isr_handler_add(HBPROBE_FPGA_SPI_IRQ_GPIO,
                               hbprobe_csi_capture_gpio_isr, NULL);
    if (ret == ESP_OK) {
        portENTER_CRITICAL(&s_capture_lock);
        s_capture.gpio_handler_installed = true;
        portEXIT_CRITICAL(&s_capture_lock);
    }
    return ret;
}

static void hbprobe_csi_capture_remove_gpio_isr(void)
{
    portENTER_CRITICAL(&s_capture_lock);
    const bool installed = s_capture.gpio_handler_installed;
    s_capture.gpio_handler_installed = false;
    s_capture.accept_trigger_irq = false;
    portEXIT_CRITICAL(&s_capture_lock);
    if (installed) {
        (void)gpio_intr_disable(HBPROBE_FPGA_SPI_IRQ_GPIO);
        (void)gpio_isr_handler_remove(HBPROBE_FPGA_SPI_IRQ_GPIO);
    }
}

static esp_err_t hbprobe_csi_capture_sync_export(
    const hbprobe_capture_ring_export_t *export_range)
{
    const int flags = ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                      ESP_CACHE_MSYNC_FLAG_INVALIDATE;
    esp_err_t ret = ESP_OK;
    if (export_range->first_span_frames != 0U) {
        ret = esp_cache_msync(
            s_capture.history_base +
                (size_t)export_range->first_slot * HBPROBE_CSI_CAPTURE_FRAME_BYTES,
            (size_t)export_range->first_span_frames * HBPROBE_CSI_CAPTURE_FRAME_BYTES,
            flags);
    }
    if (ret == ESP_OK && export_range->second_span_frames != 0U) {
        ret = esp_cache_msync(
            s_capture.history_base,
            (size_t)export_range->second_span_frames * HBPROBE_CSI_CAPTURE_FRAME_BYTES,
            flags);
    }
    if (ret != ESP_OK) {
        portENTER_CRITICAL(&s_capture_lock);
        hbprobe_csi_capture_increment_u32(
            &s_capture.status.cache_sync_error_count);
        s_capture.status.runtime_flags |=
            HBPROBE_CSI_CAPTURE_RUNTIME_CACHE_SYNC_FAILED;
        portEXIT_CRITICAL(&s_capture_lock);
    }
    return ret;
}

static void hbprobe_csi_capture_build_manifest_locked(
    const hbprobe_capture_ring_export_t *export_range)
{
    hbprobe_csi_capture_manifest_t *manifest = &s_capture.manifest;
    memset(manifest, 0, sizeof(*manifest));
    manifest->magic = HBPROBE_CSI_CAPTURE_MANIFEST_MAGIC;
    manifest->version = HBPROBE_CSI_CAPTURE_ABI_VERSION;
    manifest->size = sizeof(*manifest);
    manifest->state = HBPROBE_CSI_CAPTURE_STATE_FROZEN;
    manifest->session_id = s_capture.status.session_id;
    manifest->first_generation = export_range->first_generation;
    manifest->end_generation = export_range->end_generation;
    manifest->irq_anchor_generation = export_range->irq_anchor_generation;
    manifest->stop_target_generation = export_range->stop_target_generation;
    manifest->submitted_frames = s_capture.ring.next_submit_generation;
    manifest->completed_frames = s_capture.ring.next_complete_generation;
    manifest->frame_bytes = HBPROBE_CSI_CAPTURE_FRAME_BYTES;
    manifest->slot_count = s_capture.config.slot_count;
    manifest->frame_count = export_range->frame_count;
    manifest->first_slot = export_range->first_slot;
    manifest->first_span_frames = export_range->first_span_frames;
    manifest->second_span_frames = export_range->second_span_frames;
    manifest->flags = export_range->flags;
    if (s_capture.status.csi_error_indication_count != 0U ||
        s_capture.fpga_pipeline_status != 0U) {
        manifest->flags |= HBPROBE_CAPTURE_RING_EXPORT_DATA_INVALID;
    }
    manifest->ring_state_flags =
        s_capture.ring.state_flags |
        ((uint32_t)s_capture.fpga_pipeline_status <<
         HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_SHIFT);
    manifest->last_error = s_capture.status.last_error;
    manifest->lane_bit_rate_mbps = s_capture.config.lane_bit_rate_mbps;
    manifest->h_res = s_capture.config.h_res;
    manifest->v_res = s_capture.config.v_res;
    manifest->data_lane_num = s_capture.config.data_lane_num;
    manifest->channel_enable = s_capture.config.channel_enable;
    manifest->input_source_synthetic = s_capture.config.input_source_synthetic;
    manifest->trigger_mode = s_capture.config.trigger_mode;
    manifest->trigger_mask = s_capture.config.trigger_mask;
    manifest->trigger_value = s_capture.config.trigger_value;
    manifest->pre_trigger_frames = s_capture.config.pre_trigger_frames;
    manifest->prefill_frames = s_capture.config.prefill_frames;
    manifest->post_trigger_frames = s_capture.config.post_trigger_frames;
    manifest->stop_guard_frames = s_capture.config.stop_guard_frames;
    manifest->safety_slots = s_capture.config.safety_slots;
    manifest->trigger_seen = s_capture.ring.trigger_seen ? 1U : 0U;
    manifest->runtime_flags = s_capture.status.runtime_flags;

    s_capture.status.export_flags = manifest->flags;
    s_capture.status.export_frame_count = export_range->frame_count;
    s_capture.status.export_first_slot = export_range->first_slot;
    s_capture.status.export_first_span_frames = export_range->first_span_frames;
    s_capture.status.export_second_span_frames = export_range->second_span_frames;
}

static bool hbprobe_csi_capture_should_stop(bool *callback_error,
                                            bool *target_reached)
{
    portENTER_CRITICAL(&s_capture_lock);
    const bool stop = s_capture.stop_requested;
    *callback_error = s_capture.callback_error;
    *target_reached = s_capture.ring.stop_target_reached;
    portEXIT_CRITICAL(&s_capture_lock);
    return stop;
}

static void hbprobe_csi_capture_task(void *arg)
{
    (void)arg;
    hbprobe_csi_capture_config_t config;
    portENTER_CRITICAL(&s_capture_lock);
    s_capture.task = xTaskGetCurrentTaskHandle();
    config = s_capture.config;
    portEXIT_CRITICAL(&s_capture_lock);

    esp_err_t ret = ESP_OK;
    esp_ldo_channel_handle_t ldo = NULL;
    esp_cam_ctlr_handle_t cam = NULL;
    isp_proc_handle_t isp = NULL;
    bool cam_enabled = false;
    bool cam_started = false;
    bool fpga_configured = false;
    bool fpga_stream_started = false;
    bool session_streamed = false;
    hbprobe_capture_ring_export_t export_range = {0};

    const uint64_t history_bytes =
        (uint64_t)config.slot_count * HBPROBE_CSI_CAPTURE_FRAME_BYTES;
    s_capture.history_base = heap_caps_aligned_alloc(
        HBPROBE_CSI_CAPTURE_ALIGNMENT, (size_t)history_bytes,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    s_capture.sacrificial_buffer = heap_caps_aligned_alloc(
        HBPROBE_CSI_CAPTURE_ALIGNMENT, HBPROBE_CSI_CAPTURE_FRAME_BYTES,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (s_capture.history_base == NULL || s_capture.sacrificial_buffer == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    s_capture.history_bytes = (size_t)history_bytes;
    portENTER_CRITICAL(&s_capture_lock);
    s_capture.status.history_alloc_bytes = history_bytes;
    portEXIT_CRITICAL(&s_capture_lock);

    ret = hbprobe_csi_capture_configure_fpga(&config);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    fpga_configured = true;
    ret = hbprobe_csi_capture_install_gpio_isr();
    if (ret != ESP_OK) {
        goto cleanup;
    }

    const esp_ldo_channel_config_t ldo_config = {
        .chan_id = HBPROBE_CSI_CAPTURE_LDO_CHANNEL,
        .voltage_mv = HBPROBE_CSI_CAPTURE_LDO_MV,
    };
    ret = esp_ldo_acquire_channel(&ldo_config, &ldo);
    if (ret != ESP_OK) {
        goto cleanup;
    }

    const esp_cam_ctlr_csi_config_t csi_config = {
        .ctlr_id = HBPROBE_CSI_CAPTURE_CTLR_ID,
        .h_res = config.h_res,
        .v_res = config.v_res,
        .lane_bit_rate_mbps = (int)config.lane_bit_rate_mbps,
        .input_data_color_type = CAM_CTLR_COLOR_RAW8,
        .output_data_color_type = CAM_CTLR_COLOR_RAW8,
        .data_lane_num = (uint8_t)config.data_lane_num,
        .queue_items = HBPROBE_CSI_CAPTURE_QUEUE_ITEMS,
        .bk_buffer_dis = 1,
        .clk_src = config.phy_clk_25m ? MIPI_CSI_PHY_CLK_SRC_PLL_F25M :
                                       MIPI_CSI_PHY_CLK_SRC_PLL_F20M,
    };
    ret = esp_cam_new_csi_ctlr(&csi_config, &cam);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    if (config.hsfreq_override_valid) {
        hbprobe_csi_capture_phy_write_test_code(
            0x44, (uint8_t)((config.hsfreq_override & 0x3fU) << 1));
    }
    hbprobe_csi_capture_apply_bridge_geometry(&config);

    const esp_cam_ctlr_evt_cbs_t callbacks = {
        .on_get_new_trans = hbprobe_csi_capture_get_new_trans,
        .on_trans_finished = hbprobe_csi_capture_trans_finished,
    };
    ret = esp_cam_ctlr_register_event_callbacks(cam, &callbacks, &s_capture);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    ret = hbprobe_csi_capture_create_isp(&config, &isp);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    hbprobe_csi_capture_apply_bridge_geometry(&config);
    ret = esp_cam_ctlr_enable(cam);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    cam_enabled = true;

    (void)ulTaskNotifyTake(pdTRUE, 0);
    ret = esp_cam_ctlr_start(cam);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    cam_started = true;
    ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_CAPTURE_CTRL, 1);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    fpga_stream_started = true;
    session_streamed = true;
    ret = hbprobe_csi_capture_wait_pipeline_clear();
    if (ret != ESP_OK) {
        goto cleanup;
    }
    portENTER_CRITICAL(&s_capture_lock);
    hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_PREFILL, ESP_OK);
    portEXIT_CRITICAL(&s_capture_lock);

    for (;;) {
        bool callback_error = false;
        bool target_reached = false;
        const bool stopped = hbprobe_csi_capture_should_stop(&callback_error,
                                                             &target_reached);
        (void)target_reached;
        portENTER_CRITICAL(&s_capture_lock);
        const bool ready = s_capture.prefill_reached;
        portEXIT_CRITICAL(&s_capture_lock);
        if (callback_error) {
            ret = ESP_ERR_INVALID_RESPONSE;
            goto cleanup;
        }
        if (stopped) {
            goto freeze;
        }
        if (ready) {
            break;
        }
        (void)ulTaskNotifyTake(pdTRUE,
                               pdMS_TO_TICKS(HBPROBE_CSI_CAPTURE_WAIT_POLL_MS));
    }

    portENTER_CRITICAL(&s_capture_lock);
    s_capture.accept_trigger_irq = true;
    portEXIT_CRITICAL(&s_capture_lock);
    ret = hbprobe_csi_capture_arm_fpga();
    if (ret != ESP_OK) {
        portENTER_CRITICAL(&s_capture_lock);
        s_capture.accept_trigger_irq = false;
        portEXIT_CRITICAL(&s_capture_lock);
        goto cleanup;
    }
    (void)hbprobe_csi_capture_latch_gpio_level();
    portENTER_CRITICAL(&s_capture_lock);
    if (!s_capture.ring.trigger_seen) {
        hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_ARMED, ESP_OK);
    }
    portEXIT_CRITICAL(&s_capture_lock);

    const int64_t armed_at_us = esp_timer_get_time();
    for (;;) {
        bool callback_error = false;
        bool target_reached = false;
        const bool stopped = hbprobe_csi_capture_should_stop(&callback_error,
                                                             &target_reached);
        if (callback_error) {
            ret = ESP_ERR_INVALID_RESPONSE;
            goto cleanup;
        }
        if (stopped || target_reached) {
            break;
        }
        (void)hbprobe_csi_capture_latch_gpio_level();
        if (config.trigger_timeout_ms != 0U &&
            esp_timer_get_time() - armed_at_us >=
                (int64_t)config.trigger_timeout_ms * 1000) {
            ret = ESP_ERR_TIMEOUT;
            break;
        }
        (void)ulTaskNotifyTake(pdTRUE,
                               pdMS_TO_TICKS(HBPROBE_CSI_CAPTURE_WAIT_POLL_MS));
    }

freeze:
    portENTER_CRITICAL(&s_capture_lock);
    hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_STOPPING, ret);
    portEXIT_CRITICAL(&s_capture_lock);

cleanup:
    if (cam != NULL) {
        hbprobe_csi_capture_snapshot_csi_errors();
    }
    if (fpga_stream_started || fpga_configured) {
        esp_err_t stop_ret = hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_CAPTURE_CTRL, 0);
        if (ret == ESP_OK && stop_ret != ESP_OK) {
            ret = stop_ret;
        }
        fpga_stream_started = false;
    }
    if (fpga_configured) {
        esp_err_t status_ret = hbprobe_csi_capture_snapshot_pipeline_status();
        if (ret == ESP_OK && status_ret != ESP_OK) {
            ret = status_ret;
        }
    }
    if (cam_started) {
        esp_err_t stop_ret = esp_cam_ctlr_stop(cam);
        if (ret == ESP_OK && stop_ret != ESP_OK) {
            ret = stop_ret;
        }
        cam_started = false;
        hbprobe_csi_capture_snapshot_csi_errors();
    }
    if (cam_enabled) {
        esp_err_t disable_ret = esp_cam_ctlr_disable(cam);
        if (ret == ESP_OK && disable_ret != ESP_OK) {
            ret = disable_ret;
        }
        cam_enabled = false;
    }
    if (cam != NULL) {
        esp_err_t delete_ret = esp_cam_ctlr_del(cam);
        if (ret == ESP_OK && delete_ret != ESP_OK) {
            ret = delete_ret;
        }
    }
    if (isp != NULL) {
        esp_err_t delete_ret = esp_isp_del_processor(isp);
        if (ret == ESP_OK && delete_ret != ESP_OK) {
            ret = delete_ret;
        }
    }
    if (ldo != NULL) {
        esp_err_t release_ret = esp_ldo_release_channel(ldo);
        if (ret == ESP_OK && release_ret != ESP_OK) {
            ret = release_ret;
        }
    }
    hbprobe_csi_capture_remove_gpio_isr();

    uint8_t final_trigger_status = 0;
    if (session_streamed &&
        hbprobe_csi_capture_reg_read(HBPROBE_FPGA_REG_TRIGGER_STATUS,
                                     &final_trigger_status) == ESP_OK) {
        portENTER_CRITICAL(&s_capture_lock);
        const bool fpga_fired =
            (final_trigger_status & HBPROBE_FPGA_TRIGGER_STATUS_FIRED) != 0U;
        if (s_capture.ring.trigger_seen != fpga_fired) {
            s_capture.status.runtime_flags |=
                HBPROBE_CSI_CAPTURE_RUNTIME_SPI_STATUS_MISMATCH;
            s_capture.callback_error = true;
        }
        portEXIT_CRITICAL(&s_capture_lock);
    }
    if (session_streamed) {
        (void)hbprobe_csi_capture_reg_write(HBPROBE_FPGA_REG_TRIGGER_COMMAND,
                                            HBPROBE_FPGA_TRIGGER_COMMAND_ACK);
    }

    portENTER_CRITICAL(&s_capture_lock);
    const bool callback_error = s_capture.callback_error;
    const uint32_t fatal_ring_flags = s_capture.ring.state_flags &
        (HBPROBE_CAPTURE_RING_STATE_CAPACITY_SHORTFALL |
         HBPROBE_CAPTURE_RING_STATE_HISTORY_GAP |
         HBPROBE_CAPTURE_RING_STATE_BAD_COMPLETION |
         HBPROBE_CAPTURE_RING_STATE_INVALID_FRAME |
         HBPROBE_CAPTURE_RING_STATE_GENERATION_OVERFLOW);
    portEXIT_CRITICAL(&s_capture_lock);
    if (callback_error || fatal_ring_flags != 0U) {
        ret = ESP_ERR_INVALID_RESPONSE;
    }

    bool frozen = false;
    if (session_streamed && (ret == ESP_OK || ret == ESP_ERR_TIMEOUT) &&
        s_capture.history_base != NULL) {
        portENTER_CRITICAL(&s_capture_lock);
        const bool have_export =
            hbprobe_capture_ring_get_export(&s_capture.ring, &export_range);
        portEXIT_CRITICAL(&s_capture_lock);
        if (have_export) {
            esp_err_t sync_ret = hbprobe_csi_capture_sync_export(&export_range);
            if (sync_ret == ESP_OK) {
                portENTER_CRITICAL(&s_capture_lock);
                hbprobe_csi_capture_refresh_status_locked();
                hbprobe_csi_capture_build_manifest_locked(&export_range);
                hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_FROZEN,
                                                     ret);
                s_capture.manifest.last_error = ret;
                s_capture.manifest.state = HBPROBE_CSI_CAPTURE_STATE_FROZEN;
                frozen = true;
                portEXIT_CRITICAL(&s_capture_lock);
            } else {
                ret = sync_ret;
            }
        } else {
            ret = ESP_ERR_INVALID_STATE;
        }
    }

    heap_caps_free(s_capture.sacrificial_buffer);
    s_capture.sacrificial_buffer = NULL;
    if (!frozen) {
        heap_caps_free(s_capture.history_base);
        s_capture.history_base = NULL;
        s_capture.history_bytes = 0;
        portENTER_CRITICAL(&s_capture_lock);
        hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_ERROR, ret);
        portEXIT_CRITICAL(&s_capture_lock);
    }

    ESP_LOGI(TAG, "session=%" PRIu64 " done state=%s err=%s frames=%" PRIu64,
             s_capture.status.session_id, frozen ? "frozen" : "error",
             esp_err_to_name(ret), s_capture.ring.next_complete_generation);
    portENTER_CRITICAL(&s_capture_lock);
    hbprobe_csi_capture_refresh_status_locked();
    s_capture.task = NULL;
    portEXIT_CRITICAL(&s_capture_lock);
    hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_CAPTURE);
    vTaskDelete(NULL);
}

void hbprobe_csi_capture_default_config(hbprobe_csi_capture_config_t *config)
{
    if (config == NULL) {
        return;
    }
    *config = (hbprobe_csi_capture_config_t) {
        .magic = HBPROBE_CSI_CAPTURE_CONFIG_MAGIC,
        .version = HBPROBE_CSI_CAPTURE_ABI_VERSION,
        .size = sizeof(*config),
        .slot_count = 512,
        .pre_trigger_frames = 256,
        .prefill_frames = 260,
        .post_trigger_frames = 64,
        .stop_guard_frames = 4,
        .safety_slots = 2,
        .lane_bit_rate_mbps = 1000,
        .h_res = HBPROBE_CSI_CAPTURE_H_RES,
        .v_res = HBPROBE_CSI_CAPTURE_V_RES,
        .data_lane_num = 2,
        .input_source_synthetic = 1,
        .channel_enable = HBPROBE_CSI_CAPTURE_IMPLEMENTED_CHANNEL_MASK,
        .trigger_mode = HBPROBE_CSI_CAPTURE_TRIGGER_RISING,
        .trigger_mask = 0x01,
        .trigger_value = 0x01,
    };
}

esp_err_t hbprobe_csi_capture_start(const hbprobe_csi_capture_config_t *config)
{
    uint32_t config_errors = hbprobe_csi_capture_validate_config(config);
    if (config != NULL &&
        config->slot_count > SIZE_MAX / HBPROBE_CSI_CAPTURE_FRAME_BYTES) {
        config_errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_CAPACITY;
    }
    if (config_errors != 0U) {
        portENTER_CRITICAL(&s_capture_lock);
        if (s_capture.task == NULL &&
            s_capture.status.state == HBPROBE_CSI_CAPTURE_STATE_IDLE) {
            s_capture.status.config_errors = config_errors;
            s_capture.status.last_error = ESP_ERR_INVALID_ARG;
        }
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_ARG;
    }

    const hbprobe_capture_ring_config_t ring_config = {
        .slot_count = config->slot_count,
        .pre_trigger_frames = config->pre_trigger_frames,
        .prefill_frames = config->prefill_frames,
        .post_trigger_frames = config->post_trigger_frames,
        .stop_guard_frames = config->stop_guard_frames,
        .safety_slots = config->safety_slots,
    };

    portENTER_CRITICAL(&s_capture_lock);
    if (s_capture.task != NULL ||
        s_capture.status.state != HBPROBE_CSI_CAPTURE_STATE_IDLE) {
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_capture.manifest, 0, sizeof(s_capture.manifest));
    s_capture.config = *config;
    s_capture.stop_requested = false;
    s_capture.callback_error = false;
    s_capture.prefill_reached = false;
    s_capture.prefill_notified = false;
    s_capture.stop_notified = false;
    s_capture.accept_trigger_irq = false;
    s_capture.gpio_handler_installed = false;
    s_capture.fpga_pipeline_status = 0U;
    s_capture.history_base = NULL;
    s_capture.sacrificial_buffer = NULL;
    s_capture.history_bytes = 0;
    memset(&s_capture.status, 0, sizeof(s_capture.status));
    s_capture.status.magic = HBPROBE_CSI_CAPTURE_STATUS_MAGIC;
    s_capture.status.version = HBPROBE_CSI_CAPTURE_ABI_VERSION;
    s_capture.status.size = sizeof(s_capture.status);
    s_capture.status.state = HBPROBE_CSI_CAPTURE_STATE_STARTING;
    s_capture.status.config_errors = config_errors;
    s_capture.status.session_id = s_next_session_id++;
    s_capture.status.frame_bytes = HBPROBE_CSI_CAPTURE_FRAME_BYTES;
    s_capture.status.slot_count = config->slot_count;
    const bool ring_ok = hbprobe_capture_ring_init(&s_capture.ring, &ring_config);
    if (!ring_ok ||
        (s_capture.ring.state_flags &
         HBPROBE_CAPTURE_RING_STATE_CAPACITY_SHORTFALL) != 0U) {
        hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_IDLE,
                                             ESP_ERR_INVALID_ARG);
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_ARG;
    }
    if (hbprobe_capture_ring_ready_to_arm(&s_capture.ring)) {
        s_capture.prefill_reached = true;
        s_capture.prefill_notified = true;
    }
    portEXIT_CRITICAL(&s_capture_lock);

    if (!hbprobe_csi_hw_owner_try_acquire(HBPROBE_CSI_HW_OWNER_CAPTURE)) {
        portENTER_CRITICAL(&s_capture_lock);
        hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_IDLE,
                                             ESP_ERR_INVALID_STATE);
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_STATE;
    }

    TaskHandle_t task = NULL;
    BaseType_t ok = xTaskCreatePinnedToCore(
        hbprobe_csi_capture_task, "csi_capture",
        HBPROBE_CSI_CAPTURE_TASK_STACK_BYTES, NULL,
        HBPROBE_CSI_CAPTURE_TASK_PRIORITY, &task,
        HBPROBE_CSI_CAPTURE_TASK_CORE);
    if (ok != pdPASS) {
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_CAPTURE);
        portENTER_CRITICAL(&s_capture_lock);
        hbprobe_csi_capture_set_state_locked(HBPROBE_CSI_CAPTURE_STATE_IDLE,
                                             ESP_ERR_NO_MEM);
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&s_capture_lock);
    if (s_capture.status.state == HBPROBE_CSI_CAPTURE_STATE_STARTING &&
        s_capture.task == NULL) {
        s_capture.task = task;
    }
    portEXIT_CRITICAL(&s_capture_lock);
    return ESP_OK;
}

esp_err_t hbprobe_csi_capture_request_stop(void)
{
    TaskHandle_t task;
    portENTER_CRITICAL(&s_capture_lock);
    task = s_capture.task;
    if (task == NULL) {
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_capture.stop_requested = true;
    s_capture.status.runtime_flags |=
        HBPROBE_CSI_CAPTURE_RUNTIME_STOP_REQUESTED;
    xTaskNotifyGive(task);
    portEXIT_CRITICAL(&s_capture_lock);
    return ESP_OK;
}

esp_err_t hbprobe_csi_capture_discard(void)
{
    uint8_t *history;
    uint8_t *sacrificial;
    portENTER_CRITICAL(&s_capture_lock);
    if (s_capture.task != NULL ||
        (s_capture.status.state != HBPROBE_CSI_CAPTURE_STATE_FROZEN &&
         s_capture.status.state != HBPROBE_CSI_CAPTURE_STATE_ERROR &&
         s_capture.status.state != HBPROBE_CSI_CAPTURE_STATE_IDLE)) {
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_STATE;
    }
    history = s_capture.history_base;
    sacrificial = s_capture.sacrificial_buffer;
    s_capture.history_base = NULL;
    s_capture.sacrificial_buffer = NULL;
    s_capture.history_bytes = 0;
    s_capture.fpga_pipeline_status = 0U;
    memset(&s_capture.manifest, 0, sizeof(s_capture.manifest));
    memset(&s_capture.ring, 0, sizeof(s_capture.ring));
    memset(&s_capture.status, 0, sizeof(s_capture.status));
    s_capture.status.magic = HBPROBE_CSI_CAPTURE_STATUS_MAGIC;
    s_capture.status.version = HBPROBE_CSI_CAPTURE_ABI_VERSION;
    s_capture.status.size = sizeof(s_capture.status);
    s_capture.status.state = HBPROBE_CSI_CAPTURE_STATE_IDLE;
    s_capture.status.frame_bytes = HBPROBE_CSI_CAPTURE_FRAME_BYTES;
    portEXIT_CRITICAL(&s_capture_lock);

    heap_caps_free(sacrificial);
    heap_caps_free(history);
    return ESP_OK;
}

void hbprobe_csi_capture_get_status(hbprobe_csi_capture_status_t *status)
{
    if (status == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_capture_lock);
    hbprobe_csi_capture_refresh_status_locked();
    *status = s_capture.status;
    portEXIT_CRITICAL(&s_capture_lock);
    status->gpio_irq_level = gpio_get_level(HBPROBE_FPGA_SPI_IRQ_GPIO) ? 1U : 0U;
}

esp_err_t hbprobe_csi_capture_get_manifest(hbprobe_csi_capture_manifest_t *manifest)
{
    if (manifest == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&s_capture_lock);
    if (s_capture.status.state != HBPROBE_CSI_CAPTURE_STATE_FROZEN ||
        s_capture.history_base == NULL) {
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_STATE;
    }
    *manifest = s_capture.manifest;
    portEXIT_CRITICAL(&s_capture_lock);
    return ESP_OK;
}

esp_err_t hbprobe_csi_capture_get_chunk(uint32_t frame_offset, uint32_t max_frames,
                                        hbprobe_csi_capture_chunk_t *chunk,
                                        const uint8_t **data)
{
    if (chunk == NULL || data == NULL || max_frames == 0U || max_frames > 4U) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&s_capture_lock);
    if (s_capture.status.state != HBPROBE_CSI_CAPTURE_STATE_FROZEN ||
        s_capture.history_base == NULL) {
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_INVALID_STATE;
    }
    hbprobe_capture_ring_export_t export_range;
    hbprobe_capture_ring_export_chunk_t export_chunk;
    const bool have_range = hbprobe_capture_ring_get_export(&s_capture.ring,
                                                             &export_range);
    const bool have_chunk = have_range && hbprobe_capture_ring_get_export_chunk(
        &s_capture.ring, &export_range, frame_offset, max_frames, &export_chunk);
    if (!have_chunk) {
        portEXIT_CRITICAL(&s_capture_lock);
        return ESP_ERR_NOT_FOUND;
    }
    *chunk = (hbprobe_csi_capture_chunk_t) {
        .first_generation = export_chunk.first_generation,
        .frame_offset = frame_offset,
        .first_slot = export_chunk.first_slot,
        .frame_count = export_chunk.frame_count,
        .byte_count = export_chunk.frame_count * HBPROBE_CSI_CAPTURE_FRAME_BYTES,
    };
    *data = s_capture.history_base +
            (size_t)export_chunk.first_slot * HBPROBE_CSI_CAPTURE_FRAME_BYTES;
    portEXIT_CRITICAL(&s_capture_lock);
    return ESP_OK;
}
