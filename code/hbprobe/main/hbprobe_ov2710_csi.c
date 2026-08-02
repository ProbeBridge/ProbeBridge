#include "hbprobe_ov2710_csi.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "driver/isp.h"
#include "esp_cache.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_csi.h"
#include "esp_cam_sensor.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_sccb_i2c.h"
#include "esp_sccb_intf.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/cam_ctlr_types.h"
#include "ov2710.h"
#include "soc/mipi_csi_bridge_struct.h"
#include "soc/mipi_csi_host_struct.h"

#include "hbprobe_csi_hw_owner.h"
#include "hbprobe_uvc_h264.h"
#if HBPROBE_ENABLE_UVC_H264
#include "hbprobe_hdr.h"
#include "tusb.h"
#endif

#define HBPROBE_OV2710_SDA_GPIO GPIO_NUM_7
#define HBPROBE_OV2710_SCL_GPIO GPIO_NUM_8
#define HBPROBE_OV2710_I2C_PORT I2C_NUM_0
#define HBPROBE_OV2710_I2C_HZ 100000U
#define HBPROBE_OV2710_BASE_FORMAT_NAME \
    "MIPI_1lane_24Minput_RAW10_1920x1080_25fps"

#define HBPROBE_OV2710_H_RES 1920U
#define HBPROBE_OV2710_V_RES 1080U
#define HBPROBE_OV2710_BITS_PER_PIXEL 10U
#define HBPROBE_OV2710_PIXEL_CLOCK_HZ 80000000U
#define HBPROBE_OV2710_HTS 2420U
#define HBPROBE_OV2710_UVC_VTS 1322U
#define HBPROBE_OV2710_LANE_RATE_MBPS 800
#define HBPROBE_OV2710_DATA_LANES 1U
#define HBPROBE_OV2710_LDO_CHANNEL 3
#define HBPROBE_OV2710_LDO_MV 2500
#define HBPROBE_OV2710_CAPTURE_TIMEOUT_MS 3000U
#define HBPROBE_OV2710_DIAG_POLL_MS 1U
#define HBPROBE_OV2710_TASK_STACK_BYTES 8192U
#define HBPROBE_OV2710_TASK_PRIORITY 5U
#define HBPROBE_OV2710_BUFFER_ALIGNMENT 128U
#define HBPROBE_OV2710_UVC_TEST_PATTERN false

#define HBPROBE_OV2710_LINE_BITS \
    (HBPROBE_OV2710_H_RES * HBPROBE_OV2710_BITS_PER_PIXEL)
#define HBPROBE_OV2710_LINE_WORDS64 (HBPROBE_OV2710_LINE_BITS / 64U)
#define HBPROBE_OV2710_FRAME_BYTES \
    (HBPROBE_OV2710_H_RES * HBPROBE_OV2710_V_RES * \
     HBPROBE_OV2710_BITS_PER_PIXEL / 8U)
#define HBPROBE_OV2710_YUV420_BYTES \
    (HBPROBE_OV2710_H_RES * HBPROBE_OV2710_V_RES * 3U / 2U)
#define HBPROBE_OV2710_YUV420_LINE_WORDS64 \
    (HBPROBE_OV2710_H_RES * 12U / 64U)
#define HBPROBE_OV2710_RGB565_BYTES \
    (HBPROBE_OV2710_H_RES * HBPROBE_OV2710_V_RES * 2U)
#define HBPROBE_OV2710_RGB565_LINE_WORDS64 \
    (HBPROBE_OV2710_H_RES * 16U / 64U)
#define HBPROBE_UVC_PREVIEW_H_RES 320U
#define HBPROBE_UVC_PREVIEW_V_RES 180U
#define HBPROBE_UVC_PREVIEW_BYTES \
    (HBPROBE_UVC_PREVIEW_H_RES * HBPROBE_UVC_PREVIEW_V_RES * 2U)
#define HBPROBE_UVC_H264_PERIOD_US 40000LL
#define HBPROBE_OV2710_UVC_CAPTURE_BUFFERS 3U
#define HBPROBE_UVC_PREVIEW_WORKER_STACK_BYTES 4096U
#define HBPROBE_UVC_PREVIEW_WORKER_PRIORITY 4U
#define HBPROBE_UVC_PREVIEW_WORKER_TIMEOUT_MS 100U
#define HBPROBE_OV2710_RECOVERY_BASE_MS 250U
#define HBPROBE_OV2710_RECOVERY_MAX_MS 4000U
#define HBPROBE_OV2710_RECOVERY_STABLE_US 10000000LL
#define HBPROBE_OV2710_HDR_SETTLE_FRAMES 2U
#define HBPROBE_OV2710_HDR_MIN_EXPOSURE_LINES16 16U
#define HBPROBE_OV2710_HDR_MAX_EXPOSURE_LINES16 \
    ((HBPROBE_OV2710_UVC_VTS - 8U) * 16U)
#define HBPROBE_OV2710_HDR_BLACK_LEVEL 64U
#define HBPROBE_OV2710_HDR_WHITE_LEVEL 1008U
#define HBPROBE_OV2710_HDR_WORKER_STACK_BYTES 6144U

_Static_assert((HBPROBE_OV2710_LINE_BITS % 64U) == 0,
               "OV2710 RAW10 line must be 64-bit aligned");
_Static_assert(HBPROBE_OV2710_FRAME_BYTES == 2592000U,
               "unexpected OV2710 RAW10 frame size");
_Static_assert(HBPROBE_OV2710_YUV420_BYTES == 3110400U,
               "unexpected OV2710 YUV420 frame size");
_Static_assert(HBPROBE_OV2710_YUV420_LINE_WORDS64 == 360U,
               "unexpected OV2710 YUV420 line size");
_Static_assert(HBPROBE_OV2710_RGB565_BYTES == 4147200U,
               "unexpected OV2710 RGB565 frame size");
_Static_assert(HBPROBE_OV2710_RGB565_LINE_WORDS64 == 480U,
               "unexpected OV2710 RGB565 line size");
_Static_assert((HBPROBE_OV2710_FRAME_BYTES %
                HBPROBE_OV2710_BUFFER_ALIGNMENT) == 0,
               "RAW10 frame must be PSRAM cache-line aligned");
_Static_assert((HBPROBE_OV2710_YUV420_BYTES %
                 HBPROBE_OV2710_BUFFER_ALIGNMENT) == 0,
               "YUV420 frame must be PSRAM cache-line aligned");
_Static_assert((HBPROBE_OV2710_RGB565_BYTES %
                HBPROBE_OV2710_BUFFER_ALIGNMENT) == 0,
               "RGB565 frame must be PSRAM cache-line aligned");
_Static_assert(HBPROBE_UVC_PREVIEW_BYTES == 115200U,
               "unexpected UVC YUY2 preview size");
_Static_assert((HBPROBE_OV2710_H_RES % HBPROBE_UVC_PREVIEW_H_RES) == 0,
               "preview width must divide the sensor width");
_Static_assert((HBPROBE_OV2710_V_RES % HBPROBE_UVC_PREVIEW_V_RES) == 0,
               "preview height must divide the sensor height");

typedef struct {
    i2c_master_bus_handle_t i2c_bus;
    esp_sccb_io_handle_t sccb;
    esp_cam_sensor_device_t *sensor;
} hbprobe_ov2710_sensor_t;

#if HBPROBE_ENABLE_UVC_H264
typedef struct {
    uint8_t manual_control;
    uint8_t exposure[3];
    uint8_t gain[2];
    uint8_t awb_manual;
    uint8_t awb_gain[6];
    uint32_t exposure_lines16;
} hbprobe_ov2710_hdr_sensor_state_t;
#endif

typedef struct {
    uint8_t *buffer;
    size_t received_size;
} hbprobe_ov2710_ready_frame_t;

typedef struct {
    esp_cam_ctlr_trans_t trans;
    size_t frame_bytes;
    TaskHandle_t waiter;
    volatile uint32_t get_count;
    volatile size_t received_size;
    volatile uint32_t done_count;
#if HBPROBE_ENABLE_UVC_H264
    bool continuous;
    QueueHandle_t ready_frames;
    uint8_t *capture_buffers[HBPROBE_OV2710_UVC_CAPTURE_BUFFERS];
    volatile uint32_t free_buffer_mask;
    volatile uint32_t dropped_frames;
    volatile uint32_t overflow_frames;
    volatile uint32_t superseded_frames;
#endif
} hbprobe_ov2710_rx_context_t;

typedef struct {
    uint32_t phy_rx;
    uint32_t phy_stopstate;
    uint32_t samples;
    uint32_t clock_hs_samples;
    uint32_t clock_not_ulps_samples;
    uint32_t clock_stop_samples;
    uint32_t data0_stop_samples;
    uint32_t phy_rx_seen;
    uint32_t phy_stopstate_seen;
    uint32_t bridge_depth_max;
    uint32_t bridge_depth_nonzero_samples;
    uint32_t int_main;
    uint32_t phy_fatal;
    uint32_t pkt_fatal;
    uint32_t phy;
    uint32_t frame_boundary;
    uint32_t frame_sequence;
    uint32_t frame_crc;
    uint32_t payload_crc;
    uint32_t data_id;
    uint32_t ecc_corrected;
    uint32_t bridge_int_raw;
} hbprobe_ov2710_csi_diag_t;

static const char *TAG = "hbprobe_ov2710_csi";
static bool s_test_started;
#if HBPROBE_ENABLE_UVC_H264
static uint8_t *s_hdr_preview_freeze;
static bool s_hdr_preview_freeze_valid;
#endif

static esp_err_t hbprobe_ov2710_stream(esp_cam_sensor_device_t *sensor, bool on)
{
    int enable = on ? 1 : 0;
    return esp_cam_sensor_ioctl(sensor, ESP_CAM_SENSOR_IOC_S_STREAM, &enable);
}

static esp_err_t hbprobe_ov2710_test_pattern(esp_cam_sensor_device_t *sensor,
                                             bool on)
{
    int enable = on ? 1 : 0;
    return esp_cam_sensor_ioctl(sensor, ESP_CAM_SENSOR_IOC_S_TEST_PATTERN, &enable);
}

static esp_err_t hbprobe_ov2710_log_register(esp_cam_sensor_device_t *sensor,
                                             uint16_t address)
{
    esp_cam_sensor_reg_val_t reg = {
        .regaddr = address,
    };
    esp_err_t ret = esp_cam_sensor_ioctl(sensor, ESP_CAM_SENSOR_IOC_G_REG, &reg);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "sensor reg 0x%04x=0x%02" PRIx32, address, reg.value);
    }
    return ret;
}

static esp_err_t hbprobe_ov2710_read_register(esp_cam_sensor_device_t *sensor,
                                              uint16_t address,
                                              uint8_t *value)
{
    ESP_RETURN_ON_FALSE(value != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "null register destination");
    esp_cam_sensor_reg_val_t reg = {
        .regaddr = address,
    };
    ESP_RETURN_ON_ERROR(
        esp_cam_sensor_ioctl(sensor, ESP_CAM_SENSOR_IOC_G_REG, &reg), TAG,
        "read sensor register 0x%04x failed", address);
    *value = (uint8_t)reg.value;
    return ESP_OK;
}

static esp_err_t hbprobe_ov2710_write_register(esp_cam_sensor_device_t *sensor,
                                               uint16_t address,
                                               uint8_t value)
{
    esp_cam_sensor_reg_val_t reg = {
        .regaddr = address,
        .value = value,
    };
    return esp_cam_sensor_ioctl(sensor, ESP_CAM_SENSOR_IOC_S_REG, &reg);
}

#if HBPROBE_ENABLE_UVC_H264
static esp_err_t hbprobe_ov2710_hdr_snapshot_sensor(
    esp_cam_sensor_device_t *sensor, hbprobe_ov2710_hdr_sensor_state_t *state)
{
    ESP_RETURN_ON_FALSE(state != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "null HDR sensor state");
    memset(state, 0, sizeof(*state));
    ESP_RETURN_ON_ERROR(
        hbprobe_ov2710_read_register(sensor, 0x3503, &state->manual_control),
        TAG, "read manual AEC/AGC control failed");
    for (unsigned i = 0; i < 3U; ++i) {
        ESP_RETURN_ON_ERROR(hbprobe_ov2710_read_register(
                                sensor, (uint16_t)(0x3500U + i),
                                &state->exposure[i]),
                            TAG, "read exposure byte %u failed", i);
    }
    for (unsigned i = 0; i < 2U; ++i) {
        ESP_RETURN_ON_ERROR(hbprobe_ov2710_read_register(
                                sensor, (uint16_t)(0x350AU + i),
                                &state->gain[i]),
                            TAG, "read gain byte %u failed", i);
    }
    ESP_RETURN_ON_ERROR(
        hbprobe_ov2710_read_register(sensor, 0x3406, &state->awb_manual), TAG,
        "read AWB manual control failed");
    for (unsigned i = 0; i < 6U; ++i) {
        ESP_RETURN_ON_ERROR(hbprobe_ov2710_read_register(
                                sensor, (uint16_t)(0x3400U + i),
                                &state->awb_gain[i]),
                            TAG, "read AWB gain byte %u failed", i);
    }
    state->exposure_lines16 =
        ((uint32_t)(state->exposure[0] & 0x0FU) << 16) |
        ((uint32_t)state->exposure[1] << 8) | state->exposure[2];
    if (state->exposure_lines16 < HBPROBE_OV2710_HDR_MIN_EXPOSURE_LINES16) {
        state->exposure_lines16 = HBPROBE_OV2710_HDR_MIN_EXPOSURE_LINES16;
    } else if (state->exposure_lines16 >
               HBPROBE_OV2710_HDR_MAX_EXPOSURE_LINES16) {
        state->exposure_lines16 =
            HBPROBE_OV2710_HDR_MAX_EXPOSURE_LINES16;
    }
    return ESP_OK;
}

static esp_err_t hbprobe_ov2710_hdr_group_begin(
    esp_cam_sensor_device_t *sensor)
{
    return hbprobe_ov2710_write_register(sensor, 0x3212, 0x00);
}

static esp_err_t hbprobe_ov2710_hdr_group_launch(
    esp_cam_sensor_device_t *sensor)
{
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(sensor, 0x3212, 0x10),
                        TAG, "end OV2710 group 0 failed");
    return hbprobe_ov2710_write_register(sensor, 0x3212, 0xA0);
}

static esp_err_t hbprobe_ov2710_hdr_set_exposure(
    esp_cam_sensor_device_t *sensor,
    const hbprobe_ov2710_hdr_sensor_state_t *state, uint32_t exposure_lines16)
{
    if (exposure_lines16 < HBPROBE_OV2710_HDR_MIN_EXPOSURE_LINES16) {
        exposure_lines16 = HBPROBE_OV2710_HDR_MIN_EXPOSURE_LINES16;
    } else if (exposure_lines16 >
               HBPROBE_OV2710_HDR_MAX_EXPOSURE_LINES16) {
        exposure_lines16 = HBPROBE_OV2710_HDR_MAX_EXPOSURE_LINES16;
    }
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_hdr_group_begin(sensor), TAG,
                        "begin HDR exposure group failed");
    /* Manual exposure, gain, and maximum exposure.  Gain and AWB are frozen
     * at the sensor's pre-trigger values; shutter is the only bracket axis. */
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(sensor, 0x3503, 0x07),
                        TAG, "freeze AEC/AGC failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                            sensor, 0x3500,
                            (uint8_t)((exposure_lines16 >> 16) & 0x0FU)),
                        TAG, "set HDR exposure high failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                            sensor, 0x3501,
                            (uint8_t)(exposure_lines16 >> 8)),
                        TAG, "set HDR exposure middle failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                            sensor, 0x3502, (uint8_t)exposure_lines16),
                        TAG, "set HDR exposure low failed");
    ESP_RETURN_ON_ERROR(
        hbprobe_ov2710_write_register(sensor, 0x350A, state->gain[0]), TAG,
        "freeze HDR gain high failed");
    ESP_RETURN_ON_ERROR(
        hbprobe_ov2710_write_register(sensor, 0x350B, state->gain[1]), TAG,
        "freeze HDR gain low failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                            sensor, 0x350C,
                            (uint8_t)(HBPROBE_OV2710_UVC_VTS >> 8)),
                        TAG, "set HDR maximum exposure high failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                            sensor, 0x350D,
                            (uint8_t)HBPROBE_OV2710_UVC_VTS),
                        TAG, "set HDR maximum exposure low failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                            sensor, 0x3406,
                            (uint8_t)(state->awb_manual | 0x01U)),
                        TAG, "freeze HDR AWB failed");
    for (unsigned i = 0; i < 6U; ++i) {
        ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                                sensor, (uint16_t)(0x3400U + i),
                                state->awb_gain[i]),
                            TAG, "freeze AWB gain byte %u failed", i);
    }
    return hbprobe_ov2710_hdr_group_launch(sensor);
}

static esp_err_t hbprobe_ov2710_hdr_restore_sensor(
    esp_cam_sensor_device_t *sensor,
    const hbprobe_ov2710_hdr_sensor_state_t *state)
{
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_hdr_group_begin(sensor), TAG,
                        "begin HDR restore group failed");
    for (unsigned i = 0; i < 3U; ++i) {
        ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                                sensor, (uint16_t)(0x3500U + i),
                                state->exposure[i]),
                            TAG, "restore exposure byte %u failed", i);
    }
    for (unsigned i = 0; i < 2U; ++i) {
        ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                                sensor, (uint16_t)(0x350AU + i), state->gain[i]),
                            TAG, "restore gain byte %u failed", i);
    }
    for (unsigned i = 0; i < 6U; ++i) {
        ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                                sensor, (uint16_t)(0x3400U + i),
                                state->awb_gain[i]),
                            TAG, "restore AWB byte %u failed", i);
    }
    ESP_RETURN_ON_ERROR(
        hbprobe_ov2710_write_register(sensor, 0x3406, state->awb_manual), TAG,
        "restore AWB control failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(
                            sensor, 0x3503, state->manual_control),
                        TAG, "restore AEC/AGC control failed");
    return hbprobe_ov2710_hdr_group_launch(sensor);
}
#endif

static esp_err_t hbprobe_ov2710_sensor_open(hbprobe_ov2710_sensor_t *ctx,
                                            bool test_pattern)
{
    const i2c_master_bus_config_t bus_config = {
        .i2c_port = HBPROBE_OV2710_I2C_PORT,
        .sda_io_num = HBPROBE_OV2710_SDA_GPIO,
        .scl_io_num = HBPROBE_OV2710_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &ctx->i2c_bus), TAG,
                        "create SCCB bus failed");

    const sccb_i2c_config_t sccb_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OV2710_SCCB_ADDR,
        .scl_speed_hz = HBPROBE_OV2710_I2C_HZ,
        .addr_bits_width = 16,
        .val_bits_width = 8,
    };
    esp_err_t ret = sccb_new_i2c_io(ctx->i2c_bus, &sccb_config, &ctx->sccb);
    if (ret != ESP_OK) {
        return ret;
    }

    esp_cam_sensor_config_t sensor_config = {
        .sccb_handle = ctx->sccb,
        .reset_pin = GPIO_NUM_NC,
        .pwdn_pin = GPIO_NUM_NC,
        .xclk_pin = GPIO_NUM_NC,
        .xclk_freq_hz = 0,
        .sensor_port = ESP_CAM_SENSOR_MIPI_CSI,
    };
    ctx->sensor = ov2710_detect(&sensor_config);
    if (ctx->sensor == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    esp_cam_sensor_format_array_t formats = {0};
    ESP_RETURN_ON_ERROR(esp_cam_sensor_query_format(ctx->sensor, &formats), TAG,
                        "query OV2710 formats failed");

    const esp_cam_sensor_format_t *format = NULL;
    for (uint32_t i = 0; i < formats.count; i++) {
        if (strcmp(formats.format_array[i].name,
                   HBPROBE_OV2710_BASE_FORMAT_NAME) == 0) {
            format = &formats.format_array[i];
            break;
        }
    }
    ESP_RETURN_ON_FALSE(format != NULL, ESP_ERR_NOT_SUPPORTED, TAG,
                        "OV2710 1080p RAW10 base format unavailable");

    ESP_LOGI(TAG, "configuring %s, lane_rate=%" PRIu32 " lane_num=%" PRIu32,
             format->name, format->mipi_info.mipi_clk,
             format->mipi_info.lane_num);
    ESP_RETURN_ON_ERROR(esp_cam_sensor_set_format(ctx->sensor, format), TAG,
                        "set OV2710 1080p base format failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_stream(ctx->sensor, false), TAG,
                        "force OV2710 stream-off failed");

    /* Match the sensor cadence to the product UVC/H.264 cadence.  The managed
     * 1080p25 table already uses VTS 0x052a; write it explicitly so recovery
     * cannot inherit the earlier 1080p30 experiment's 0x0450 timing.  3A and
     * anti-flicker tuning remain deliberately deferred. */
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(ctx->sensor, 0x380E,
                                                        0x05),
                        TAG, "set OV2710 UVC VTS high byte failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_write_register(ctx->sensor, 0x380F,
                                                        0x2A),
                        TAG, "set OV2710 UVC VTS low byte failed");
    ESP_LOGI(TAG,
             "applied OV2710 product UVC timing: HTS=%u VTS=%u "
             "nominal=%u.%03u fps",
             HBPROBE_OV2710_HTS, HBPROBE_OV2710_UVC_VTS,
             (unsigned)(HBPROBE_OV2710_PIXEL_CLOCK_HZ /
                         (HBPROBE_OV2710_HTS * HBPROBE_OV2710_UVC_VTS)),
             (unsigned)((HBPROBE_OV2710_PIXEL_CLOCK_HZ * 1000ULL /
                          (HBPROBE_OV2710_HTS * HBPROBE_OV2710_UVC_VTS)) %
                         1000ULL));
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_test_pattern(ctx->sensor, test_pattern), TAG,
                        "configure OV2710 test pattern failed");

    ESP_RETURN_ON_ERROR(hbprobe_ov2710_log_register(ctx->sensor, 0x3008), TAG,
                        "read 0x3008 failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_log_register(ctx->sensor, 0x300E), TAG,
                        "read 0x300e failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_log_register(ctx->sensor, 0x380E), TAG,
                        "read 0x380e failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_log_register(ctx->sensor, 0x380F), TAG,
                        "read 0x380f failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_log_register(ctx->sensor, 0x4800), TAG,
                        "read 0x4800 failed");
    ESP_RETURN_ON_ERROR(hbprobe_ov2710_log_register(ctx->sensor, 0x4801), TAG,
                        "read 0x4801 failed");
    return hbprobe_ov2710_log_register(ctx->sensor, 0x503D);
}

static void hbprobe_ov2710_sensor_close(hbprobe_ov2710_sensor_t *ctx)
{
    if (ctx->sensor != NULL) {
        (void)hbprobe_ov2710_stream(ctx->sensor, false);
        (void)hbprobe_ov2710_test_pattern(ctx->sensor, false);
        (void)esp_cam_sensor_del_dev(ctx->sensor);
        ctx->sensor = NULL;
    }
    if (ctx->sccb != NULL) {
        (void)esp_sccb_del_i2c_io(ctx->sccb);
        ctx->sccb = NULL;
    }
    if (ctx->i2c_bus != NULL) {
        (void)i2c_del_master_bus(ctx->i2c_bus);
        ctx->i2c_bus = NULL;
    }
}

static void hbprobe_ov2710_sample_diag(hbprobe_ov2710_csi_diag_t *diag)
{
    diag->phy_rx = MIPI_CSI_HOST.phy_rx.val;
    diag->phy_stopstate = MIPI_CSI_HOST.phy_stopstate.val;
    diag->samples++;
    diag->clock_hs_samples += MIPI_CSI_HOST.phy_rx.phy_rxclkactivehs;
    diag->clock_not_ulps_samples += MIPI_CSI_HOST.phy_rx.phy_rxulpsclknot;
    diag->clock_stop_samples += MIPI_CSI_HOST.phy_stopstate.phy_stopstateclk;
    diag->data0_stop_samples +=
        MIPI_CSI_HOST.phy_stopstate.phy_stopstatedata_0;
    diag->phy_rx_seen |= diag->phy_rx;
    diag->phy_stopstate_seen |= diag->phy_stopstate;
    const uint32_t bridge_depth = MIPI_CSI_BRIDGE.buf_flow_ctl.csi_buf_depth;
    if (bridge_depth > diag->bridge_depth_max) {
        diag->bridge_depth_max = bridge_depth;
    }
    diag->bridge_depth_nonzero_samples += bridge_depth != 0;
    diag->int_main |= MIPI_CSI_HOST.int_st_main.val;
    diag->phy_fatal |= MIPI_CSI_HOST.int_st_phy_fatal.val;
    diag->pkt_fatal |= MIPI_CSI_HOST.int_st_pkt_fatal.val;
    diag->phy |= MIPI_CSI_HOST.int_st_phy.val;
    diag->frame_boundary |= MIPI_CSI_HOST.int_st_bndry_frame_fatal.val;
    diag->frame_sequence |= MIPI_CSI_HOST.int_st_seq_frame_fatal.val;
    diag->frame_crc |= MIPI_CSI_HOST.int_st_crc_frame_fatal.val;
    diag->payload_crc |= MIPI_CSI_HOST.int_st_pld_crc_fatal.val;
    diag->data_id |= MIPI_CSI_HOST.int_st_data_id.val;
    diag->ecc_corrected |= MIPI_CSI_HOST.int_st_ecc_corrected.val;
    diag->bridge_int_raw |= MIPI_CSI_BRIDGE.int_raw.val;
}

static void hbprobe_ov2710_log_diag(const hbprobe_ov2710_csi_diag_t *diag)
{
    ESP_LOGI(TAG, "PHY rx=%08" PRIx32 " stop=%08" PRIx32
             " host_lanes=%08" PRIx32,
             diag->phy_rx, diag->phy_stopstate, MIPI_CSI_HOST.n_lanes.val);
    ESP_LOGI(TAG, "PHY samples=%" PRIu32 " clk_hs=%" PRIu32
             " clk_not_ulps=%" PRIu32 " clk_stop=%" PRIu32
             " data0_stop=%" PRIu32,
             diag->samples, diag->clock_hs_samples,
             diag->clock_not_ulps_samples, diag->clock_stop_samples,
             diag->data0_stop_samples);
    ESP_LOGI(TAG, "PHY seen rx=%08" PRIx32 " stop=%08" PRIx32
             " bridge_depth_max=%" PRIu32 " depth_nonzero=%" PRIu32,
             diag->phy_rx_seen, diag->phy_stopstate_seen,
             diag->bridge_depth_max, diag->bridge_depth_nonzero_samples);
    ESP_LOGI(TAG, "CSI errors main=%08" PRIx32 " phy_fatal=%08" PRIx32
             " pkt_fatal=%08" PRIx32 " phy=%08" PRIx32,
             diag->int_main, diag->phy_fatal, diag->pkt_fatal, diag->phy);
    ESP_LOGI(TAG, "frame boundary=%08" PRIx32 " sequence=%08" PRIx32
             " frame_crc=%08" PRIx32 " payload_crc=%08" PRIx32,
             diag->frame_boundary, diag->frame_sequence, diag->frame_crc,
             diag->payload_crc);
    ESP_LOGI(TAG, "packet data_id=%08" PRIx32 " ecc_fixed=%08" PRIx32
             " bridge_cfg=%08" PRIx32 " bridge_raw=%08" PRIx32,
             diag->data_id, diag->ecc_corrected,
             MIPI_CSI_BRIDGE.frame_cfg.val, diag->bridge_int_raw);
    ESP_LOGI(TAG, "bridge en=%08" PRIx32 " data_type=%08" PRIx32
             " dma_req=%08" PRIx32,
             MIPI_CSI_BRIDGE.csi_en.val, MIPI_CSI_BRIDGE.data_type_cfg.val,
             MIPI_CSI_BRIDGE.dma_req_cfg.val);
}

#if HBPROBE_ENABLE_UVC_H264
static const char *hbprobe_ov2710_route_name(
    hbprobe_uvc_capture_route_t route)
{
    switch (route) {
    case HBPROBE_UVC_CAPTURE_ROUTE_YUV420:
        return "YUV420/H264";
    case HBPROBE_UVC_CAPTURE_ROUTE_RGB565:
        return "RGB565/MJPEG";
    case HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10:
        return "RAW10/HDR Still";
    default:
        return "invalid";
    }
}

static uint8_t *IRAM_ATTR hbprobe_ov2710_claim_capture_buffer(
    hbprobe_ov2710_rx_context_t *ctx)
{
    uint32_t available = __atomic_load_n(&ctx->free_buffer_mask,
                                          __ATOMIC_ACQUIRE);
    while (available != 0) {
        uint32_t const bit = available & (0U - available);
        uint32_t const desired = available & ~bit;
        if (__atomic_compare_exchange_n(&ctx->free_buffer_mask, &available,
                                        desired, false, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE)) {
            unsigned const index = (unsigned)__builtin_ctz(bit);
            return ctx->capture_buffers[index];
        }
    }
    return NULL;
}

static bool IRAM_ATTR hbprobe_ov2710_release_capture_buffer(
    hbprobe_ov2710_rx_context_t *ctx, uint8_t *buffer)
{
    for (unsigned i = 0; i < HBPROBE_OV2710_UVC_CAPTURE_BUFFERS; ++i) {
        if (ctx->capture_buffers[i] == buffer) {
            uint32_t const bit = 1U << i;
            uint32_t const previous = __atomic_fetch_or(
                &ctx->free_buffer_mask, bit, __ATOMIC_RELEASE);
            return (previous & bit) == 0;
        }
    }
    return false;
}
#endif

static bool IRAM_ATTR hbprobe_ov2710_get_new_trans(
    esp_cam_ctlr_handle_t handle, esp_cam_ctlr_trans_t *trans, void *user_data)
{
    (void)handle;
    hbprobe_ov2710_rx_context_t *ctx = user_data;
    __atomic_fetch_add(&ctx->get_count, 1U, __ATOMIC_RELAXED);
#if HBPROBE_ENABLE_UVC_H264
    if (ctx->continuous) {
        uint8_t *buffer = hbprobe_ov2710_claim_capture_buffer(ctx);
        if (buffer == NULL) {
            /* Leaving the transaction empty makes the CSI driver use its
             * private backup sink.  Consecutive dropped frames therefore
             * never race a cache sync against DMA into an application slot. */
            trans->buffer = NULL;
            trans->buflen = 0;
            __atomic_fetch_add(&ctx->dropped_frames, 1U, __ATOMIC_RELAXED);
            __atomic_fetch_add(&ctx->overflow_frames, 1U, __ATOMIC_RELAXED);
            return false;
        }
        trans->buffer = buffer;
        trans->buflen = ctx->frame_bytes;
        return false;
    }
#endif
    trans->buffer = ctx->trans.buffer;
    trans->buflen = ctx->trans.buflen;
    return false;
}

static bool IRAM_ATTR hbprobe_ov2710_trans_finished(
    esp_cam_ctlr_handle_t handle, esp_cam_ctlr_trans_t *trans, void *user_data)
{
    (void)handle;
    hbprobe_ov2710_rx_context_t *ctx = user_data;
#if HBPROBE_ENABLE_UVC_H264
    if (ctx->continuous) {
        BaseType_t task_woken = pdFALSE;
        if (trans == NULL || trans->buffer == NULL) {
            return false;
        }
        hbprobe_ov2710_ready_frame_t ready = {
            .buffer = trans->buffer,
            .received_size = trans->received_size,
        };
        if (xQueueSendFromISR(ctx->ready_frames, &ready, &task_woken) !=
            pdTRUE) {
            (void)hbprobe_ov2710_release_capture_buffer(ctx, trans->buffer);
            __atomic_fetch_add(&ctx->dropped_frames, 1U, __ATOMIC_RELAXED);
            __atomic_fetch_add(&ctx->overflow_frames, 1U, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&ctx->done_count, 1U, __ATOMIC_RELEASE);
        }
        return task_woken == pdTRUE;
    }
#endif
    ctx->received_size = trans != NULL ? trans->received_size : 0;
    __atomic_fetch_add(&ctx->done_count, 1U, __ATOMIC_RELEASE);

    BaseType_t task_woken = pdFALSE;
    if (ctx->waiter != NULL) {
        vTaskNotifyGiveFromISR(ctx->waiter, &task_woken);
    }
    return task_woken == pdTRUE;
}

static uint32_t hbprobe_ov2710_fnv1a(const uint8_t *data, size_t size)
{
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < size; i++) {
        hash = (hash ^ data[i]) * 16777619U;
    }
    return hash;
}

#if HBPROBE_ENABLE_UVC_H264
static void hbprobe_yuv420_to_preview_yuy2(const uint8_t *yuv,
                                           uint8_t *preview)
{
    /* The ISP/H.264 native format stores U,Y0,Y1 on one line and V,Y0,Y1 on
     * the next.  Downsample by the integer sensor/preview ratios and repack to
     * Y0,U,Y1,V.  This is fixed format conversion only; no AE/AWB/AF
     * algorithm is enabled. */
    const size_t yuv_stride = HBPROBE_OV2710_H_RES * 3U / 2U;
    const size_t scale_x =
        HBPROBE_OV2710_H_RES / HBPROBE_UVC_PREVIEW_H_RES;
    const size_t scale_y =
        HBPROBE_OV2710_V_RES / HBPROBE_UVC_PREVIEW_V_RES;
    for (size_t row = 0; row < HBPROBE_UVC_PREVIEW_V_RES; ++row) {
        const size_t src_y = row * scale_y;
        const size_t chroma_y = src_y & ~(size_t)1U;
        const uint8_t *src_luma = yuv + src_y * yuv_stride;
        const uint8_t *src_u = yuv + chroma_y * yuv_stride;
        const uint8_t *src_v = src_u + yuv_stride;
        uint8_t *dst = preview + row * HBPROBE_UVC_PREVIEW_H_RES * 2U;
        for (size_t x = 0; x < HBPROBE_UVC_PREVIEW_H_RES; x += 2U) {
            const size_t sx0 = x * scale_x;
            const size_t sx1 = (x + 1U) * scale_x;
            const size_t y0_index = (sx0 / 2U) * 3U + 1U + (sx0 & 1U);
            const size_t y1_index = (sx1 / 2U) * 3U + 1U + (sx1 & 1U);
            const size_t chroma_index = (sx0 / 2U) * 3U;
            dst[0] = src_luma[y0_index];
            dst[1] = src_u[chroma_index];
            dst[2] = src_luma[y1_index];
            dst[3] = src_v[chroma_index];
            dst += 4;
        }
    }
}

static void hbprobe_yuv420_to_still_yuy2(const uint8_t *yuv,
                                         uint8_t *still)
{
    const size_t yuv_stride = HBPROBE_OV2710_H_RES * 3U / 2U;
    for (size_t row = 0; row < HBPROBE_OV2710_V_RES; ++row) {
        const size_t chroma_y = row & ~(size_t)1U;
        const uint8_t *src_luma = yuv + row * yuv_stride;
        const uint8_t *src_u = yuv + chroma_y * yuv_stride;
        const uint8_t *src_v = src_u + yuv_stride;
        uint8_t *dst = still + row * HBPROBE_OV2710_H_RES * 2U;
        for (size_t pair = 0; pair < HBPROBE_OV2710_H_RES / 2U;
             ++pair) {
            const size_t src = pair * 3U;
            dst[0] = src_luma[src + 1U];
            dst[1] = src_u[src];
            dst[2] = src_luma[src + 2U];
            dst[3] = src_v[src];
            dst += 4;
        }
    }
}

typedef struct {
    const uint8_t *source;
    hbprobe_uvc_preview_config_t config;
    TaskHandle_t waiter;
    esp_err_t result;
    uint32_t convert_us;
    uint32_t encode_us;
    uint32_t submit_us;
} hbprobe_uvc_preview_job_t;

typedef struct {
    QueueHandle_t jobs;
} hbprobe_uvc_preview_worker_t;

typedef struct {
    hbprobe_uvc_preview_config_t config;
    int64_t next_frame_us;
    bool enabled;
    uint32_t preview_frames;
    uint32_t h264_frames;
} hbprobe_ov2710_hdr_keepalive_t;

typedef struct {
    const uint8_t *frames[HBPROBE_HDR_FRAME_COUNT];
    size_t frame_bytes;
    hbprobe_hdr_config_t config;
    uint8_t *rgb565;
    size_t rgb565_capacity;
    uint16_t first_row;
    uint16_t end_row;
    hbprobe_hdr_stats_t stats;
    hbprobe_hdr_result_t result;
    SemaphoreHandle_t done;
} hbprobe_ov2710_hdr_merge_job_t;

static void hbprobe_uvc_preview_worker_task(void *arg)
{
    hbprobe_uvc_preview_worker_t *worker = arg;
    for (;;) {
        hbprobe_uvc_preview_job_t *job = NULL;
        if (xQueueReceive(worker->jobs, &job, portMAX_DELAY) != pdTRUE ||
            job == NULL) {
            continue;
        }

        uint8_t *preview_output = NULL;
        size_t preview_capacity = 0;
        int64_t const acquire_started_us = esp_timer_get_time();
        job->result = hbprobe_uvc_preview_buffer_acquire(
            &job->config, &preview_output, &preview_capacity);
        job->submit_us = (uint32_t)(esp_timer_get_time() -
                                    acquire_started_us);
        if (job->result != ESP_OK) {
            xTaskNotifyGive(job->waiter);
            continue;
        }

        size_t output_size = 0;
        if (job->config.format_index == HBPROBE_UVC_PREVIEW_FORMAT_YUY2) {
            int64_t const convert_started_us = esp_timer_get_time();
            hbprobe_yuv420_to_preview_yuy2(job->source, preview_output);
            job->convert_us = (uint32_t)(esp_timer_get_time() -
                                         convert_started_us);
            output_size = HBPROBE_UVC_PREVIEW_BYTES;
        } else {
            job->convert_us = 0;
            job->result = hbprobe_uvc_mjpeg_encode_rgb565(
                job->source, HBPROBE_OV2710_RGB565_BYTES, preview_output,
                preview_capacity, &output_size, &job->encode_us);
            if (job->result != ESP_OK) {
                hbprobe_uvc_preview_buffer_cancel(preview_output);
                xTaskNotifyGive(job->waiter);
                continue;
            }
        }

        int64_t const submit_started_us = esp_timer_get_time();
        job->result = hbprobe_uvc_preview_buffer_submit(
            &job->config, preview_output, output_size);
        job->submit_us += (uint32_t)(esp_timer_get_time() -
                                     submit_started_us);
        xTaskNotifyGive(job->waiter);
    }
}

static void hbprobe_ov2710_hdr_merge_worker(void *arg)
{
    hbprobe_ov2710_hdr_merge_job_t *job = arg;
    job->result = hbprobe_hdr_merge_raw10_bggr_rows(
        job->frames, job->frame_bytes, &job->config, job->rgb565,
        job->rgb565_capacity, job->first_row, job->end_row, &job->stats);
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

static void hbprobe_ov2710_hdr_keepalive(
    hbprobe_ov2710_hdr_keepalive_t *keepalive, bool force)
{
    if (keepalive == NULL || !keepalive->enabled) {
        return;
    }
    int64_t const now_us = esp_timer_get_time();
    if (!force && now_us < keepalive->next_frame_us) {
        return;
    }

    if (keepalive->config.format_index == HBPROBE_UVC_PREVIEW_FORMAT_YUY2 &&
        s_hdr_preview_freeze != NULL && s_hdr_preview_freeze_valid) {
        uint8_t *output = NULL;
        size_t capacity = 0;
        esp_err_t ret = hbprobe_uvc_preview_buffer_acquire(
            &keepalive->config, &output, &capacity);
        if (ret == ESP_OK && capacity >= HBPROBE_UVC_PREVIEW_BYTES) {
            memcpy(output, s_hdr_preview_freeze, HBPROBE_UVC_PREVIEW_BYTES);
            ret = hbprobe_uvc_preview_buffer_submit(
                &keepalive->config, output, HBPROBE_UVC_PREVIEW_BYTES);
            if (ret == ESP_OK) {
                keepalive->preview_frames++;
            }
        } else if (output != NULL) {
            hbprobe_uvc_preview_buffer_cancel(output);
        }
        if (ret == ESP_ERR_INVALID_STATE) {
            keepalive->config.format_index = 0;
        }
    }
    if (hbprobe_uvc_h264_keepalive_submit() == ESP_OK) {
        keepalive->h264_frames++;
    }

    uint32_t interval_us = keepalive->config.interval_100ns / 10U;
    if (interval_us < 50000U || interval_us > 250000U) {
        interval_us = 100000U;
    }
    keepalive->next_frame_us = now_us + interval_us;
}

static esp_err_t hbprobe_ov2710_hdr_receive_frame(
    hbprobe_ov2710_rx_context_t *rx, size_t frame_bytes,
    hbprobe_ov2710_ready_frame_t *ready)
{
    ESP_RETURN_ON_FALSE(rx != NULL && ready != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "invalid HDR receive arguments");
    memset(ready, 0, sizeof(*ready));
    ESP_RETURN_ON_FALSE(
        xQueueReceive(rx->ready_frames, ready,
                      pdMS_TO_TICKS(HBPROBE_OV2710_CAPTURE_TIMEOUT_MS)) ==
            pdTRUE,
        ESP_ERR_TIMEOUT, TAG, "HDR frame receive timeout");
    if (ready->received_size != frame_bytes) {
        (void)hbprobe_ov2710_release_capture_buffer(rx, ready->buffer);
        ready->buffer = NULL;
        return ESP_ERR_INVALID_SIZE;
    }
    esp_err_t const ret = esp_cache_msync(
        ready->buffer, frame_bytes,
        ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    if (ret != ESP_OK) {
        (void)hbprobe_ov2710_release_capture_buffer(rx, ready->buffer);
        ready->buffer = NULL;
    }
    return ret;
}

static void hbprobe_ov2710_hdr_release_frames(
    hbprobe_ov2710_rx_context_t *rx,
    hbprobe_ov2710_ready_frame_t frames[HBPROBE_HDR_FRAME_COUNT])
{
    for (unsigned i = 0; i < HBPROBE_HDR_FRAME_COUNT; ++i) {
        if (frames[i].buffer != NULL) {
            (void)hbprobe_ov2710_release_capture_buffer(rx, frames[i].buffer);
            frames[i].buffer = NULL;
        }
    }
}

static bool hbprobe_ov2710_hdr_progress(void *context,
                                        uint16_t completed_rows,
                                        uint16_t total_rows)
{
    hbprobe_ov2710_hdr_keepalive(
        (hbprobe_ov2710_hdr_keepalive_t *)context, false);
    (void)completed_rows;
    (void)total_rows;
    /* The UVC source task runs above IDLE0.  A one-tick block every 64 output
     * rows keeps USB and the task watchdog healthy during the CPU-only merge,
     * while the route check makes a canceled Windows Still request cheap. */
    vTaskDelay(1);
    return hbprobe_uvc_capture_route_snapshot() ==
           HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10;
}

static esp_err_t hbprobe_ov2710_capture_hdr_still(
    esp_cam_sensor_device_t *sensor, hbprobe_ov2710_rx_context_t *rx,
    hbprobe_ov2710_ready_frame_t initial, size_t frame_bytes)
{
    esp_err_t ret = ESP_FAIL;
    hbprobe_uvc_still_frame_t still = {0};
    hbprobe_ov2710_hdr_sensor_state_t sensor_state = {0};
    hbprobe_ov2710_ready_frame_t bracket[HBPROBE_HDR_FRAME_COUNT] = {0};
    hbprobe_ov2710_hdr_keepalive_t keepalive = {0};
    uint8_t *rgb565 = NULL;
    bool initial_owned = initial.buffer != NULL;
    bool sensor_snapshot_valid = false;
    bool sensor_restored = false;

    ret = hbprobe_uvc_still_buffer_acquire(&still);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    if (still.format_index != HBPROBE_UVC_PREVIEW_FORMAT_MJPEG) {
        ret = ESP_ERR_NOT_SUPPORTED;
        goto cleanup;
    }
    keepalive.enabled = true;
    if (!s_hdr_preview_freeze_valid ||
        hbprobe_uvc_preview_config_snapshot(&keepalive.config) != ESP_OK ||
        keepalive.config.format_index != HBPROBE_UVC_PREVIEW_FORMAT_YUY2) {
        memset(&keepalive.config, 0, sizeof(keepalive.config));
    }
    hbprobe_ov2710_hdr_keepalive(&keepalive, true);
    rgb565 = heap_caps_aligned_alloc(
        HBPROBE_OV2710_BUFFER_ALIGNMENT, HBPROBE_OV2710_RGB565_BYTES,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (rgb565 == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    ESP_LOGI(TAG, "HDR workspace allocated: free PSRAM=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));

    ret = hbprobe_ov2710_hdr_snapshot_sensor(sensor, &sensor_state);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    sensor_snapshot_valid = true;
    uint32_t exposure[HBPROBE_HDR_FRAME_COUNT] = {
        sensor_state.exposure_lines16 / 4U,
        sensor_state.exposure_lines16,
        sensor_state.exposure_lines16 * 4U,
    };
    if (exposure[0] < HBPROBE_OV2710_HDR_MIN_EXPOSURE_LINES16) {
        exposure[0] = HBPROBE_OV2710_HDR_MIN_EXPOSURE_LINES16;
    }
    if (exposure[2] > HBPROBE_OV2710_HDR_MAX_EXPOSURE_LINES16 ||
        exposure[2] < sensor_state.exposure_lines16) {
        exposure[2] = HBPROBE_OV2710_HDR_MAX_EXPOSURE_LINES16;
    }
    ESP_LOGI(TAG,
             "HDR bracket exposure lines16: short=%" PRIu32
             " base=%" PRIu32 " long=%" PRIu32 " gain=%02x%02x",
             exposure[0], exposure[1], exposure[2], sensor_state.gain[0],
             sensor_state.gain[1]);

    int64_t const capture_started_us = esp_timer_get_time();
    /* The RAW frame that selected this one-shot route was captured at the
     * snapshotted reference exposure.  Keep it as the middle bracket instead
     * of throwing it away and waiting through another complete exposure
     * pipeline.  With three CSI buffers we can retain base + short while the
     * final long frame is settling, then stop the sensor before fusion. */
    bracket[1] = initial;
    initial.buffer = NULL;
    initial_owned = false;

    ret = hbprobe_ov2710_hdr_set_exposure(sensor, &sensor_state, exposure[0]);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    const unsigned capture_index[2] = {0U, 2U};
    for (unsigned pass = 0; pass < 2U; ++pass) {
        const unsigned index = capture_index[pass];
        if (hbprobe_uvc_capture_route_snapshot() !=
            HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10) {
            ret = ESP_ERR_INVALID_STATE;
            goto cleanup;
        }
        for (unsigned settle = 0; settle < HBPROBE_OV2710_HDR_SETTLE_FRAMES;
             ++settle) {
            hbprobe_ov2710_ready_frame_t discarded = {0};
            ret = hbprobe_ov2710_hdr_receive_frame(rx, frame_bytes, &discarded);
            if (ret != ESP_OK) {
                goto cleanup;
            }
            (void)hbprobe_ov2710_release_capture_buffer(rx, discarded.buffer);
            hbprobe_ov2710_hdr_keepalive(&keepalive, false);
        }
        ret = hbprobe_ov2710_hdr_receive_frame(rx, frame_bytes,
                                               &bracket[index]);
        if (ret != ESP_OK) {
            goto cleanup;
        }
        hbprobe_ov2710_hdr_keepalive(&keepalive, false);
        if (pass == 0U) {
            ret = hbprobe_ov2710_hdr_set_exposure(
                sensor, &sensor_state, exposure[2]);
            if (ret != ESP_OK) {
                goto cleanup;
            }
        }
    }
    ESP_LOGI(TAG, "HDR bracket captured in %" PRIu32 " us",
             (uint32_t)(esp_timer_get_time() - capture_started_us));

    ret = hbprobe_ov2710_hdr_restore_sensor(sensor, &sensor_state);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    sensor_restored = true;
    /* The route is rebuilt after this one-shot capture.  Stop CSI traffic
     * while the CPU reads all three PSRAM frames and JPEG DMA reads RGB565. */
    ret = hbprobe_ov2710_stream(sensor, false);
    if (ret != ESP_OK) {
        goto cleanup;
    }

    const uint8_t *inputs[HBPROBE_HDR_FRAME_COUNT] = {
        bracket[0].buffer,
        bracket[1].buffer,
        bracket[2].buffer,
    };
    const hbprobe_hdr_config_t config = {
        .width = HBPROBE_OV2710_H_RES,
        .height = HBPROBE_OV2710_V_RES,
        .black_level = HBPROBE_OV2710_HDR_BLACK_LEVEL,
        .white_level = HBPROBE_OV2710_HDR_WHITE_LEVEL,
        .exposure_lines16 = {exposure[0], exposure[1], exposure[2]},
        .wb_gain_q10 = {1024, 1024, 1024},
        .ccm_q10 = {
            1024, 0, 0,
            0, 1024, 0,
            0, 0, 1024,
        },
        .progress_cb = hbprobe_ov2710_hdr_progress,
        .progress_context = &keepalive,
    };
    hbprobe_hdr_stats_t stats = {0};
    int64_t const merge_started_us = esp_timer_get_time();
    hbprobe_hdr_result_t hdr_ret = HBPROBE_HDR_NO_MEMORY;
    SemaphoreHandle_t const merge_done = xSemaphoreCreateBinary();
    hbprobe_ov2710_hdr_merge_job_t lower = {
        .frames = {inputs[0], inputs[1], inputs[2]},
        .frame_bytes = frame_bytes,
        .config = config,
        .rgb565 = rgb565,
        .rgb565_capacity = HBPROBE_OV2710_RGB565_BYTES,
        .first_row = HBPROBE_OV2710_V_RES / 2U,
        .end_row = HBPROBE_OV2710_V_RES,
        .result = HBPROBE_HDR_NO_MEMORY,
        .done = merge_done,
    };
    lower.config.progress_cb = NULL;
    lower.config.progress_context = NULL;
    bool parallel = false;
    if (merge_done != NULL) {
        parallel = xTaskCreatePinnedToCore(
                       hbprobe_ov2710_hdr_merge_worker, "hdr_merge_1",
                       HBPROBE_OV2710_HDR_WORKER_STACK_BYTES, &lower,
                       HBPROBE_UVC_PREVIEW_WORKER_PRIORITY, NULL, 1) == pdPASS;
    }
    if (parallel) {
        hdr_ret = hbprobe_hdr_merge_raw10_bggr_rows(
            inputs, frame_bytes, &config, rgb565,
            HBPROBE_OV2710_RGB565_BYTES, 0, HBPROBE_OV2710_V_RES / 2U,
            &stats);
        (void)xSemaphoreTake(merge_done, portMAX_DELAY);
        if (hdr_ret == HBPROBE_HDR_OK && lower.result != HBPROBE_HDR_OK) {
            hdr_ret = lower.result;
        }
    } else {
        hdr_ret = hbprobe_hdr_merge_raw10_bggr(
            inputs, frame_bytes, &config, rgb565,
            HBPROBE_OV2710_RGB565_BYTES, &stats);
    }
    if (merge_done != NULL) {
        vSemaphoreDelete(merge_done);
    }
    stats.merge_us = (uint32_t)(esp_timer_get_time() - merge_started_us);
    if (hdr_ret != HBPROBE_HDR_OK) {
        ret = hdr_ret == HBPROBE_HDR_NO_MEMORY ? ESP_ERR_NO_MEM :
                                                ESP_ERR_INVALID_ARG;
        goto cleanup;
    }

    size_t jpeg_size = 0;
    uint32_t encode_us = 0;
    ret = hbprobe_uvc_jpeg_encode_rgb565_quality(
        rgb565, HBPROBE_OV2710_RGB565_BYTES, still.buffer, still.capacity,
        HBPROBE_UVC_STILL_JPEG_QUALITY, &jpeg_size, &encode_us);
    hbprobe_ov2710_hdr_release_frames(rx, bracket);
    if (ret != ESP_OK) {
        goto cleanup;
    }
    ret = hbprobe_uvc_still_buffer_submit(&still, jpeg_size);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG,
                 "HDR Still queued bytes=%u merge_us=%" PRIu32
                 " jpeg_us=%" PRIu32
                 " keepalive preview/h264=%" PRIu32 "/%" PRIu32
                 " scene mean/min/max=%u/%u/%u",
                 (unsigned)jpeg_size, stats.merge_us, encode_us,
                 keepalive.preview_frames, keepalive.h264_frames,
                 stats.scene_mean, stats.scene_min, stats.scene_max);
    }

cleanup:
    if (initial_owned) {
        (void)hbprobe_ov2710_release_capture_buffer(rx, initial.buffer);
    }
    hbprobe_ov2710_hdr_release_frames(rx, bracket);
    if (sensor_snapshot_valid && !sensor_restored) {
        esp_err_t const restore_ret =
            hbprobe_ov2710_hdr_restore_sensor(sensor, &sensor_state);
        if (ret == ESP_OK) {
            ret = restore_ret;
        }
    }
    if (ret != ESP_OK && still.buffer != NULL) {
        hbprobe_uvc_still_buffer_cancel(still.buffer);
    }
    if (still.generation != 0) {
        hbprobe_uvc_still_capture_finished(still.generation);
    }
    heap_caps_free(rgb565);
    return ret;
}
#endif

static esp_err_t hbprobe_ov2710_capture(esp_cam_sensor_device_t *sensor,
                                        int receiver_rate_mbps,
                                        uint8_t mipi_ctrl01,
                                        bool uvc_mode,
                                        hbprobe_uvc_capture_route_t route)
{
    esp_err_t ret = ESP_FAIL;
    esp_ldo_channel_handle_t ldo = NULL;
    esp_cam_ctlr_handle_t cam = NULL;
    isp_proc_handle_t isp = NULL;
    uint8_t *frame = NULL;
#if HBPROBE_ENABLE_UVC_H264
    uint8_t *capture_frames[HBPROBE_OV2710_UVC_CAPTURE_BUFFERS] = {0};
    QueueHandle_t preview_jobs = NULL;
    TaskHandle_t preview_worker_task = NULL;
    hbprobe_uvc_preview_worker_t preview_worker = {0};
#endif
    bool cam_enabled = false;
    bool cam_started = false;
    bool sensor_streaming = false;
    bool isp_enabled = false;
    bool const rgb565_route =
        uvc_mode && route == HBPROBE_UVC_CAPTURE_ROUTE_RGB565;
    bool const hdr_raw_route =
        uvc_mode && route == HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10;
    const size_t frame_bytes =
        uvc_mode ? (rgb565_route ? HBPROBE_OV2710_RGB565_BYTES :
                    hdr_raw_route ? HBPROBE_OV2710_FRAME_BYTES :
                                    HBPROBE_OV2710_YUV420_BYTES) :
                   HBPROBE_OV2710_FRAME_BYTES;
    hbprobe_ov2710_csi_diag_t diag = {0};
    hbprobe_ov2710_rx_context_t rx = {
        .waiter = xTaskGetCurrentTaskHandle(),
    };

    esp_cam_sensor_format_t format = {0};
    ESP_GOTO_ON_FALSE(
        uvc_mode || route == HBPROBE_UVC_CAPTURE_ROUTE_YUV420,
        ESP_ERR_INVALID_ARG, cleanup, TAG, "non-UVC route must be RAW10");
    ESP_GOTO_ON_ERROR(esp_cam_sensor_get_format(sensor, &format), cleanup, TAG,
                      "get OV2710 format failed");
    ESP_GOTO_ON_FALSE(format.format == ESP_CAM_SENSOR_PIXFORMAT_RAW10 &&
                      format.width == HBPROBE_OV2710_H_RES &&
                      format.height == HBPROBE_OV2710_V_RES &&
                      format.mipi_info.lane_num == HBPROBE_OV2710_DATA_LANES &&
                      format.mipi_info.mipi_clk ==
                          HBPROBE_OV2710_LANE_RATE_MBPS * 1000000U,
                      ESP_ERR_INVALID_ARG, cleanup, TAG,
                      "unexpected OV2710 output format");
    ESP_LOGI(TAG, "CSI receiver test rate=%d Mbps 0x4801=0x%02x",
             receiver_rate_mbps, mipi_ctrl01);

    const esp_ldo_channel_config_t ldo_config = {
        .chan_id = HBPROBE_OV2710_LDO_CHANNEL,
        .voltage_mv = HBPROBE_OV2710_LDO_MV,
    };
    ESP_GOTO_ON_ERROR(esp_ldo_acquire_channel(&ldo_config, &ldo), cleanup, TAG,
                      "acquire MIPI PHY LDO failed");

    ESP_GOTO_ON_ERROR(hbprobe_ov2710_write_register(sensor, 0x4800, 0x24),
                      cleanup, TAG, "restore OV2710 MIPI mode failed");
    ESP_GOTO_ON_ERROR(hbprobe_ov2710_write_register(sensor, 0x4801,
                                                    mipi_ctrl01),
                      cleanup, TAG, "configure OV2710 packet header failed");

    const esp_cam_ctlr_csi_config_t csi_config = {
        .ctlr_id = 0,
        .clk_src = MIPI_CSI_PHY_CLK_SRC_PLL_F20M,
        .h_res = HBPROBE_OV2710_H_RES,
        .v_res = HBPROBE_OV2710_V_RES,
        .data_lane_num = HBPROBE_OV2710_DATA_LANES,
        .lane_bit_rate_mbps = receiver_rate_mbps,
        /* The P4 rev1.x CSI bridge cannot convert formats.  RAW10 conversion
         * happens in ISP, and both CSI color fields must exactly describe the
         * selected ISP output route. */
        .input_data_color_type =
            uvc_mode ? (rgb565_route ? CAM_CTLR_COLOR_RGB565 :
                        hdr_raw_route ? CAM_CTLR_COLOR_RAW10 :
                                        CAM_CTLR_COLOR_YUV420) :
                       CAM_CTLR_COLOR_RAW10,
        .output_data_color_type =
            uvc_mode ? (rgb565_route ? CAM_CTLR_COLOR_RGB565 :
                        hdr_raw_route ? CAM_CTLR_COLOR_RAW10 :
                                        CAM_CTLR_COLOR_YUV420) :
                       CAM_CTLR_COLOR_RAW10,
        .queue_items = 1,
        /* The private backup buffer is an intentional overflow sink for the
         * continuous UVC pipeline.  The diagnostic one-shot path never uses
         * it because its application buffer is always available. */
        .bk_buffer_dis = uvc_mode ? 0 : 1,
    };
    ESP_GOTO_ON_ERROR(esp_cam_new_csi_ctlr(&csi_config, &cam), cleanup, TAG,
                      "create RAW10 CSI receiver failed");

    frame = heap_caps_aligned_calloc(HBPROBE_OV2710_BUFFER_ALIGNMENT, 1,
                                     frame_bytes,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA |
                                         MALLOC_CAP_8BIT);
    ESP_GOTO_ON_FALSE(frame != NULL, ESP_ERR_NO_MEM, cleanup, TAG,
                      "allocate %u-byte PSRAM frame failed",
                      (unsigned)frame_bytes);
#if HBPROBE_ENABLE_UVC_H264
    if (uvc_mode) {
        capture_frames[0] = frame;
        for (size_t i = 1; i < HBPROBE_OV2710_UVC_CAPTURE_BUFFERS; ++i) {
            capture_frames[i] = heap_caps_aligned_calloc(
                HBPROBE_OV2710_BUFFER_ALIGNMENT, 1, frame_bytes,
                MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
            ESP_GOTO_ON_FALSE(capture_frames[i] != NULL, ESP_ERR_NO_MEM,
                              cleanup, TAG,
                              "allocate CSI capture buffer %u failed",
                              (unsigned)i);
        }
        rx.ready_frames = xQueueCreate(HBPROBE_OV2710_UVC_CAPTURE_BUFFERS,
                                       sizeof(hbprobe_ov2710_ready_frame_t));
        ESP_GOTO_ON_FALSE(rx.ready_frames != NULL, ESP_ERR_NO_MEM, cleanup, TAG,
                          "allocate continuous CSI queues failed");
        for (size_t i = 0; i < HBPROBE_OV2710_UVC_CAPTURE_BUFFERS; ++i) {
            rx.capture_buffers[i] = capture_frames[i];
        }
        rx.free_buffer_mask =
            (1U << HBPROBE_OV2710_UVC_CAPTURE_BUFFERS) - 1U;
        rx.continuous = true;

        preview_jobs = xQueueCreate(1, sizeof(hbprobe_uvc_preview_job_t *));
        ESP_GOTO_ON_FALSE(preview_jobs != NULL, ESP_ERR_NO_MEM, cleanup, TAG,
                          "allocate UVC Preview worker queue failed");
        preview_worker.jobs = preview_jobs;
        ESP_GOTO_ON_FALSE(
            xTaskCreatePinnedToCore(
                hbprobe_uvc_preview_worker_task, "uvc_preview",
                HBPROBE_UVC_PREVIEW_WORKER_STACK_BYTES, &preview_worker,
                HBPROBE_UVC_PREVIEW_WORKER_PRIORITY, &preview_worker_task, 1) ==
                pdPASS,
            ESP_ERR_NO_MEM, cleanup, TAG,
            "create UVC Preview worker failed");
        ESP_LOGI(TAG, "PSRAM after CSI buffers: free=%u largest=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(
                     MALLOC_CAP_SPIRAM));
    }
#endif
    memset(frame, 0xA5, frame_bytes);
    ESP_GOTO_ON_ERROR(esp_cache_msync(frame, frame_bytes,
                                      ESP_CACHE_MSYNC_FLAG_DIR_C2M),
                      cleanup, TAG, "flush DMA sentinel failed");
    rx.trans.buffer = frame;
    rx.trans.buflen = frame_bytes;
    rx.frame_bytes = frame_bytes;

    const esp_cam_ctlr_evt_cbs_t callbacks = {
        .on_get_new_trans = hbprobe_ov2710_get_new_trans,
        .on_trans_finished = hbprobe_ov2710_trans_finished,
    };
    ESP_GOTO_ON_ERROR(esp_cam_ctlr_register_event_callbacks(cam, &callbacks, &rx),
                      cleanup, TAG, "register CSI callbacks failed");

    const esp_isp_processor_cfg_t isp_config = {
        .clk_src = ISP_CLK_SRC_DEFAULT,
        .clk_hz = uvc_mode ? 240000000U : 80000000U,
        .input_data_source = ISP_INPUT_DATA_SOURCE_CSI,
        .input_data_color_type = ISP_COLOR_RAW10,
        .output_data_color_type =
            uvc_mode ? (rgb565_route ? ISP_COLOR_RGB565 :
                        hdr_raw_route ? ISP_COLOR_RAW10 : ISP_COLOR_YUV420) :
                       ISP_COLOR_RAW10,
        .yuv_std = ISP_YUV_CONV_STD_BT601,
        .has_line_start_packet = false,
        .has_line_end_packet = false,
        .h_res = HBPROBE_OV2710_H_RES,
        .v_res = HBPROBE_OV2710_V_RES,
        .bayer_order = COLOR_RAW_ELEMENT_ORDER_BGGR,
        .yuv_range = COLOR_RANGE_LIMIT,
        .flags.bypass_isp = (uvc_mode && !hdr_raw_route) ? 0 : 1,
    };
    ESP_GOTO_ON_ERROR(esp_isp_new_processor(&isp_config, &isp), cleanup, TAG,
                      "create CSI ISP processor failed");
    if (uvc_mode && !hdr_raw_route) {
        ESP_GOTO_ON_ERROR(esp_isp_enable(isp), cleanup, TAG,
                          "enable RAW10 UVC ISP failed");
        isp_enabled = true;
    }

    /* HADR_NUM is the number of 64-bit words in the CSI bridge output line. */
    MIPI_CSI_BRIDGE.frame_cfg.hadr_num =
        uvc_mode ? (rgb565_route ? HBPROBE_OV2710_RGB565_LINE_WORDS64 :
                    hdr_raw_route ? HBPROBE_OV2710_LINE_WORDS64 :
                                    HBPROBE_OV2710_YUV420_LINE_WORDS64) :
                   HBPROBE_OV2710_LINE_WORDS64;
    MIPI_CSI_BRIDGE.frame_cfg.vadr_num = HBPROBE_OV2710_V_RES;
    MIPI_CSI_BRIDGE.frame_cfg.has_hsync_e = format.mipi_info.line_sync_en;
    MIPI_CSI_BRIDGE.frame_cfg.vadr_num_check = 0;
    hbprobe_ov2710_sample_diag(&diag);
    memset(&diag, 0, sizeof(diag));
    MIPI_CSI_BRIDGE.int_clr.val = 0x3FU;
    MIPI_CSI_HOST.int_msk_phy_fatal.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_pkt_fatal.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_phy.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_bndry_frame_fatal.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_seq_frame_fatal.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_crc_frame_fatal.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_pld_crc_fatal.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_data_id.val = UINT32_MAX;
    MIPI_CSI_HOST.int_msk_ecc_corrected.val = UINT32_MAX;

    ESP_GOTO_ON_ERROR(esp_cam_ctlr_enable(cam), cleanup, TAG,
                      "enable CSI receiver failed");
    cam_enabled = true;
    (void)ulTaskNotifyTake(pdTRUE, 0);
    ESP_GOTO_ON_ERROR(esp_cam_ctlr_start(cam), cleanup, TAG,
                      "start CSI receiver failed");
    cam_started = true;

    /* Arm ISP, CSI bridge and GDMA before the sensor emits packets.  This is
     * the ordering used by esp-video and prevents a partial first frame from
     * tripping the ISP H/V-size checker during receiver startup. */
    sensor_streaming = true;
    ESP_GOTO_ON_ERROR(hbprobe_ov2710_stream(sensor, true), cleanup, TAG,
                      "start OV2710 stream failed");
    vTaskDelay(pdMS_TO_TICKS(5));
    ESP_GOTO_ON_ERROR(hbprobe_ov2710_log_register(sensor, 0x3008), cleanup, TAG,
                      "read streaming 0x3008 failed");
    ESP_GOTO_ON_ERROR(hbprobe_ov2710_log_register(sensor, 0x4201), cleanup, TAG,
                      "read streaming 0x4201 failed");
    ESP_GOTO_ON_ERROR(hbprobe_ov2710_log_register(sensor, 0x4202), cleanup, TAG,
                      "read streaming 0x4202 failed");
    ESP_GOTO_ON_ERROR(hbprobe_ov2710_log_register(sensor, 0x4800), cleanup, TAG,
                      "read streaming 0x4800 failed");
    ESP_GOTO_ON_ERROR(hbprobe_ov2710_log_register(sensor, 0x4801), cleanup, TAG,
                      "read streaming 0x4801 failed");

#if HBPROBE_ENABLE_UVC_H264
    if (uvc_mode) {
        int64_t next_preview_us = 0;
        int64_t next_h264_us = 0;
        uint32_t preview_schedule_epoch = 0;
        uint32_t processed_frames = 0;
        uint32_t preview_frames = 0;
        uint64_t preview_convert_total_us = 0;
        uint64_t preview_encode_total_us = 0;
        uint64_t preview_submit_total_us = 0;
        uint32_t preview_convert_max_us = 0;
        uint32_t preview_encode_max_us = 0;
        uint32_t preview_submit_max_us = 0;
        ret = ESP_OK;
        while (ret == ESP_OK) {
            hbprobe_ov2710_ready_frame_t ready = {0};
            if (xQueueReceive(rx.ready_frames, &ready,
                              pdMS_TO_TICKS(
                                  HBPROBE_OV2710_CAPTURE_TIMEOUT_MS)) !=
                pdTRUE) {
                ret = ESP_ERR_TIMEOUT;
                break;
            }
            hbprobe_ov2710_ready_frame_t newer = {0};
            while (xQueueReceive(rx.ready_frames, &newer, 0) == pdTRUE) {
                (void)hbprobe_ov2710_release_capture_buffer(&rx,
                                                            ready.buffer);
                ready = newer;
                __atomic_fetch_add(&rx.dropped_frames, 1U,
                                   __ATOMIC_RELAXED);
                __atomic_fetch_add(&rx.superseded_frames, 1U,
                                   __ATOMIC_RELAXED);
            }
            if (ready.received_size != frame_bytes) {
                (void)hbprobe_ov2710_release_capture_buffer(&rx,
                                                            ready.buffer);
                ret = ESP_ERR_INVALID_SIZE;
                break;
            }

            hbprobe_uvc_capture_route_t const requested_route =
                hbprobe_uvc_capture_route_snapshot();
            if (requested_route != route) {
                if (requested_route == HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10 &&
                    route == HBPROBE_UVC_CAPTURE_ROUTE_YUV420 &&
                    s_hdr_preview_freeze != NULL) {
                    esp_err_t const freeze_sync = esp_cache_msync(
                        ready.buffer, frame_bytes,
                        ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                            ESP_CACHE_MSYNC_FLAG_INVALIDATE);
                    if (freeze_sync == ESP_OK) {
                        hbprobe_yuv420_to_preview_yuy2(
                            ready.buffer, s_hdr_preview_freeze);
                        s_hdr_preview_freeze_valid = true;
                    } else {
                        s_hdr_preview_freeze_valid = false;
                        ESP_LOGW(TAG, "HDR Preview freeze sync failed: %s",
                                 esp_err_to_name(freeze_sync));
                    }
                }
                (void)hbprobe_ov2710_release_capture_buffer(&rx,
                                                            ready.buffer);
                ESP_LOGI(TAG, "UVC route switch %s -> %s requested",
                         hbprobe_ov2710_route_name(route),
                         hbprobe_ov2710_route_name(requested_route));
                ret = ESP_ERR_NOT_FINISHED;
                break;
            }

            /* IDF 6.2's CSI completion callback publishes received_size only
             * after its cache sync, so that sync can cover zero bytes.  Do an
             * explicit post-DMA invalidate before CPU or encoder access. */
            esp_err_t const sync_ret = esp_cache_msync(
                ready.buffer, frame_bytes,
                ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                    ESP_CACHE_MSYNC_FLAG_INVALIDATE);
            if (sync_ret != ESP_OK) {
                (void)hbprobe_ov2710_release_capture_buffer(&rx,
                                                            ready.buffer);
                ESP_LOGE(TAG, "invalidate completed CSI buffer failed: %s",
                         esp_err_to_name(sync_ret));
                ret = sync_ret;
                break;
            }

            if (hdr_raw_route) {
                esp_err_t const hdr_capture_ret =
                    hbprobe_ov2710_capture_hdr_still(sensor, &rx, ready,
                                                     frame_bytes);
                if (hdr_capture_ret != ESP_OK) {
                    ESP_LOGW(TAG, "HDR Still capture aborted: %s",
                             esp_err_to_name(hdr_capture_ret));
                }
                /* HDR is a one-shot route.  The UVC state has already been
                 * restored to the live route by capture_finished(). */
                ret = ESP_ERR_NOT_FINISHED;
                break;
            }

            bool still_consumed_frame = false;
            hbprobe_uvc_still_frame_t still_frame = {0};
            esp_err_t const still_acquire =
                hbprobe_uvc_still_buffer_acquire(&still_frame);
            if (still_acquire == ESP_OK) {
                size_t still_size = 0;
                uint32_t convert_us = 0;
                uint32_t encode_us = 0;
                esp_err_t still_ret;
                if (still_frame.format_index ==
                    HBPROBE_UVC_PREVIEW_FORMAT_YUY2) {
                    if (still_frame.capacity <
                        HBPROBE_OV2710_H_RES * HBPROBE_OV2710_V_RES * 2U) {
                        still_ret = ESP_ERR_INVALID_SIZE;
                    } else {
                        int64_t const convert_started_us =
                            esp_timer_get_time();
                        hbprobe_yuv420_to_still_yuy2(
                            ready.buffer, still_frame.buffer);
                        convert_us = (uint32_t)(esp_timer_get_time() -
                                                convert_started_us);
                        still_size = HBPROBE_OV2710_H_RES *
                                     HBPROBE_OV2710_V_RES * 2U;
                        still_ret = ESP_OK;
                    }
                } else if (still_frame.format_index ==
                           HBPROBE_UVC_PREVIEW_FORMAT_MJPEG) {
                    still_ret = hbprobe_uvc_mjpeg_encode_rgb565(
                        ready.buffer, HBPROBE_OV2710_RGB565_BYTES,
                        still_frame.buffer, still_frame.capacity, &still_size,
                        &encode_us);
                } else {
                    still_ret = ESP_ERR_NOT_SUPPORTED;
                }
                uint32_t submit_us = 0;
                if (still_ret == ESP_OK) {
                    int64_t const submit_started_us = esp_timer_get_time();
                    still_ret = hbprobe_uvc_still_buffer_submit(
                        &still_frame, still_size);
                    submit_us = (uint32_t)(esp_timer_get_time() -
                                           submit_started_us);
                } else {
                    hbprobe_uvc_still_buffer_cancel(still_frame.buffer);
                }
                still_consumed_frame = true;
                if (still_ret == ESP_OK) {
                    ESP_LOGI(TAG,
                             "1080p Still queued fmt=%u bytes=%u "
                             "convert_us=%" PRIu32 " encode_us=%" PRIu32
                             " queue_us=%" PRIu32,
                             still_frame.format_index, (unsigned)still_size,
                             convert_us, encode_us, submit_us);
                } else {
                    ESP_LOGW(TAG,
                             "1080p Still aborted fmt=%u: %s "
                             "convert_us=%" PRIu32 " encode_us=%" PRIu32
                             " submit_us=%" PRIu32,
                             still_frame.format_index,
                             esp_err_to_name(still_ret), convert_us,
                             encode_us, submit_us);
                }
            }

            hbprobe_uvc_preview_config_t preview_config = {0};
            bool const preview_streaming =
                hbprobe_uvc_preview_config_snapshot(&preview_config) == ESP_OK;
            if (preview_streaming &&
                preview_schedule_epoch != preview_config.session_epoch) {
                next_preview_us = 0;
                preview_schedule_epoch = preview_config.session_epoch;
            }
            bool const h264_streaming = tud_video_n_streaming(
                0, HBPROBE_UVC_H264_STREAM_INDEX);
            int64_t const now_us = esp_timer_get_time();
            int64_t const preview_period_us = preview_streaming ?
                (int64_t)preview_config.interval_100ns / 10LL : 0;
            bool const preview_route_matches =
                preview_streaming &&
                ((rgb565_route &&
                  preview_config.format_index ==
                      HBPROBE_UVC_PREVIEW_FORMAT_MJPEG) ||
                 (!rgb565_route &&
                  preview_config.format_index ==
                      HBPROBE_UVC_PREVIEW_FORMAT_YUY2));
            bool const preview_due =
                preview_route_matches && !still_consumed_frame &&
                (next_preview_us == 0 || now_us >= next_preview_us);
            /* Windows' UVC media source commits the native H.264 pin while
             * opening only the MJPEG Color pin.  Do not run two hardware
             * codec paths merely because a bulk VS was committed: format 2
             * owns the live source until the host selects another format. */
            bool const mjpeg_route_active =
                rgb565_route && preview_route_matches;
            bool const h264_due =
                h264_streaming && !rgb565_route && !mjpeg_route_active &&
                (next_h264_us == 0 || now_us >= next_h264_us);

            hbprobe_uvc_preview_job_t preview_job = {
                .source = ready.buffer,
                .config = preview_config,
                .waiter = xTaskGetCurrentTaskHandle(),
                .result = ESP_ERR_NOT_FINISHED,
            };
            bool preview_job_pending = false;
            if (preview_due) {
                hbprobe_uvc_preview_job_t *preview_job_ptr = &preview_job;
                (void)ulTaskNotifyTake(pdTRUE, 0);
                preview_job_pending =
                    xQueueSend(preview_jobs, &preview_job_ptr, 0) == pdTRUE;
                if (next_preview_us == 0) {
                    next_preview_us = now_us;
                }
                do {
                    next_preview_us += preview_period_us;
                } while (next_preview_us <= now_us);
            } else if (!preview_streaming) {
                next_preview_us = 0;
                preview_schedule_epoch = 0;
            }

            esp_err_t h264_ret = ESP_OK;
            if (h264_due) {
                if (next_h264_us == 0) {
                    next_h264_us = now_us;
                }
                do {
                    next_h264_us += HBPROBE_UVC_H264_PERIOD_US;
                } while (next_h264_us <= now_us);
                h264_ret = hbprobe_uvc_h264_submit_yuv420(
                    ready.buffer, HBPROBE_OV2710_YUV420_BYTES);
            } else if (!h264_streaming) {
                next_h264_us = 0;
            }

            if (preview_job_pending) {
                while (ulTaskNotifyTake(
                           pdTRUE,
                           pdMS_TO_TICKS(
                               HBPROBE_UVC_PREVIEW_WORKER_TIMEOUT_MS)) == 0) {
                    ESP_LOGW(TAG,
                             "UVC Preview worker exceeded %u ms; retaining "
                             "the CSI buffer until it releases ownership",
                             HBPROBE_UVC_PREVIEW_WORKER_TIMEOUT_MS);
                }
                preview_convert_total_us += preview_job.convert_us;
                preview_encode_total_us += preview_job.encode_us;
                preview_submit_total_us += preview_job.submit_us;
                if (preview_job.convert_us > preview_convert_max_us) {
                    preview_convert_max_us = preview_job.convert_us;
                }
                if (preview_job.encode_us > preview_encode_max_us) {
                    preview_encode_max_us = preview_job.encode_us;
                }
                if (preview_job.submit_us > preview_submit_max_us) {
                    preview_submit_max_us = preview_job.submit_us;
                }
                preview_frames++;
                if ((preview_frames % 50U) == 0U) {
                    ESP_LOGI(TAG,
                             "Preview stats frames=%" PRIu32
                             " convert_avg_us=%" PRIu64
                             " convert_max_us=%" PRIu32
                             " encode_avg_us=%" PRIu64
                             " encode_max_us=%" PRIu32
                             " submit_avg_us=%" PRIu64
                             " submit_max_us=%" PRIu32 " fmt=%u",
                             preview_frames,
                             preview_convert_total_us / preview_frames,
                             preview_convert_max_us,
                             preview_encode_total_us / preview_frames,
                             preview_encode_max_us,
                             preview_submit_total_us / preview_frames,
                             preview_submit_max_us,
                             preview_job.config.format_index);
                }
                if (preview_job.result != ESP_OK &&
                    preview_job.result != ESP_ERR_INVALID_STATE &&
                    preview_job.result != ESP_ERR_NOT_FINISHED &&
                    preview_job.result != ESP_ERR_TIMEOUT &&
                    preview_job.result != ESP_ERR_INVALID_RESPONSE) {
                    ESP_GOTO_ON_ERROR(preview_job.result, cleanup, TAG,
                                      "YUY2/MJPEG UVC transfer failed");
                }
            }

            if (h264_ret != ESP_OK &&
                h264_ret != ESP_ERR_INVALID_STATE &&
                h264_ret != ESP_ERR_NOT_FINISHED) {
                ESP_GOTO_ON_ERROR(h264_ret, cleanup, TAG,
                                  "H.264/UVC transfer failed");
            }

            /* H.264 hardware and the Core 1 Preview worker have both stopped
             * reading this YUV420 frame, so CSI DMA may safely reclaim it. */
            ESP_GOTO_ON_FALSE(hbprobe_ov2710_release_capture_buffer(
                                  &rx, ready.buffer),
                              ESP_ERR_INVALID_STATE, cleanup, TAG,
                              "release YUV420 capture buffer failed");

            if (!h264_streaming && !preview_streaming) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }

            processed_frames++;
            if ((processed_frames % 250U) == 0U) {
                ESP_LOGI(TAG,
                         "continuous CSI processed=%" PRIu32
                         " captured=%" PRIu32 " dropped=%" PRIu32
                         " overflow=%" PRIu32 " superseded=%" PRIu32,
                         processed_frames,
                         __atomic_load_n(&rx.done_count, __ATOMIC_RELAXED),
                         __atomic_load_n(&rx.dropped_frames,
                                         __ATOMIC_RELAXED),
                         __atomic_load_n(&rx.overflow_frames,
                                         __ATOMIC_RELAXED),
                         __atomic_load_n(&rx.superseded_frames,
                                         __ATOMIC_RELAXED));
            }
        }
    } else
#endif
    {
    TickType_t deadline = xTaskGetTickCount() +
                          pdMS_TO_TICKS(HBPROBE_OV2710_CAPTURE_TIMEOUT_MS);
    while (__atomic_load_n(&rx.done_count, __ATOMIC_ACQUIRE) == 0) {
        if (ulTaskNotifyTake(pdTRUE,
                             pdMS_TO_TICKS(HBPROBE_OV2710_DIAG_POLL_MS)) != 0) {
            break;
        }
        hbprobe_ov2710_sample_diag(&diag);
        if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) {
            ret = ESP_ERR_TIMEOUT;
            goto cleanup;
        }
    }
    hbprobe_ov2710_sample_diag(&diag);
    ret = rx.received_size == frame_bytes ? ESP_OK : ESP_ERR_INVALID_SIZE;
    }

cleanup:
    if (sensor_streaming) {
        esp_err_t stream_ret = hbprobe_ov2710_stream(sensor, false);
        if (ret == ESP_OK && stream_ret != ESP_OK) {
            ret = stream_ret;
        }
        sensor_streaming = false;
    }
    if (cam_started) {
        (void)esp_cam_ctlr_stop(cam);
        cam_started = false;
    }
#if HBPROBE_ENABLE_UVC_H264
    rx.continuous = false;
#endif
    if (cam_enabled) {
        (void)esp_cam_ctlr_disable(cam);
    }
    if (cam != NULL) {
        hbprobe_ov2710_sample_diag(&diag);
    }
#if HBPROBE_ENABLE_UVC_H264
    if (preview_worker_task != NULL) {
        vTaskDelete(preview_worker_task);
        preview_worker_task = NULL;
    }
#endif

    if (frame != NULL && ret != ESP_ERR_NOT_FINISHED) {
        const size_t sync_size = rx.received_size > 0 &&
                                 rx.received_size < frame_bytes ?
                                     rx.received_size :
                                     frame_bytes;
        esp_err_t sync_ret = esp_cache_msync(frame, sync_size,
                                             ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                                                 ESP_CACHE_MSYNC_FLAG_INVALIDATE);
        if (sync_ret == ESP_OK) {
            size_t changed = 0;
            size_t first_changed = frame_bytes;
            size_t last_changed = 0;
            for (size_t i = 0; i < frame_bytes; i++) {
                if (frame[i] != 0xA5) {
                    if (first_changed == frame_bytes) {
                        first_changed = i;
                    }
                    last_changed = i;
                    changed++;
                }
            }
            ESP_LOGI(TAG, "DMA get=%" PRIu32 " done=%" PRIu32
                     " received=%u changed=%u first=%u last=%u fnv1a=%08" PRIx32,
                     __atomic_load_n(&rx.get_count, __ATOMIC_RELAXED),
                     __atomic_load_n(&rx.done_count, __ATOMIC_RELAXED),
                     (unsigned)rx.received_size,
                     (unsigned)changed, (unsigned)first_changed,
                     (unsigned)last_changed,
                     hbprobe_ov2710_fnv1a(frame, frame_bytes));
            if (changed > 0) {
                const size_t dump_offset = first_changed & ~(size_t)15U;
                const size_t dump_size = frame_bytes -
                                                 dump_offset <
                                             64U ?
                                             frame_bytes - dump_offset :
                                             64U;
                ESP_LOG_BUFFER_HEXDUMP(TAG, frame + dump_offset, dump_size,
                                       ESP_LOG_INFO);
            }
        } else if (ret == ESP_OK) {
            ret = sync_ret;
        }
    }
    if (ret != ESP_ERR_NOT_FINISHED) {
        hbprobe_ov2710_log_diag(&diag);
    }

    if (cam != NULL) {
        (void)esp_cam_ctlr_del(cam);
    }
    if (isp != NULL) {
        if (isp_enabled) {
            (void)esp_isp_disable(isp);
        }
        (void)esp_isp_del_processor(isp);
    }
#if HBPROBE_ENABLE_UVC_H264
    if (rx.ready_frames != NULL) {
        vQueueDelete(rx.ready_frames);
    }
    if (preview_jobs != NULL) {
        vQueueDelete(preview_jobs);
    }
#endif
    heap_caps_free(frame);
#if HBPROBE_ENABLE_UVC_H264
    for (size_t i = 1; i < HBPROBE_OV2710_UVC_CAPTURE_BUFFERS; ++i) {
        heap_caps_free(capture_frames[i]);
    }
#endif
    if (ldo != NULL) {
        (void)esp_ldo_release_channel(ldo);
    }
    return ret;
}

static void hbprobe_ov2710_csi_test_task(void *arg)
{
    (void)arg;
    hbprobe_ov2710_sensor_t sensor = {0};

    esp_err_t ret = hbprobe_ov2710_sensor_open(&sensor, true);
    if (ret == ESP_OK) {
        ret = hbprobe_ov2710_capture(sensor.sensor,
                                     HBPROBE_OV2710_LANE_RATE_MBPS, 0x0F, false,
                                     HBPROBE_UVC_CAPTURE_ROUTE_YUV420);
    }
    ESP_LOGI(TAG, "OV2710 CSI capture test: %s", esp_err_to_name(ret));

    hbprobe_ov2710_sensor_close(&sensor);
    hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_OV2710_DIAG);
    s_test_started = false;
    vTaskDelete(NULL);
}

esp_err_t hbprobe_ov2710_csi_test_start(void)
{
    if (s_test_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!hbprobe_csi_hw_owner_try_acquire(
            HBPROBE_CSI_HW_OWNER_OV2710_DIAG)) {
        return ESP_ERR_INVALID_STATE;
    }
    s_test_started = true;
    BaseType_t created = xTaskCreatePinnedToCore(
        hbprobe_ov2710_csi_test_task, "ov2710_csi",
        HBPROBE_OV2710_TASK_STACK_BYTES, NULL, HBPROBE_OV2710_TASK_PRIORITY,
        NULL, 0);
    if (created != pdPASS) {
        s_test_started = false;
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_OV2710_DIAG);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

#if HBPROBE_ENABLE_UVC_H264
static void hbprobe_ov2710_uvc_task(void *arg)
{
    (void)arg;
    uint32_t consecutive_failures = 0;

    for (;;) {
        hbprobe_ov2710_sensor_t sensor = {0};
        int64_t const attempt_started_us = esp_timer_get_time();
        esp_err_t ret = hbprobe_ov2710_sensor_open(
            &sensor, HBPROBE_OV2710_UVC_TEST_PATTERN);
        if (ret == ESP_OK) {
            do {
                hbprobe_uvc_capture_route_t const route =
                    hbprobe_uvc_capture_route_snapshot();
                ESP_LOGI(TAG, "building UVC source route=%s",
                         hbprobe_ov2710_route_name(route));
                ret = hbprobe_ov2710_capture(
                    sensor.sensor, HBPROBE_OV2710_LANE_RATE_MBPS, 0x0F, true,
                    route);

                /* Each route owns a different ISP/CSI format and buffer
                 * geometry.  Retire the old UVC generation before rebuilding
                 * so queued AUs cannot cross the source boundary. */
                hbprobe_uvc_h264_source_discontinuity();
            } while (ret == ESP_ERR_NOT_FINISHED);
        }
        int64_t const attempt_us = esp_timer_get_time() - attempt_started_us;
        hbprobe_ov2710_sensor_close(&sensor);

        if (attempt_us >= HBPROBE_OV2710_RECOVERY_STABLE_US) {
            consecutive_failures = 0;
        }
        if (consecutive_failures < 5U) {
            consecutive_failures++;
        }
        uint32_t recovery_ms = HBPROBE_OV2710_RECOVERY_BASE_MS <<
                               (consecutive_failures - 1U);
        if (recovery_ms > HBPROBE_OV2710_RECOVERY_MAX_MS) {
            recovery_ms = HBPROBE_OV2710_RECOVERY_MAX_MS;
        }
        ESP_LOGE(TAG,
                 "OV2710 UVC source stopped after %" PRId64
                 " ms: %s; rebuilding in %" PRIu32 " ms (failure %" PRIu32
                 ")",
                 attempt_us / 1000, esp_err_to_name(ret), recovery_ms,
                 consecutive_failures);
        vTaskDelay(pdMS_TO_TICKS(recovery_ms));
    }
}

esp_err_t hbprobe_ov2710_uvc_start(void)
{
    if (s_test_started || !hbprobe_csi_hw_owner_try_acquire(
                              HBPROBE_CSI_HW_OWNER_OV2710_DIAG)) {
        return ESP_ERR_INVALID_STATE;
    }
    s_test_started = true;
    if (s_hdr_preview_freeze == NULL) {
        s_hdr_preview_freeze = heap_caps_aligned_alloc(
            HBPROBE_OV2710_BUFFER_ALIGNMENT, HBPROBE_UVC_PREVIEW_BYTES,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_hdr_preview_freeze == NULL) {
            s_test_started = false;
            hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_OV2710_DIAG);
            return ESP_ERR_NO_MEM;
        }
    }
    s_hdr_preview_freeze_valid = false;
    if (xTaskCreatePinnedToCore(hbprobe_ov2710_uvc_task, "ov2710_uvc",
                                12288, NULL, HBPROBE_OV2710_TASK_PRIORITY,
                                NULL, 0) != pdPASS) {
        heap_caps_free(s_hdr_preview_freeze);
        s_hdr_preview_freeze = NULL;
        s_test_started = false;
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_OV2710_DIAG);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
#endif
