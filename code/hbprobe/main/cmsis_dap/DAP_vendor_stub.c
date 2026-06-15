#include <stdint.h>
#include <stdbool.h>
#include <inttypes.h>
#include <string.h>

#include "DAP.h"
#include "hbprobe_dap.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "riscv/rv_utils.h"
#include "soc/lp_system_reg.h"
#include "soc/soc.h"

#define HBPROBE_VENDOR_MAGIC 0x48535042U
#define HBPROBE_BOOT_ROM_KEY 0x42U
#define HBPROBE_BOOT_ROM_DELAY_MS 200U
#define HBPROBE_TRACE_READ_MAX 255U
#define CMD_TRACE_ENABLE_IDCODE_ONCE ID_DAP_Vendor6
#define CMD_TRACE_DISABLE ID_DAP_Vendor7
#define CMD_TRACE_CLEAR ID_DAP_Vendor8
#define CMD_TRACE_GET_INFO ID_DAP_Vendor9
#define CMD_TRACE_READ ID_DAP_Vendor10
#define CMD_SWD_BENCH_SINGLE_TRANSFER ID_DAP_Vendor11
#define CMD_SWD_BENCH_GENERIC_TRANSFER ID_DAP_Vendor12

static const char *TAG = "hbprobe_vendor";
static volatile bool s_boot_rom_pending;

void hbprobe_vendor_link_anchor(void)
{
}

static uint32_t hbprobe_u32_le(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static void hbprobe_put_u32_le(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
    data[2] = (uint8_t)(value >> 16);
    data[3] = (uint8_t)(value >> 24);
}

static void hbprobe_boot_rom_task(void *arg)
{
    (void)arg;

    vTaskDelay(pdMS_TO_TICKS(HBPROBE_BOOT_ROM_DELAY_MS));

    SET_PERI_REG_MASK(LP_SYSTEM_REG_SYS_CTRL_REG, LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT);
    uint32_t sys_ctrl = REG_READ(LP_SYSTEM_REG_SYS_CTRL_REG);
    ESP_LOGW(TAG, "entering ESP32-P4 ROM download mode by CPU reset, lp_sys_ctrl=0x%08" PRIx32, sys_ctrl);
    esp_rom_delay_us(1000);

    /* ESP32-P4 TRM Chapter 11 requires FORCE_DOWNLOAD_BOOT followed by CPU reset. */
    rv_utils_intr_global_disable();
    const int core_id = esp_cpu_get_core_id();
    const int other_core_id = (core_id == 0) ? 1 : 0;
    esp_cpu_reset(other_core_id);
    esp_cpu_stall(other_core_id);
    esp_cpu_reset(core_id);

    while (true) {
        esp_rom_delay_us(1000);
    }
}

bool hbprobe_boot_rom_request(void)
{
    if (s_boot_rom_pending) {
        return false;
    }

    s_boot_rom_pending = true;
    BaseType_t task_ok = xTaskCreate(hbprobe_boot_rom_task, "boot_rom",
                                     2048, NULL, configMAX_PRIORITIES - 1U, NULL);
    if (task_ok != pdPASS) {
        s_boot_rom_pending = false;
        return false;
    }
    return true;
}

uint32_t DAP_ProcessVendorCommand(const uint8_t *request, uint8_t *response)
{
    response[0] = request[0];

    switch (request[0]) {
    case ID_DAP_Vendor0:
        hbprobe_put_u32_le(&response[1], HBPROBE_VENDOR_MAGIC);
        response[5] = 1U;
        response[6] = (uint8_t)hbprobe_swd_io_mode_get();
        return (1U << 16) | 7U;

    case ID_DAP_Vendor1: {
        uint32_t clock_khz = hbprobe_u32_le(&request[2]);
        hbprobe_swd_io_mode_set((hbprobe_swd_io_mode_t)request[1], clock_khz);
        response[1] = DAP_OK;
        response[2] = (uint8_t)hbprobe_swd_io_mode_get();
        return (6U << 16) | 3U;
    }

    case ID_DAP_Vendor2: {
        hbprobe_swd_spi_status_t status;
        hbprobe_swd_spi_get_status(&status);
        memcpy(&response[1], &status, sizeof(status));
        return (1U << 16) | (uint32_t)(1U + sizeof(status));
    }

    case ID_DAP_Vendor3:
        hbprobe_swd_delay_override_set((uint32_t)request[1], hbprobe_u32_le(&request[2]));
        response[1] = DAP_OK;
        return (6U << 16) | 2U;

    case ID_DAP_Vendor4: {
        hbprobe_swd_delay_status_t status;
        hbprobe_swd_delay_override_get(&status);
        memcpy(&response[1], &status, sizeof(status));
        return (1U << 16) | (uint32_t)(1U + sizeof(status));
    }

    case ID_DAP_Vendor5: {
        if (request[1] != HBPROBE_BOOT_ROM_KEY || s_boot_rom_pending) {
            response[1] = DAP_ERROR;
            response[2] = s_boot_rom_pending ? 1U : 0U;
            return (2U << 16) | 3U;
        }
        bool task_ok = hbprobe_boot_rom_request();
        response[1] = task_ok ? DAP_OK : DAP_ERROR;
        response[2] = task_ok ? 1U : 0U;
        return (2U << 16) | 3U;
    }

    case CMD_TRACE_ENABLE_IDCODE_ONCE:
        hbprobe_swd_trace_enable_idcode_once();
        response[1] = DAP_OK;
        return (1U << 16) | 2U;

    case CMD_TRACE_DISABLE:
        hbprobe_swd_trace_disable();
        response[1] = DAP_OK;
        return (1U << 16) | 2U;

    case CMD_TRACE_CLEAR:
        hbprobe_swd_trace_clear();
        response[1] = DAP_OK;
        return (1U << 16) | 2U;

    case CMD_TRACE_GET_INFO: {
        hbprobe_swd_trace_info_t info;
        hbprobe_swd_trace_get_info(&info);
        memcpy(&response[1], &info, sizeof(info));
        return (1U << 16) | (uint32_t)(1U + sizeof(info));
    }

    case CMD_TRACE_READ: {
        uint32_t offset = hbprobe_u32_le(&request[1]);
        uint32_t length = hbprobe_u32_le(&request[5]);
        if (length > HBPROBE_TRACE_READ_MAX) {
            length = HBPROBE_TRACE_READ_MAX;
        }
        uint32_t got = hbprobe_swd_trace_read(offset, &response[2], length);
        response[1] = (uint8_t)got;
        return (9U << 16) | (2U + got);
    }

    case CMD_SWD_BENCH_SINGLE_TRANSFER: {
        hbprobe_swd_bench_result_t result;
        uint32_t swd_request = hbprobe_u32_le(&request[1]);
        uint32_t write_data = hbprobe_u32_le(&request[5]);
        uint32_t iterations = hbprobe_u32_le(&request[9]);
        hbprobe_swd_bench_single_transfer(swd_request, write_data, iterations, &result);
        memcpy(&response[1], &result, sizeof(result));
        return (13U << 16) | (uint32_t)(1U + sizeof(result));
    }

    case CMD_SWD_BENCH_GENERIC_TRANSFER: {
        hbprobe_swd_bench_result_t result;
        uint32_t swd_request = hbprobe_u32_le(&request[1]);
        uint32_t write_data = hbprobe_u32_le(&request[5]);
        uint32_t iterations = hbprobe_u32_le(&request[9]);
        hbprobe_swd_bench_generic_transfer(swd_request, write_data, iterations, &result);
        memcpy(&response[1], &result, sizeof(result));
        return (13U << 16) | (uint32_t)(1U + sizeof(result));
    }

    default:
        response[0] = ID_DAP_Invalid;
        return (1U << 16) | 1U;
    }
}
