#include "hbprobe_dsi_tx.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/mipi_dsi_hal.h"
#include "hal/mipi_dsi_brg_ll.h"
#include "hal/mipi_dsi_host_ll.h"

#include "hbprobe_csi_hw_owner.h"
#include "hbprobe_dap.h"
#include "hbprobe_dsi_fpga_safety.h"
#include "hbprobe_dsi_payload.h"
#include "hbprobe_fpga_spi.h"
#include "hbprobe_usb.h"

#define DSI_LDO_CHANNEL              3
#define DSI_LDO_VOLTAGE_MV           2500
#define DSI_DATA_LANES               2
#define DSI_FPGA_SPI_CLOCK_HZ        5000000U
#define DSI_FPGA_ID                  HBPROBE_DSI_FPGA_ID
#define DSI_FPGA_SMOKE_VERSION       HBPROBE_DSI_FPGA_SMOKE_VERSION
#define DSI_FPGA_VERSION_MAX         HBPROBE_DSI_FPGA_VERSION_MAX
#define DSI_FPGA_REG_CONTROL         0x02U
#define DSI_FPGA_REG_STATUS          0x03U
#define DSI_FPGA_REG_LP              0x05U
#define DSI_FPGA_REG_BYTE_COUNT      0x08U
#define DSI_FPGA_REG_HS_ENTRY        0x10U
#define DSI_FPGA_REG_B8_LANE0        0x12U
#define DSI_FPGA_REG_B8_LANE1        0x14U
#define DSI_FPGA_REG_TERM            0x28U
#define DSI_FPGA_CONTROL_ARM         0x01U
#define DSI_FPGA_CONTROL_CLEAR       0x02U
#define DSI_FPGA_CONTROL_FORCE       0x04U
#define DSI_FPGA_CONTROL_RELEASE     0x10U
#define DSI_FPGA_STATUS_ALIVE        HBPROBE_DSI_FPGA_STATUS_ALIVE
#define DSI_FPGA_STATUS_BYTECLK_SEEN 0x02U
#define DSI_FPGA_STATUS_HS_ACTIVE    HBPROBE_DSI_FPGA_STATUS_HS_ACTIVE
#define DSI_FPGA_STATUS_CAPTURE_ACTIVE 0x10U
#define DSI_FPGA_STATUS_CAPTURE_DONE 0x20U
#define DSI_FPGA_STATUS_READ_SAFE    0x80U
#define DSI_FPGA_TRACE_STATE_MASK    0xb0U
#define DSI_FPGA_TRACE_STATE_READY   0xa0U
#define DSI_FPGA_TERM_ACTIVE         0x03U
#define DSI_FPGA_TERM_RELEASE_HELD   HBPROBE_DSI_FPGA_TERM_RELEASE_HELD
#define DSI_CAPTURE_TIMEOUT_MS       50U
#define DSI_TRACE_WORDS              512U
#define DSI_FPGA_ARM_ATTEMPTS        3U
#define DSI_FPGA_ARM_SETTLE_MS       2U
#define DSI_LINK_START_ATTEMPTS      3U
#define DSI_ASYNC_STOP_ATTEMPTS      3U
#define DSI_ASYNC_STOP_RETRY_MS      10U
#define DSI_LIFECYCLE_TASK_STACK     4096U
#define DSI_LIFECYCLE_TASK_PRIORITY  5U
#define DSI_LIFECYCLE_TASK_CORE      1U
#define DSI_PHY_HSFREQRANGE_REG      0x44U
#define DSI_PHY_HSFREQRANGE_MASK     0x3fU
#define DSI_PHY_OVERRIDE_ENABLE      0x8000U
#define DSI_PHY_LDO_MIN_MV           2250U
#define DSI_PHY_LDO_MAX_MV           2750U

#define DSI_SMOKE_LANE_MBPS          80U
#define DSI_SMOKE_PCLK_KHZ           4000U
#define DSI_SMOKE_H_ACTIVE           64U
#define DSI_SMOKE_V_ACTIVE           16U
#define DSI_SMOKE_HBACK              8U
#define DSI_SMOKE_HSYNC              4U
#define DSI_SMOKE_HFRONT             8U

static const char *TAG = "hbprobe_dsi_tx";

_Static_assert(sizeof(hbprobe_dsi_tx_config_t) == 28U,
               "DSI TX config USB ABI changed");
_Static_assert(sizeof(hbprobe_dsi_tx_status_t) == 108U,
               "DSI TX status USB ABI changed");
_Static_assert(sizeof(hbprobe_dsi_tx_stats_t) == 112U,
               "DSI TX stats USB ABI changed");

static esp_ldo_channel_handle_t s_dsi_ldo;
static esp_lcd_dsi_bus_handle_t s_dsi_bus;
static esp_lcd_panel_handle_t s_dsi_panel;
static void *s_frame_buffer;
static bool s_owner_held;
static bool s_payload_running;
static bool s_fpga_release_required;
static bool s_fpga_spi_session_held;
static SemaphoreHandle_t s_lifecycle_lock;
static TaskHandle_t s_lifecycle_task;
static hbprobe_dsi_tx_config_t s_config;
static hbprobe_dsi_tx_config_t s_pending_config;
static hbprobe_dsi_tx_status_t s_status;
static bool s_phy_hsfreq_override_valid;
static uint8_t s_phy_hsfreq_override;
static uint16_t s_phy_ldo_voltage_mv = DSI_LDO_VOLTAGE_MV;

static esp_err_t fpga_read_safety(uint8_t *id, uint8_t *version,
                                  uint8_t *status, uint8_t *lp,
                                  uint8_t *term);
static void status_store_safety(uint8_t id, uint8_t version,
                                uint8_t status, uint8_t lp, uint8_t term);
static esp_err_t fpga_release_and_hold_termination(void);
static esp_err_t stop_internal(bool preserve_error);

static bool lifecycle_lock_take(void)
{
    return s_lifecycle_lock != NULL &&
           xSemaphoreTake(s_lifecycle_lock, portMAX_DELAY) == pdTRUE;
}

static void lifecycle_lock_give(void)
{
    xSemaphoreGive(s_lifecycle_lock);
}

static esp_err_t fpga_spi_session_open(void)
{
    const esp_err_t ret = hbprobe_fpga_spi_config(DSI_FPGA_SPI_CLOCK_HZ, 0U);
    if (ret == ESP_OK) {
        s_fpga_spi_session_held = true;
    }
    return ret;
}

static esp_err_t fpga_spi_session_close(void)
{
    const esp_err_t ret = hbprobe_fpga_spi_release();
    if (ret == ESP_OK) {
        s_fpga_spi_session_held = false;
    }
    return ret;
}

static void fpga_startup_cleanup(void)
{
    esp_err_t ret = fpga_spi_session_open();
    if (ret != ESP_OK) {
        ESP_LOGD(TAG, "startup cleanup SPI unavailable: %s",
                 esp_err_to_name(ret));
        goto out;
    }

    uint8_t id = 0;
    uint8_t version = 0;
    ret = hbprobe_fpga_spi_reg_read8(0x00U, &id);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(0x01U, &version);
    }
    s_status.fpga_id = id;
    s_status.fpga_version = version;
    if (ret != ESP_OK) {
        ESP_LOGD(TAG, "startup cleanup FPGA probe failed: %s",
                 esp_err_to_name(ret));
        goto out;
    }
    if (!hbprobe_dsi_fpga_image_recognized(id, version)) {
        goto out;
    }

    uint8_t status = 0;
    uint8_t lp = 0;
    uint8_t term = 0;
    ret = fpga_read_safety(&id, &version, &status, &lp, &term);
    status_store_safety(id, version, status, lp, term);
    if (ret != ESP_OK) {
        s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
        s_status.last_error = ret;
        ESP_LOGW(TAG, "recognized DSI FPGA safety read failed: %s",
                 esp_err_to_name(ret));
        goto out;
    }
    if (!hbprobe_dsi_fpga_startup_release_required(id, version,
                                                    status, term)) {
        if ((status & DSI_FPGA_STATUS_ALIVE) == 0U) {
            s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
            s_status.last_error = ESP_ERR_INVALID_STATE;
            ESP_LOGW(TAG, "recognized DSI FPGA is not alive; startup cleanup "
                          "skipped: version=%02x status=%02x term=%02x",
                     version, status, term);
        }
        goto out;
    }

    s_fpga_release_required = true;
    ret = fpga_release_and_hold_termination();
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "released stale DSI FPGA state after MCU restart: "
                      "version=%02x old_status=%02x old_term=%02x",
                 version, status, term);
        goto out;
    }

    s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
    s_status.last_error = ret;
    ESP_LOGW(TAG, "startup DSI FPGA release failed: %s",
             esp_err_to_name(ret));

out: {
    const esp_err_t release_ret = fpga_spi_session_close();
    if (release_ret != ESP_OK) {
        s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
        s_status.last_error = release_ret;
        ESP_LOGW(TAG, "startup FPGA SPI release failed: %s",
                 esp_err_to_name(release_ret));
    }
}
}

static bool uses_smoke_trace_profile(uint32_t mode)
{
    return mode == HBPROBE_DSI_TX_MODE_BER_VERTICAL ||
           mode == HBPROBE_DSI_TX_MODE_RAW_TRACE;
}

static void effective_config(hbprobe_dsi_tx_config_t *config)
{
    *config = s_config;
    if (uses_smoke_trace_profile(config->mode)) {
        config->lane_mbps = DSI_SMOKE_LANE_MBPS;
        config->pclk_khz = DSI_SMOKE_PCLK_KHZ;
        config->h_active = DSI_SMOKE_H_ACTIVE;
        config->v_active = DSI_SMOKE_V_ACTIVE;
    }
}

static bool trace_ready(uint8_t status)
{
    return (status & DSI_FPGA_TRACE_STATE_MASK) ==
           DSI_FPGA_TRACE_STATE_READY;
}

static esp_err_t fpga_read_u16(uint8_t address, uint16_t *value)
{
    uint8_t low = 0;
    uint8_t high = 0;
    esp_err_t ret = hbprobe_fpga_spi_reg_read8(address, &low);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8((uint8_t)(address + 1U), &high);
    }
    if (ret == ESP_OK) {
        *value = (uint16_t)low | ((uint16_t)high << 8);
    }
    return ret;
}

static esp_err_t fpga_read_u24(uint8_t address, uint32_t *value)
{
    uint8_t bytes[3] = {0};
    esp_err_t ret = ESP_OK;
    for (size_t i = 0; i < sizeof(bytes) && ret == ESP_OK; i++) {
        ret = hbprobe_fpga_spi_reg_read8((uint8_t)(address + i), &bytes[i]);
    }
    if (ret == ESP_OK) {
        *value = (uint32_t)bytes[0] |
                 ((uint32_t)bytes[1] << 8) |
                 ((uint32_t)bytes[2] << 16);
    }
    return ret;
}

static esp_err_t fpga_read_safety(uint8_t *id, uint8_t *version,
                                  uint8_t *status, uint8_t *lp,
                                  uint8_t *term)
{
    esp_err_t ret = hbprobe_fpga_spi_reg_read8(0x00U, id);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(0x01U, version);
    }
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_STATUS, status);
    }
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_LP, lp);
    }
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_TERM, term);
    }
    return ret;
}

static void status_store_safety(uint8_t id, uint8_t version,
                                uint8_t status, uint8_t lp, uint8_t term)
{
    s_status.fpga_id = id;
    s_status.fpga_version = version;
    s_status.fpga_status = status;
    s_status.fpga_lp = lp;
    s_status.fpga_term = term;
}

static esp_err_t fpga_prepare_for_start(uint8_t minimum_version,
                                        uint8_t maximum_version,
                                        uint8_t *actual_version)
{
    esp_err_t ret = fpga_spi_session_open();
    if (ret != ESP_OK) {
        return ret;
    }

    uint8_t id = 0;
    uint8_t version = 0;
    uint8_t status = 0;
    uint8_t lp = 0;
    uint8_t term = 0;
    ret = fpga_read_safety(&id, &version, &status, &lp, &term);
    status_store_safety(id, version, status, lp, term);
    if (ret != ESP_OK) {
        return ret;
    }
    if (id != DSI_FPGA_ID || version < minimum_version ||
        version > maximum_version ||
        (status & DSI_FPGA_STATUS_ALIVE) == 0U ||
        (status & DSI_FPGA_STATUS_HS_ACTIVE) != 0U ||
        (term != 0U && term != DSI_FPGA_TERM_RELEASE_HELD)) {
        ESP_LOGW(TAG, "pre-arm safety rejected: id=%02x version=%02x "
                      "expected=%02x..%02x status=%02x lp=%02x term=%02x",
                 id, version, minimum_version, maximum_version,
                 status, lp, term);
        return ESP_ERR_INVALID_STATE;
    }
    if ((status & DSI_FPGA_STATUS_CAPTURE_ACTIVE) != 0U) {
        ESP_LOGW(TAG, "pre-arm capture is still active: status=%02x term=%02x",
                 status, term);
    }
    ESP_LOGD(TAG, "pre-arm LP sample: lp=%02x", lp);

    for (uint32_t attempt = 0; attempt < DSI_FPGA_ARM_ATTEMPTS; attempt++) {
        if (attempt != 0U) {
            ret = fpga_release_and_hold_termination();
            if (ret != ESP_OK) {
                return ret;
            }
        }

        ret = hbprobe_fpga_spi_reg_write8(DSI_FPGA_REG_CONTROL,
                                          DSI_FPGA_CONTROL_CLEAR);
        if (ret == ESP_OK) {
            s_fpga_release_required = true;
            ret = hbprobe_fpga_spi_reg_write8(DSI_FPGA_REG_CONTROL,
                                              DSI_FPGA_CONTROL_ARM);
        }
        if (ret != ESP_OK) {
            return ret;
        }

        vTaskDelay(pdMS_TO_TICKS(DSI_FPGA_ARM_SETTLE_MS));
        ret = fpga_read_safety(&id, &version, &status, &lp, &term);
        status_store_safety(id, version, status, lp, term);
        if (ret != ESP_OK) {
            return ret;
        }
        if (id != DSI_FPGA_ID || version < minimum_version ||
            version > maximum_version ||
            (status & DSI_FPGA_STATUS_ALIVE) == 0U) {
            return ESP_ERR_INVALID_STATE;
        }
        if ((status & DSI_FPGA_STATUS_HS_ACTIVE) == 0U && term == 0U) {
            if (actual_version != NULL) {
                *actual_version = version;
            }
            return ESP_OK;
        }
        ESP_LOGW(TAG, "arm attempt %" PRIu32
                      " entered HS/termination: status=%02x lp=%02x term=%02x",
                 attempt + 1U, status, lp, term);
    }

    ret = fpga_release_and_hold_termination();
    return ret == ESP_OK ? ESP_ERR_INVALID_STATE : ret;
}

static esp_err_t fpga_release_and_hold_termination(void)
{
    uint8_t id = 0;
    uint8_t version = 0;
    esp_err_t ret = hbprobe_fpga_spi_reg_read8(0x00U, &id);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(0x01U, &version);
    }
    if (ret != ESP_OK) {
        return ret;
    }
    if (id != DSI_FPGA_ID || version < DSI_FPGA_SMOKE_VERSION ||
        version > DSI_FPGA_VERSION_MAX) {
        return ESP_ERR_INVALID_STATE;
    }

    ret = hbprobe_fpga_spi_reg_write8(DSI_FPGA_REG_CONTROL,
                                      DSI_FPGA_CONTROL_RELEASE);
    if (ret != ESP_OK) {
        return ret;
    }
    vTaskDelay(pdMS_TO_TICKS(1));

    uint8_t status = 0;
    uint8_t term = 0;
    ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_TERM, &term);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_STATUS, &status);
    }
    s_status.fpga_id = id;
    s_status.fpga_version = version;
    s_status.fpga_status = status;
    s_status.fpga_term = term;
    if (ret != ESP_OK) {
        return ret;
    }
    if ((status & DSI_FPGA_STATUS_HS_ACTIVE) != 0U ||
        term != DSI_FPGA_TERM_RELEASE_HELD) {
        return ESP_ERR_INVALID_STATE;
    }
    s_fpga_release_required = false;
    return ESP_OK;
}

static esp_err_t fpga_check_natural_entry(uint32_t *byte_count)
{
    uint8_t status = 0;
    uint8_t term = 0;
    uint16_t hs_entry_count = 0;
    uint16_t b8_lane0_count = 0;
    uint16_t b8_lane1_count = 0;
    esp_err_t ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_STATUS, &status);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_TERM, &term);
    }
    if (ret == ESP_OK) {
        ret = fpga_read_u16(DSI_FPGA_REG_HS_ENTRY, &hs_entry_count);
    }
    if (ret == ESP_OK) {
        ret = fpga_read_u16(DSI_FPGA_REG_B8_LANE0, &b8_lane0_count);
    }
    if (ret == ESP_OK) {
        ret = fpga_read_u16(DSI_FPGA_REG_B8_LANE1, &b8_lane1_count);
    }
    if (ret == ESP_OK) {
        ret = fpga_read_u24(DSI_FPGA_REG_BYTE_COUNT, byte_count);
    }
    s_status.fpga_status = status;
    s_status.fpga_term = term;
    if (ret != ESP_OK) {
        return ret;
    }
    if ((status & DSI_FPGA_STATUS_HS_ACTIVE) == 0U ||
        (status & DSI_FPGA_STATUS_BYTECLK_SEEN) == 0U ||
        term != DSI_FPGA_TERM_ACTIVE || hs_entry_count == 0U ||
        b8_lane0_count == 0U || b8_lane1_count == 0U) {
        ESP_LOGW(TAG, "natural HS entry invalid: status=%02x term=%02x "
                      "entries=%u b8=%u/%u bytes=%" PRIu32,
                 status, term, (unsigned)hs_entry_count,
                 (unsigned)b8_lane0_count, (unsigned)b8_lane1_count,
                 *byte_count);
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static esp_err_t fpga_wait_stable_capture(uint32_t byte_count_before)
{
    for (uint32_t elapsed_ms = 0;
         elapsed_ms < DSI_CAPTURE_TIMEOUT_MS; elapsed_ms++) {
        uint8_t status = 0;
        uint8_t term = 0;
        esp_err_t ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_STATUS,
                                                   &status);
        if (ret == ESP_OK) {
            ret = hbprobe_fpga_spi_reg_read8(DSI_FPGA_REG_TERM, &term);
        }
        if (ret != ESP_OK) {
            return ret;
        }
        if (trace_ready(status) &&
            (status & DSI_FPGA_STATUS_HS_ACTIVE) != 0U &&
            term == DSI_FPGA_TERM_ACTIVE) {
            uint32_t byte_count_after = 0;
            ret = fpga_read_u24(DSI_FPGA_REG_BYTE_COUNT,
                                &byte_count_after);
            if (ret != ESP_OK) {
                return ret;
            }
            const uint32_t delta =
                (byte_count_after - byte_count_before) & 0x00ffffffU;
            if (delta >= DSI_TRACE_WORDS) {
                return ESP_OK;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return ESP_ERR_TIMEOUT;
}

static void update_dsi_register_status(void)
{
    if (s_dsi_bus == NULL) {
        s_status.dsi_host_version = 0U;
        s_status.dsi_host_int_st0 = 0U;
        s_status.dsi_host_int_st1 = 0U;
        s_status.dsi_bridge_int_raw = 0U;
        s_status.dsi_bridge_int_st = 0U;
        return;
    }
    dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
    dsi_brg_dev_t *bridge = MIPI_DSI_LL_GET_BRG(0);
    s_status.dsi_host_version = host->version.val;
    s_status.dsi_host_int_st0 = host->int_st0.val;
    s_status.dsi_host_int_st1 = host->int_st1.val;
    s_status.dsi_bridge_int_raw = bridge->int_raw.val;
    s_status.dsi_bridge_int_st = bridge->int_st.val;
}

static void release_owner_if_idle(void)
{
    if (s_owner_held && !s_fpga_release_required &&
        !s_fpga_spi_session_held &&
        s_dsi_bus == NULL && s_dsi_ldo == NULL) {
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_DSI_TX);
        s_owner_held = false;
    }
}

static esp_err_t teardown_link_hardware(void)
{
    const bool locally_active = s_dsi_bus != NULL || s_dsi_ldo != NULL;
    esp_err_t release_ret = ESP_OK;
    if (s_fpga_release_required || locally_active) {
        release_ret = fpga_release_and_hold_termination();
    }

    if (s_dsi_bus != NULL) {
        dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
        dsi_brg_dev_t *bridge = MIPI_DSI_LL_GET_BRG(0);
        mipi_dsi_brg_ll_enable_dpi_output(bridge, false);
        mipi_dsi_brg_ll_update_dpi_config(bridge);
        mipi_dsi_host_ll_dpi_set_pattern_type(host, MIPI_DSI_PATTERN_NONE);
    }

    esp_err_t ret = ESP_OK;
    if (s_dsi_panel != NULL) {
        ret = esp_lcd_panel_del(s_dsi_panel);
        if (ret != ESP_OK) {
            return ret;
        }
        s_dsi_panel = NULL;
        s_frame_buffer = NULL;
    }
    if (s_dsi_bus != NULL) {
        ret = esp_lcd_del_dsi_bus(s_dsi_bus);
        if (ret != ESP_OK) {
            return ret;
        }
        s_dsi_bus = NULL;
    }
    if (s_dsi_ldo != NULL) {
        ret = esp_ldo_release_channel(s_dsi_ldo);
        if (ret != ESP_OK) {
            return ret;
        }
        s_dsi_ldo = NULL;
    }

    return release_ret;
}

static esp_err_t stop_internal(bool preserve_error)
{
    const int32_t saved_error = s_status.last_error;
    s_status.state = HBPROBE_DSI_TX_STATE_STOPPING;

    esp_err_t ret = teardown_link_hardware();
    const esp_err_t spi_release_ret = fpga_spi_session_close();
    if (ret == ESP_OK) {
        ret = spi_release_ret;
    }
    if (ret != ESP_OK) {
        goto fail;
    }

    s_payload_running = false;
    s_status.active = 0U;
    s_status.ldo_acquired = 0U;
    s_status.stop_count++;
    s_status.state = preserve_error ? HBPROBE_DSI_TX_STATE_ERROR :
                                      HBPROBE_DSI_TX_STATE_OFF;
    s_status.last_error = preserve_error ? saved_error : ESP_OK;
    release_owner_if_idle();
    return ESP_OK;

fail:
    s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
    s_status.last_error = ret;
    s_status.active = s_dsi_bus != NULL || s_dsi_ldo != NULL;
    return ret;
}

static void lifecycle_task(void *arg)
{
    (void)arg;
    while (true) {
        (void)ulTaskNotifyTake(pdFALSE, portMAX_DELAY);
        if (!lifecycle_lock_take()) {
            continue;
        }
        if (s_owner_held || s_fpga_release_required ||
            s_fpga_spi_session_held ||
            s_dsi_bus != NULL || s_dsi_ldo != NULL ||
            s_status.state == HBPROBE_DSI_TX_STATE_STARTING ||
            s_status.state == HBPROBE_DSI_TX_STATE_RUNNING ||
            s_status.state == HBPROBE_DSI_TX_STATE_STOPPING) {
            esp_err_t ret = ESP_FAIL;
            for (uint32_t attempt = 0;
                 attempt < DSI_ASYNC_STOP_ATTEMPTS;
                 attempt++) {
                ret = stop_internal(false);
                if (ret == ESP_OK) {
                    break;
                }
                if (attempt + 1U < DSI_ASYNC_STOP_ATTEMPTS) {
                    vTaskDelay(pdMS_TO_TICKS(DSI_ASYNC_STOP_RETRY_MS));
                }
            }
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "asynchronous DSI stop failed: %s",
                         esp_err_to_name(ret));
            }
        }
        lifecycle_lock_give();
    }
}

static esp_err_t start_payload_once(bool *natural_entry_failed)
{
    *natural_entry_failed = false;
    const bool ber_mode =
        s_config.mode == HBPROBE_DSI_TX_MODE_BER_VERTICAL;
    const bool smoke_trace_profile = uses_smoke_trace_profile(s_config.mode);
    hbprobe_dsi_tx_config_t config;
    effective_config(&config);
    uint8_t minimum_version = DSI_FPGA_SMOKE_VERSION;
    uint8_t maximum_version = DSI_FPGA_SMOKE_VERSION;
    if (s_config.mode == HBPROBE_DSI_TX_MODE_RAW_INCREMENT) {
        minimum_version = HBPROBE_DSI_FPGA_PAYLOAD_VERSION;
        maximum_version = HBPROBE_DSI_FPGA_VERSION_MAX;
    } else if (s_config.mode == HBPROBE_DSI_TX_MODE_PRBS31) {
        minimum_version = HBPROBE_DSI_FPGA_PAYLOAD_VERSION;
        maximum_version = HBPROBE_DSI_FPGA_PAYLOAD_VERSION;
    }

    uint8_t fpga_version = 0;
    esp_err_t ret = fpga_prepare_for_start(minimum_version, maximum_version,
                                           &fpga_version);
    if (ret != ESP_OK) {
        return ret;
    }
    if (!smoke_trace_profile) {
        ret = hbprobe_dsi_payload_fpga_configure(&config);
        if (ret != ESP_OK) {
            return ret;
        }
    }

    const esp_ldo_channel_config_t ldo_config = {
        .chan_id = DSI_LDO_CHANNEL,
        .voltage_mv = s_phy_ldo_voltage_mv,
    };
    ret = esp_ldo_acquire_channel(&ldo_config, &s_dsi_ldo);
    if (ret != ESP_OK) {
        return ret;
    }
    s_status.ldo_acquired = 1U;

    const esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id = 0,
        .num_data_lanes = DSI_DATA_LANES,
        .lane_bit_rate_mbps = (float)config.lane_mbps,
        .flags = {
            .clock_lane_force_hs = true,
        },
    };
    ret = esp_lcd_new_dsi_bus(&bus_config, &s_dsi_bus);
    if (ret != ESP_OK) {
        return ret;
    }
    if (s_phy_hsfreq_override_valid) {
        mipi_dsi_hal_context_t phy_hal = {
            .host = MIPI_DSI_LL_GET_HOST(0),
        };
        mipi_dsi_hal_phy_write_register(
            &phy_hal, DSI_PHY_HSFREQRANGE_REG,
            (uint8_t)(s_phy_hsfreq_override << 1));
        ESP_LOGI(TAG, "applied TX PHY HSFREQRANGE override 0x%02x",
                 s_phy_hsfreq_override);
    }

    const esp_lcd_dpi_panel_config_t dpi_config = {
        .virtual_channel = 0,
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = (float)config.pclk_khz / 1000.0f,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = 1,
        .video_timing = {
            .h_size = config.h_active,
            .v_size = config.v_active,
            .hsync_back_porch = smoke_trace_profile ?
                                DSI_SMOKE_HBACK : 1U,
            .hsync_pulse_width = smoke_trace_profile ?
                                 DSI_SMOKE_HSYNC : 1U,
            .hsync_front_porch = smoke_trace_profile ?
                                 DSI_SMOKE_HFRONT : 1U,
            .vsync_back_porch = 1U,
            .vsync_pulse_width = 1U,
            .vsync_front_porch = 1U,
        },
        .flags = {
            .disable_lp = true,
        },
    };
    ret = esp_lcd_new_panel_dpi(s_dsi_bus, &dpi_config, &s_dsi_panel);
    if (ret != ESP_OK) {
        return ret;
    }

    if (!ber_mode) {
        ret = esp_lcd_dpi_panel_get_frame_buffer(s_dsi_panel, 1,
                                                 &s_frame_buffer);
        if (ret == ESP_OK) {
            ret = hbprobe_dsi_payload_fill(
                s_frame_buffer, hbprobe_dsi_payload_frame_bytes(&config),
                &config);
        }
        if (ret == ESP_OK) {
            ret = esp_lcd_panel_draw_bitmap(s_dsi_panel, 0, 0,
                                            config.h_active,
                                            config.v_active,
                                            s_frame_buffer);
        }
        if (ret != ESP_OK) {
            return ret;
        }
    }

    dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
    mipi_dsi_host_ll_dpi_enable_frame_ack(host, false);
    mipi_dsi_host_ll_enable_cmd_ack(host, false);
    mipi_dsi_host_ll_enable_te_ack(host, false);
    mipi_dsi_host_ll_enable_bta(host, false);

    ret = esp_lcd_panel_init(s_dsi_panel);
    if (ret == ESP_OK) {
        ret = esp_lcd_dpi_panel_set_pattern(
            s_dsi_panel, ber_mode ? MIPI_DSI_PATTERN_BER_VERTICAL :
                                    MIPI_DSI_PATTERN_NONE);
    }
    if (ret != ESP_OK) {
        return ret;
    }

    vTaskDelay(pdMS_TO_TICKS(20));
    uint32_t byte_count = 0;
    ret = fpga_check_natural_entry(&byte_count);
    if (ret != ESP_OK) {
        *natural_entry_failed = ret == ESP_ERR_INVALID_STATE;
        return ret;
    }
    if (smoke_trace_profile) {
        ret = hbprobe_fpga_spi_reg_write8(DSI_FPGA_REG_CONTROL,
                                          DSI_FPGA_CONTROL_FORCE);
        if (ret == ESP_OK) {
            ret = fpga_wait_stable_capture(byte_count);
        }
    } else {
        hbprobe_dsi_tx_stats_t stats;
        ret = hbprobe_dsi_payload_wait_active(100U, &stats, fpga_version);
    }
    if (ret != ESP_OK) {
        return ret;
    }

    s_payload_running = !smoke_trace_profile;
    s_status.fpga_version = fpga_version;
    return ESP_OK;
}

static esp_err_t start_payload(void)
{
    for (uint32_t attempt = 0; attempt < DSI_LINK_START_ATTEMPTS; attempt++) {
        bool natural_entry_failed = false;
        esp_err_t ret = start_payload_once(&natural_entry_failed);
        if (ret == ESP_OK) {
            if (attempt != 0U) {
                ESP_LOGI(TAG, "DSI link recovered on attempt %" PRIu32 "/%u",
                         attempt + 1U, DSI_LINK_START_ATTEMPTS);
            }
            return ESP_OK;
        }
        const bool retryable = natural_entry_failed || ret == ESP_ERR_TIMEOUT;
        if (!retryable || attempt + 1U >= DSI_LINK_START_ATTEMPTS) {
            return ret;
        }

        update_dsi_register_status();
        ESP_LOGW(TAG, "%s on link attempt %" PRIu32
                      "/%u; rebuilding DSI link",
                 natural_entry_failed ? "natural HS entry failed" :
                                        "DSI link start timed out",
                 attempt + 1U, DSI_LINK_START_ATTEMPTS);
        ret = teardown_link_hardware();
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "DSI retry teardown failed: %s",
                     esp_err_to_name(ret));
            return ret;
        }
        s_status.ldo_acquired = 0U;
    }
    return ESP_ERR_INVALID_STATE;
}

static esp_err_t start(void)
{
    if (s_status.enabled == 0U) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_fpga_release_required || s_fpga_spi_session_held ||
        s_dsi_bus != NULL || s_dsi_ldo != NULL ||
        s_status.state == HBPROBE_DSI_TX_STATE_STARTING ||
        s_status.state == HBPROBE_DSI_TX_STATE_STOPPING) {
        return ESP_ERR_INVALID_STATE;
    }
    const hbprobe_swd_io_mode_t swd_mode = hbprobe_swd_io_mode_get();
    if (swd_mode != HBPROBE_SWD_IO_GPIO_ONLY &&
        swd_mode != HBPROBE_SWD_IO_DEDICATED) {
        s_status.last_error = ESP_ERR_INVALID_STATE;
        s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
        ESP_LOGW(TAG, "DSI start rejected while SWD owns SPI3: mode=%u",
                 (unsigned)swd_mode);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = hbprobe_dsi_payload_validate(&s_config);
    if (ret != ESP_OK) {
        s_status.last_error = ret;
        s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
        return ret;
    }
    if (!hbprobe_csi_hw_owner_try_acquire(HBPROBE_CSI_HW_OWNER_DSI_TX)) {
        s_status.last_error = ESP_ERR_INVALID_STATE;
        s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
        return ESP_ERR_INVALID_STATE;
    }
    s_owner_held = true;
    s_status.state = HBPROBE_DSI_TX_STATE_STARTING;
    s_status.last_error = ESP_OK;
    s_status.start_count++;

    ret = start_payload();
    if (ret == ESP_OK) {
        s_status.state = HBPROBE_DSI_TX_STATE_RUNNING;
        s_status.active = 1U;
        s_status.last_error = ESP_OK;
        update_dsi_register_status();
        return ESP_OK;
    }

    s_status.last_error = ret;
    s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
    const esp_err_t cleanup_ret = stop_internal(true);
    if (cleanup_ret != ESP_OK) {
        ESP_LOGE(TAG, "start cleanup failed: %s",
                 esp_err_to_name(cleanup_ret));
    }
    return ret;
}

static void get_status(hbprobe_dsi_tx_status_t *status)
{
    hbprobe_dsi_tx_config_t config;
    effective_config(&config);
    s_status.active = s_dsi_bus != NULL || s_dsi_ldo != NULL;
    s_status.mode = s_config.mode;
    s_status.lane_mbps = config.lane_mbps;
    s_status.pclk_khz = config.pclk_khz;
    s_status.actual_pclk_hz = hbprobe_dsi_payload_actual_pclk_hz(&config);
    s_status.h_active = config.h_active;
    s_status.v_active = config.v_active;
    s_status.frame_bytes =
        s_config.mode == HBPROBE_DSI_TX_MODE_BER_VERTICAL ? 0U :
        (uint32_t)hbprobe_dsi_payload_frame_bytes(&config);
    s_status.ldo_acquired = s_dsi_ldo != NULL;
    update_dsi_register_status();

    uint8_t id = 0;
    uint8_t version = 0;
    uint8_t fpga_status = 0;
    uint8_t lp = 0;
    uint8_t term = 0;
    const hbprobe_csi_hw_owner_t owner = hbprobe_csi_hw_owner_get();
    bool release_status_owner = false;
    bool read_fpga = owner == HBPROBE_CSI_HW_OWNER_DSI_TX;
    if (owner == HBPROBE_CSI_HW_OWNER_NONE &&
        hbprobe_csi_hw_owner_try_acquire(HBPROBE_CSI_HW_OWNER_DSI_TX)) {
        release_status_owner = true;
        read_fpga = true;
    }
    if (read_fpga &&
        fpga_spi_session_open() == ESP_OK &&
        fpga_read_safety(&id, &version, &fpga_status, &lp, &term) == ESP_OK) {
        status_store_safety(id, version, fpga_status, lp, term);
    }
    if (release_status_owner) {
        const esp_err_t ret = fpga_spi_session_close();
        if (ret == ESP_OK) {
            hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_DSI_TX);
        } else {
            s_owner_held = true;
            s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
            s_status.last_error = ret;
            hbprobe_dsi_tx_request_stop();
        }
    }
    *status = s_status;
}

void hbprobe_dsi_tx_init(void)
{
    hbprobe_dsi_payload_default_config(&s_config);
    memset(&s_status, 0, sizeof(s_status));
    s_status.magic = HBPROBE_DSI_TX_STATUS_MAGIC;
    s_status.version = HBPROBE_DSI_TX_STATUS_VERSION;
    s_status.state = HBPROBE_DSI_TX_STATE_OFF;
    s_status.ldo_channel = DSI_LDO_CHANNEL;
    s_status.ldo_voltage_mv = DSI_LDO_VOLTAGE_MV;
    fpga_startup_cleanup();

    s_lifecycle_lock = xSemaphoreCreateMutex();
    if (s_lifecycle_lock == NULL) {
        s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
        s_status.last_error = ESP_ERR_NO_MEM;
        return;
    }
    const BaseType_t created = xTaskCreatePinnedToCore(
        lifecycle_task, "dsi_stop", DSI_LIFECYCLE_TASK_STACK, NULL,
        DSI_LIFECYCLE_TASK_PRIORITY, &s_lifecycle_task,
        DSI_LIFECYCLE_TASK_CORE);
    if (created != pdPASS) {
        vSemaphoreDelete(s_lifecycle_lock);
        s_lifecycle_lock = NULL;
        s_status.state = HBPROBE_DSI_TX_STATE_ERROR;
        s_status.last_error = ESP_ERR_NO_MEM;
        return;
    }
    s_status.enabled = 1U;
    if (s_fpga_release_required || s_fpga_spi_session_held) {
        hbprobe_dsi_tx_request_stop();
    }
}

void hbprobe_dsi_tx_request_stop(void)
{
    if (s_lifecycle_task != NULL) {
        xTaskNotifyGive(s_lifecycle_task);
    }
}

bool hbprobe_dsi_tx_blocks_fpga_spi_control(void)
{
    return hbprobe_csi_hw_owner_get() == HBPROBE_CSI_HW_OWNER_DSI_TX ||
           s_fpga_release_required || s_fpga_spi_session_held ||
           s_dsi_bus != NULL || s_dsi_ldo != NULL ||
           s_status.state == HBPROBE_DSI_TX_STATE_STARTING ||
           s_status.state == HBPROBE_DSI_TX_STATE_STOPPING;
}

bool hbprobe_dsi_tx_blocks_fpga_mutation(void)
{
    return hbprobe_dsi_tx_blocks_fpga_spi_control();
}

static bool dsi_request_matches(
    const tusb_control_request_t *request,
    tusb_dir_t direction,
    uint16_t length)
{
    return request->bmRequestType_bit.direction == direction &&
           request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE &&
           request->wValue == 0U && request->wIndex == 0U &&
           request->wLength == length;
}

static bool dsi_phy_debug_request_matches(
    const tusb_control_request_t *request)
{
    return request->bmRequestType_bit.direction == TUSB_DIR_OUT &&
           request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE &&
           request->wIndex == 0U && request->wLength == 0U &&
           (request->wValue &
            ~(DSI_PHY_OVERRIDE_ENABLE | DSI_PHY_HSFREQRANGE_MASK)) == 0U;
}

static bool dsi_phy_ldo_debug_request_matches(
    const tusb_control_request_t *request)
{
    const uint16_t voltage_mv = request->wValue;
    return request->bmRequestType_bit.direction == TUSB_DIR_OUT &&
           request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE &&
           request->wIndex == 0U && request->wLength == 0U &&
           (voltage_mv == 0U ||
            (voltage_mv >= DSI_PHY_LDO_MIN_MV &&
             voltage_mv <= DSI_PHY_LDO_MAX_MV));
}

bool hbprobe_dsi_tx_control_xfer_cb(
    uint8_t rhport, uint8_t stage,
    tusb_control_request_t const *request)
{
    bool request_valid = false;
    switch (request->bRequest) {
    case HBPROBE_REQ_DSI_TX_CONFIG:
        request_valid = dsi_request_matches(
            request, TUSB_DIR_OUT, sizeof(s_pending_config));
        break;
    case HBPROBE_REQ_DSI_TX_START:
    case HBPROBE_REQ_DSI_TX_STOP:
    case HBPROBE_REQ_DSI_TX_STATS_CLEAR:
        request_valid = dsi_request_matches(request, TUSB_DIR_OUT, 0U);
        break;
    case HBPROBE_REQ_DSI_TX_STATUS:
        request_valid = dsi_request_matches(
            request, TUSB_DIR_IN, sizeof(hbprobe_dsi_tx_status_t));
        break;
    case HBPROBE_REQ_DSI_TX_STATS_SNAPSHOT:
        request_valid = dsi_request_matches(
            request, TUSB_DIR_IN, sizeof(hbprobe_dsi_tx_stats_t));
        break;
    case HBPROBE_REQ_DSI_TX_PHY_DEBUG:
        request_valid = dsi_phy_debug_request_matches(request);
        break;
    case HBPROBE_REQ_DSI_TX_LDO_DEBUG:
        request_valid = dsi_phy_ldo_debug_request_matches(request);
        break;
    default:
        break;
    }
    if (!request_valid) {
        return false;
    }

    if (request->bRequest == HBPROBE_REQ_DSI_TX_CONFIG) {
        if (stage == CONTROL_STAGE_SETUP) {
            if (request->wLength != sizeof(s_pending_config) ||
                hbprobe_dsi_tx_blocks_fpga_spi_control()) {
                return false;
            }
            memset(&s_pending_config, 0, sizeof(s_pending_config));
            return tud_control_xfer(rhport, request, &s_pending_config,
                                    sizeof(s_pending_config));
        }
        if (stage == CONTROL_STAGE_DATA) {
            if (!lifecycle_lock_take()) {
                return false;
            }
            const bool valid = !hbprobe_dsi_tx_blocks_fpga_spi_control() &&
                hbprobe_dsi_payload_validate(&s_pending_config) == ESP_OK;
            if (valid) {
                s_config = s_pending_config;
            }
            lifecycle_lock_give();
            if (!valid) {
                return false;
            }
        }
        return true;
    }

    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }

    esp_err_t ret;
    switch (request->bRequest) {
    case HBPROBE_REQ_DSI_TX_START:
        if (!lifecycle_lock_take()) {
            return false;
        }
        ret = start();
        lifecycle_lock_give();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_DSI_TX_STOP:
        if (!lifecycle_lock_take()) {
            return false;
        }
        if (!hbprobe_dsi_tx_blocks_fpga_spi_control()) {
            if (s_status.state == HBPROBE_DSI_TX_STATE_ERROR) {
                s_payload_running = false;
                s_status.state = HBPROBE_DSI_TX_STATE_OFF;
                s_status.last_error = ESP_OK;
            }
            lifecycle_lock_give();
            return tud_control_status(rhport, request);
        }
        ret = stop_internal(false);
        lifecycle_lock_give();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_DSI_TX_PHY_DEBUG:
        if (!lifecycle_lock_take()) {
            return false;
        }
        if (hbprobe_dsi_tx_blocks_fpga_spi_control()) {
            lifecycle_lock_give();
            return false;
        }
        s_phy_hsfreq_override_valid =
            (request->wValue & DSI_PHY_OVERRIDE_ENABLE) != 0U;
        s_phy_hsfreq_override =
            (uint8_t)(request->wValue & DSI_PHY_HSFREQRANGE_MASK);
        lifecycle_lock_give();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_DSI_TX_LDO_DEBUG:
        if (!lifecycle_lock_take()) {
            return false;
        }
        if (hbprobe_dsi_tx_blocks_fpga_spi_control()) {
            lifecycle_lock_give();
            return false;
        }
        s_phy_ldo_voltage_mv = request->wValue == 0U ?
                               DSI_LDO_VOLTAGE_MV : request->wValue;
        s_status.ldo_voltage_mv = s_phy_ldo_voltage_mv;
        lifecycle_lock_give();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_DSI_TX_STATUS: {
        static hbprobe_dsi_tx_status_t status;
        if (!lifecycle_lock_take()) {
            return false;
        }
        get_status(&status);
        lifecycle_lock_give();
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_DSI_TX_STATS_CLEAR:
        if (!lifecycle_lock_take()) {
            return false;
        }
        if (!s_payload_running ||
            s_status.fpga_version < HBPROBE_DSI_FPGA_PAYLOAD_VERSION) {
            lifecycle_lock_give();
            return false;
        }
        ret = hbprobe_dsi_payload_stats_clear();
        lifecycle_lock_give();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_DSI_TX_STATS_SNAPSHOT: {
        static hbprobe_dsi_tx_stats_t stats;
        if (!lifecycle_lock_take()) {
            return false;
        }
        if (!s_payload_running) {
            lifecycle_lock_give();
            return false;
        }
        ret = hbprobe_dsi_payload_stats_snapshot(&stats,
                                                 s_status.fpga_version);
        lifecycle_lock_give();
        return ret == ESP_OK ?
            tud_control_xfer(rhport, request, &stats, sizeof(stats)) : false;
    }

    default:
        return false;
    }
}
