#include <stdint.h>
#include <stdbool.h>
#include <inttypes.h>
#include <string.h>

#include "DAP.h"
#include "hbprobe_dap.h"
#include "hbprobe_dedicated_io.h"
#include "esp_cpu.h"
#include "esp_timer.h"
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
#define CMD_SWD_MEM_BENCH ID_DAP_Vendor13
#define CMD_SWD_MEM_BLOCK ID_DAP_Vendor14

#define HBPROBE_MEM_BENCH_MAX_WORDS 4096U
#define HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS 256U
#define HBPROBE_DP_ABORT_CLEAR 0x0000001FU
#define HBPROBE_DP_CTRL_STAT_POWER_REQ 0x50000000U
#define HBPROBE_DP_CTRL_STAT_CDBGPWRUPACK 0x20000000U
#define HBPROBE_AP_CSW_VALUE 0x23000052U
#define HBPROBE_AP_CSW (DAP_TRANSFER_APnDP)
#define HBPROBE_AP_TAR (DAP_TRANSFER_APnDP | DAP_TRANSFER_A2)
#define HBPROBE_AP_DRW (DAP_TRANSFER_APnDP | DAP_TRANSFER_A2 | DAP_TRANSFER_A3)
#define HBPROBE_SWD_MEM_BLOCK_MARKER_PROFILE 0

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

static uint32_t hbprobe_swd_mem_pattern(uint32_t index, uint32_t seed)
{
    return seed ^ 0xA5A50000U ^ (index * 0x9E3779B9U) ^ (index << 16);
}

static void hbprobe_swd_mem_count_ack(hbprobe_swd_mem_bench_result_t *result, uint8_t ack)
{
    result->last_ack = ack;
    switch (ack) {
    case DAP_TRANSFER_OK:
        result->ok_count++;
        break;
    case DAP_TRANSFER_WAIT:
        result->wait_count++;
        break;
    case DAP_TRANSFER_FAULT:
        result->fault_count++;
        break;
    case DAP_TRANSFER_ERROR:
        result->error_count++;
        break;
    default:
        result->protocol_count++;
        break;
    }
}

static bool hbprobe_swd_mem_transfer(hbprobe_swd_mem_bench_result_t *result,
                                     uint32_t request, uint32_t *data)
{
    uint8_t ack = 0;
    for (uint32_t retry = 0; retry < 64U; retry++) {
        ack = SWD_Transfer(request, data);
        if (data != NULL) {
            result->last_data = *data;
        }
        hbprobe_swd_mem_count_ack(result, ack);
        if (ack != DAP_TRANSFER_WAIT) {
            return ack == DAP_TRANSFER_OK;
        }
    }
    return false;
}

static inline void hbprobe_swd_mem_count_ack_fast(hbprobe_swd_mem_bench_result_t *result,
                                                  uint8_t ack)
{
    result->last_ack = ack;
    if (ack == DAP_TRANSFER_OK) {
        result->ok_count++;
    } else if (ack == DAP_TRANSFER_WAIT) {
        result->wait_count++;
    } else if (ack == DAP_TRANSFER_FAULT) {
        result->fault_count++;
    } else if (ack == DAP_TRANSFER_ERROR) {
        result->error_count++;
    } else {
        result->protocol_count++;
    }
}

static inline bool IRAM_ATTR hbprobe_swd_mem_transfer_fast_once(hbprobe_swd_mem_bench_result_t *result,
                                                                uint32_t request, uint32_t *data)
{
    uint8_t ack = SWD_Transfer(request, data);
    if (data != NULL) {
        result->last_data = *data;
    }
    hbprobe_swd_mem_count_ack_fast(result, ack);
    if (ack == DAP_TRANSFER_OK) {
        return true;
    }
    if (ack != DAP_TRANSFER_WAIT) {
        return false;
    }

    for (uint32_t retry = 1; retry < 64U; retry++) {
        ack = SWD_Transfer(request, data);
        if (data != NULL) {
            result->last_data = *data;
        }
        hbprobe_swd_mem_count_ack_fast(result, ack);
        if (ack != DAP_TRANSFER_WAIT) {
            return ack == DAP_TRANSFER_OK;
        }
    }
    return false;
}

static bool IRAM_ATTR hbprobe_swd_mem_transfer_fast_retry(hbprobe_swd_mem_bench_result_t *result,
                                                          uint32_t request, uint32_t *data,
                                                          uint8_t first_ack,
                                                          uint32_t *ok_accum)
{
    if (*ok_accum != 0U) {
        result->ok_count += *ok_accum;
        *ok_accum = 0U;
    }

    hbprobe_swd_mem_count_ack_fast(result, first_ack);
    if (first_ack != DAP_TRANSFER_WAIT) {
        return false;
    }

    for (uint32_t retry = 1; retry < 64U; retry++) {
        uint8_t ack = SWD_Transfer(request, data);
        if (data != NULL) {
            result->last_data = *data;
        }
        hbprobe_swd_mem_count_ack_fast(result, ack);
        if (ack != DAP_TRANSFER_WAIT) {
            return ack == DAP_TRANSFER_OK;
        }
    }
    return false;
}

static inline bool IRAM_ATTR __attribute__((always_inline))
hbprobe_swd_mem_transfer_fast_hot(hbprobe_swd_mem_bench_result_t *result,
                                  uint32_t request, uint32_t *data,
                                  uint32_t *ok_accum)
{
    uint8_t ack = SWD_Transfer(request, data);
    result->last_ack = ack;
    if (data != NULL) {
        result->last_data = *data;
    }
    if (ack == DAP_TRANSFER_OK) {
        (*ok_accum)++;
        return true;
    }
    return hbprobe_swd_mem_transfer_fast_retry(result, request, data, ack, ok_accum);
}

static inline void IRAM_ATTR __attribute__((always_inline))
hbprobe_swd_mem_flush_ok_accum(hbprobe_swd_mem_bench_result_t *result,
                               uint32_t *ok_accum)
{
    if (*ok_accum != 0U) {
        result->ok_count += *ok_accum;
        *ok_accum = 0U;
    }
}

static bool hbprobe_swd_mem_power_up(hbprobe_swd_mem_bench_result_t *result)
{
    uint32_t data = 0;
    if (!hbprobe_swd_mem_transfer(result, DAP_TRANSFER_RnW, &data)) {
        return false;
    }

    data = HBPROBE_DP_ABORT_CLEAR;
    (void)hbprobe_swd_mem_transfer(result, DP_ABORT, &data);

    data = HBPROBE_DP_CTRL_STAT_POWER_REQ;
    if (!hbprobe_swd_mem_transfer(result, DP_CTRL_STAT, &data)) {
        return false;
    }

    for (uint32_t i = 0; i < 2000U; i++) {
        data = 0;
        if (!hbprobe_swd_mem_transfer(result, DP_CTRL_STAT | DAP_TRANSFER_RnW, &data)) {
            return false;
        }
        result->ctrl_stat = data;
        if ((data & HBPROBE_DP_CTRL_STAT_CDBGPWRUPACK) == HBPROBE_DP_CTRL_STAT_CDBGPWRUPACK) {
            return true;
        }
    }
    return false;
}

static bool hbprobe_swd_mem_setup(hbprobe_swd_mem_bench_result_t *result, uint32_t address)
{
    uint32_t data = 0;
    if (!hbprobe_swd_mem_transfer(result, DP_SELECT, &data)) {
        return false;
    }

    data = HBPROBE_AP_CSW_VALUE;
    if (!hbprobe_swd_mem_transfer(result, HBPROBE_AP_CSW, &data)) {
        return false;
    }

    data = address;
    return hbprobe_swd_mem_transfer(result, HBPROBE_AP_TAR, &data);
}

static bool hbprobe_swd_mem_setup_fast(hbprobe_swd_mem_bench_result_t *result, uint32_t address)
{
    uint32_t data = 0;
    if (!hbprobe_swd_mem_transfer_fast_once(result, DP_SELECT, &data)) {
        return false;
    }

    data = HBPROBE_AP_CSW_VALUE;
    if (!hbprobe_swd_mem_transfer_fast_once(result, HBPROBE_AP_CSW, &data)) {
        return false;
    }

    data = address;
    return hbprobe_swd_mem_transfer_fast_once(result, HBPROBE_AP_TAR, &data);
}

static bool hbprobe_swd_mem_write_block(hbprobe_swd_mem_bench_result_t *result,
                                        uint32_t address, uint32_t words,
                                        uint32_t seed)
{
    int64_t start = esp_timer_get_time();
    for (uint32_t offset = 0; offset < words; ) {
        uint32_t chunk = words - offset;
        uint32_t boundary_words = HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS -
            (((address / 4U) + offset) & (HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS - 1U));
        if (chunk > boundary_words) {
            chunk = boundary_words;
        }
        if (!hbprobe_swd_mem_setup(result, address + (offset * 4U))) {
            return false;
        }
        for (uint32_t i = 0; i < chunk; i++) {
            uint32_t data = hbprobe_swd_mem_pattern(offset + i, seed);
            if (!hbprobe_swd_mem_transfer(result, HBPROBE_AP_DRW, &data)) {
                return false;
            }
        }

        uint32_t flush = 0;
        if (!hbprobe_swd_mem_transfer(result, DP_RDBUFF | DAP_TRANSFER_RnW, &flush)) {
            return false;
        }
        offset += chunk;
    }
    result->write_us = (uint32_t)(esp_timer_get_time() - start);
    return true;
}

static bool hbprobe_swd_mem_read_verify_block(hbprobe_swd_mem_bench_result_t *result,
                                              uint32_t address, uint32_t words,
                                              uint32_t seed)
{
    int64_t start = esp_timer_get_time();
    for (uint32_t offset = 0; offset < words; ) {
        uint32_t chunk = words - offset;
        uint32_t boundary_words = HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS -
            (((address / 4U) + offset) & (HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS - 1U));
        if (chunk > boundary_words) {
            chunk = boundary_words;
        }
        if (!hbprobe_swd_mem_setup(result, address + (offset * 4U))) {
            return false;
        }

        uint32_t data = 0;
        if (!hbprobe_swd_mem_transfer(result, HBPROBE_AP_DRW | DAP_TRANSFER_RnW, &data)) {
            return false;
        }

        for (uint32_t i = 0; i + 1U < chunk; i++) {
            data = 0;
            if (!hbprobe_swd_mem_transfer(result, HBPROBE_AP_DRW | DAP_TRANSFER_RnW, &data)) {
                return false;
            }
            uint32_t expected = hbprobe_swd_mem_pattern(offset + i, seed);
            if (data != expected) {
                if (result->verify_errors == 0U) {
                    result->first_mismatch_index = offset + i;
                    result->expected = expected;
                    result->actual = data;
                }
                result->verify_errors++;
            }
        }

        data = 0;
        if (!hbprobe_swd_mem_transfer(result, DP_RDBUFF | DAP_TRANSFER_RnW, &data)) {
            return false;
        }
        uint32_t expected = hbprobe_swd_mem_pattern(offset + chunk - 1U, seed);
        if (data != expected) {
            if (result->verify_errors == 0U) {
                result->first_mismatch_index = offset + chunk - 1U;
                result->expected = expected;
                result->actual = data;
            }
            result->verify_errors++;
        }
        offset += chunk;
    }
    result->read_us = (uint32_t)(esp_timer_get_time() - start);

    return true;
}

static bool hbprobe_swd_mem_write_payload(hbprobe_swd_mem_bench_result_t *result,
                                          uint32_t address, uint32_t words,
                                          const uint8_t *payload)
{
    int64_t start = esp_timer_get_time();
    for (uint32_t offset = 0; offset < words; ) {
        uint32_t chunk = words - offset;
        uint32_t boundary_words = HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS -
            (((address / 4U) + offset) & (HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS - 1U));
        if (chunk > boundary_words) {
            chunk = boundary_words;
        }
        if (!hbprobe_swd_mem_setup(result, address + (offset * 4U))) {
            return false;
        }
        for (uint32_t i = 0; i < chunk; i++) {
            uint32_t data = hbprobe_u32_le(&payload[(offset + i) * 4U]);
            if (!hbprobe_swd_mem_transfer(result, HBPROBE_AP_DRW, &data)) {
                return false;
            }
        }

        uint32_t flush = 0;
        if (!hbprobe_swd_mem_transfer(result, DP_RDBUFF | DAP_TRANSFER_RnW, &flush)) {
            return false;
        }
        offset += chunk;
    }
    result->write_us = (uint32_t)(esp_timer_get_time() - start);
    return true;
}

static bool hbprobe_swd_mem_write_payload_fast(hbprobe_swd_mem_bench_result_t *result,
                                               uint32_t address, uint32_t words,
                                               const uint8_t *payload)
{
    int64_t start = esp_timer_get_time();
    const uint32_t *payload_words = (const uint32_t *)payload;
    uint32_t ok_accum = 0U;
    for (uint32_t offset = 0; offset < words; ) {
        uint32_t chunk = words - offset;
        uint32_t boundary_words = HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS -
            (((address / 4U) + offset) & (HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS - 1U));
        if (chunk > boundary_words) {
            chunk = boundary_words;
        }
        if (!hbprobe_swd_mem_setup_fast(result, address + (offset * 4U))) {
            return false;
        }
        for (uint32_t i = 0; i < chunk; i++) {
            uint32_t data = payload_words[offset + i];
            if (!hbprobe_swd_mem_transfer_fast_hot(result, HBPROBE_AP_DRW, &data, &ok_accum)) {
                hbprobe_swd_mem_flush_ok_accum(result, &ok_accum);
                return false;
            }
        }

        uint32_t flush = 0;
        if (!hbprobe_swd_mem_transfer_fast_hot(result, DP_RDBUFF | DAP_TRANSFER_RnW, &flush, &ok_accum)) {
            hbprobe_swd_mem_flush_ok_accum(result, &ok_accum);
            return false;
        }
        offset += chunk;
    }
    hbprobe_swd_mem_flush_ok_accum(result, &ok_accum);
    result->write_us = (uint32_t)(esp_timer_get_time() - start);
    return true;
}

static bool hbprobe_swd_mem_read_payload(hbprobe_swd_mem_bench_result_t *result,
                                         uint32_t address, uint32_t words,
                                         uint8_t *payload)
{
    int64_t start = esp_timer_get_time();
    for (uint32_t offset = 0; offset < words; ) {
        uint32_t chunk = words - offset;
        uint32_t boundary_words = HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS -
            (((address / 4U) + offset) & (HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS - 1U));
        if (chunk > boundary_words) {
            chunk = boundary_words;
        }
        if (!hbprobe_swd_mem_setup(result, address + (offset * 4U))) {
            return false;
        }

        uint32_t data = 0;
        if (!hbprobe_swd_mem_transfer(result, HBPROBE_AP_DRW | DAP_TRANSFER_RnW, &data)) {
            return false;
        }

        for (uint32_t i = 0; i + 1U < chunk; i++) {
            data = 0;
            if (!hbprobe_swd_mem_transfer(result, HBPROBE_AP_DRW | DAP_TRANSFER_RnW, &data)) {
                return false;
            }
            hbprobe_put_u32_le(&payload[(offset + i) * 4U], data);
        }

        data = 0;
        if (!hbprobe_swd_mem_transfer(result, DP_RDBUFF | DAP_TRANSFER_RnW, &data)) {
            return false;
        }
        hbprobe_put_u32_le(&payload[(offset + chunk - 1U) * 4U], data);
        offset += chunk;
    }
    result->read_us = (uint32_t)(esp_timer_get_time() - start);
    return true;
}

static bool hbprobe_swd_mem_read_payload_fast(hbprobe_swd_mem_bench_result_t *result,
                                              uint32_t address, uint32_t words,
                                              uint8_t *payload)
{
    int64_t start = esp_timer_get_time();
    uint32_t ok_accum = 0U;
    for (uint32_t offset = 0; offset < words; ) {
        uint32_t chunk = words - offset;
        uint32_t boundary_words = HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS -
            (((address / 4U) + offset) & (HBPROBE_MEM_BENCH_AP_AUTOINC_WORDS - 1U));
        if (chunk > boundary_words) {
            chunk = boundary_words;
        }
        if (!hbprobe_swd_mem_setup_fast(result, address + (offset * 4U))) {
            return false;
        }

        uint32_t data = 0;
        if (!hbprobe_swd_mem_transfer_fast_hot(result, HBPROBE_AP_DRW | DAP_TRANSFER_RnW, &data, &ok_accum)) {
            hbprobe_swd_mem_flush_ok_accum(result, &ok_accum);
            return false;
        }

        for (uint32_t i = 0; i + 1U < chunk; i++) {
            data = 0;
            if (!hbprobe_swd_mem_transfer_fast_hot(result, HBPROBE_AP_DRW | DAP_TRANSFER_RnW, &data, &ok_accum)) {
                hbprobe_swd_mem_flush_ok_accum(result, &ok_accum);
                return false;
            }
            hbprobe_put_u32_le(&payload[(offset + i) * 4U], data);
        }

        data = 0;
        if (!hbprobe_swd_mem_transfer_fast_hot(result, DP_RDBUFF | DAP_TRANSFER_RnW, &data, &ok_accum)) {
            hbprobe_swd_mem_flush_ok_accum(result, &ok_accum);
            return false;
        }
        hbprobe_put_u32_le(&payload[(offset + chunk - 1U) * 4U], data);
        offset += chunk;
    }
    hbprobe_swd_mem_flush_ok_accum(result, &ok_accum);
    result->read_us = (uint32_t)(esp_timer_get_time() - start);
    return true;
}

static void hbprobe_swd_mem_bench(uint32_t mode, uint32_t address, uint32_t words,
                                  uint32_t seed,
                                  hbprobe_swd_mem_bench_result_t *result)
{
    *result = (hbprobe_swd_mem_bench_result_t) {
        .magic = HBPROBE_SWD_MEM_BENCH_MAGIC,
        .version = HBPROBE_SWD_MEM_BENCH_VERSION,
        .mode = mode,
        .address = address,
        .words = words,
        .pattern_seed = seed,
        .timer_freq_hz = 1000000U,
        .io_mode = (uint32_t)hbprobe_swd_io_mode_get(),
        .dedicated_enabled = hbprobe_dedicated_io_enabled() ? 1U : 0U,
        .fast_clock = DAP_Data.fast_clock,
        .first_mismatch_index = UINT32_MAX,
    };

    if (mode > HBPROBE_SWD_MEM_BENCH_MODE_WRITE_READ_VERIFY) {
        result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_BAD_MODE;
        return;
    }
    if (words == 0U || words > HBPROBE_MEM_BENCH_MAX_WORDS) {
        result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_BAD_COUNT;
        return;
    }
    if (!hbprobe_swd_mem_power_up(result)) {
        result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_POWERUP_FAIL;
        return;
    }

    if (mode == HBPROBE_SWD_MEM_BENCH_MODE_WRITE ||
        mode == HBPROBE_SWD_MEM_BENCH_MODE_WRITE_READ_VERIFY) {
        if (!hbprobe_swd_mem_write_block(result, address, words, seed)) {
            result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_WRITE_FAIL;
            return;
        }
    }

    if (mode == HBPROBE_SWD_MEM_BENCH_MODE_READ_VERIFY ||
        mode == HBPROBE_SWD_MEM_BENCH_MODE_WRITE_READ_VERIFY) {
        if (!hbprobe_swd_mem_read_verify_block(result, address, words, seed)) {
            result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_READ_FAIL;
            return;
        }
        if (result->verify_errors != 0U) {
            result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_VERIFY_FAIL;
        }
    }
}

uint32_t hbprobe_swd_mem_block_execute(uint32_t mode, uint32_t address, uint32_t words,
                                       const uint8_t *write_payload, uint8_t *read_payload,
                                       hbprobe_swd_mem_bench_result_t *result,
                                       uint32_t max_words)
{
    *result = (hbprobe_swd_mem_bench_result_t) {
        .magic = HBPROBE_SWD_MEM_BENCH_MAGIC,
        .version = HBPROBE_SWD_MEM_BENCH_VERSION,
        .mode = mode,
        .address = address,
        .words = words,
        .timer_freq_hz = 1000000U,
        .io_mode = (uint32_t)hbprobe_swd_io_mode_get(),
        .dedicated_enabled = hbprobe_dedicated_io_enabled() ? 1U : 0U,
        .fast_clock = DAP_Data.fast_clock,
        .first_mismatch_index = UINT32_MAX,
    };

    if (mode != HBPROBE_SWD_MEM_BENCH_MODE_WRITE &&
        mode != HBPROBE_SWD_MEM_BENCH_MODE_READ_VERIFY) {
        result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_BAD_MODE;
        return 0;
    }
    if (words == 0U || words > max_words) {
        result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_BAD_COUNT;
        return 0;
    }
    if (!hbprobe_swd_mem_power_up(result)) {
        result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_POWERUP_FAIL;
        return 0;
    }

    const bool use_fast_payload = max_words > HBPROBE_SWD_MEM_BLOCK_MAX_WORDS;
    if (mode == HBPROBE_SWD_MEM_BENCH_MODE_WRITE) {
        hbprobe_swd_marker_profile_set(use_fast_payload && (HBPROBE_SWD_MEM_BLOCK_MARKER_PROFILE != 0));
        bool ok = use_fast_payload ?
            hbprobe_swd_mem_write_payload_fast(result, address, words, write_payload) :
            hbprobe_swd_mem_write_payload(result, address, words, write_payload);
        hbprobe_swd_marker_profile_set(false);
        if (!ok) {
            result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_WRITE_FAIL;
        }
        return 0;
    }

    hbprobe_swd_marker_profile_set(use_fast_payload && (HBPROBE_SWD_MEM_BLOCK_MARKER_PROFILE != 0));
    bool ok = use_fast_payload ?
        hbprobe_swd_mem_read_payload_fast(result, address, words, read_payload) :
        hbprobe_swd_mem_read_payload(result, address, words, read_payload);
    hbprobe_swd_marker_profile_set(false);
    if (!ok) {
        result->status |= HBPROBE_SWD_MEM_BENCH_STATUS_READ_FAIL;
        return 0;
    }
    return words * 4U;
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

    case CMD_SWD_MEM_BENCH: {
        hbprobe_swd_mem_bench_result_t result;
        uint32_t mode = hbprobe_u32_le(&request[1]);
        uint32_t address = hbprobe_u32_le(&request[5]);
        uint32_t words = hbprobe_u32_le(&request[9]);
        uint32_t seed = hbprobe_u32_le(&request[13]);
        hbprobe_swd_mem_bench(mode, address, words, seed, &result);
        memcpy(&response[1], &result, sizeof(result));
        return (17U << 16) | (uint32_t)(1U + sizeof(result));
    }

    case CMD_SWD_MEM_BLOCK: {
        hbprobe_swd_mem_bench_result_t result;
        uint32_t mode = hbprobe_u32_le(&request[1]);
        uint32_t address = hbprobe_u32_le(&request[5]);
        uint32_t words = hbprobe_u32_le(&request[9]);
        uint32_t request_bytes = 13U;
        if (mode == HBPROBE_SWD_MEM_BENCH_MODE_WRITE && words <= HBPROBE_SWD_MEM_BLOCK_MAX_WORDS) {
            request_bytes += words * 4U;
        }
        uint32_t data_bytes = hbprobe_swd_mem_block_execute(mode, address, words,
                                                            &request[13],
                                                            &response[1 + sizeof(result)],
                                                            &result,
                                                            HBPROBE_SWD_MEM_BLOCK_MAX_WORDS);
        memcpy(&response[1], &result, sizeof(result));
        return (request_bytes << 16) |
               (uint32_t)(1U + sizeof(result) + data_bytes);
    }

    default:
        response[0] = ID_DAP_Invalid;
        return (1U << 16) | 1U;
    }
}
