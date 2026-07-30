#include "hbprobe_dsi_payload.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hbprobe_fpga_spi.h"

#define DSI_DPI_SOURCE_HZ       240000000U
#define DSI_DPI_MAX_DIV         256U
#define DSI_LANE_MBPS_MAX       1200U
#define DSI_LANES               2U
#define DSI_BYTES_PER_PIXEL     2U
#define DSI_HSYNC               1U
#define DSI_HBACK               1U
#define DSI_HFRONT              1U
#define DSI_VSYNC               1U
#define DSI_VBACK               1U
#define DSI_VFRONT              1U
#define DSI_H_ACTIVE_MAX        1920U
#define DSI_TIMING_MAX          4095U
#define DSI_TRANSPORT_HEADER    32U
#define DSI_LINE_OVERHEAD_BYTES 32U
#define DSI_CRC32C_POLY         0x82f63b78U
#define DSI_CRC32C_CHECK        0xe3069283U
#define DSI_PRBS31_SEED         0x7fffffffU
#define DSI_STATS_TIMEOUT_MS    50U

#define DSI_REG_COMMAND          0x29U
#define DSI_REG_STATUS           0x2aU
#define DSI_REG_MODE             0x2bU
#define DSI_REG_EXPECTED_DT      0x2cU
#define DSI_REG_EXPECTED_WC_LO   0x2dU
#define DSI_REG_EXPECTED_WC_HI   0x2eU
#define DSI_REG_SELECTOR         0x2fU
#define DSI_REG_SNAPSHOT_BASE    0x30U
#define DSI_COMMAND_CLEAR        0x01U
#define DSI_COMMAND_SNAPSHOT     0x02U
#define DSI_STATUS_SNAPSHOT_ACK  0x01U

#define DSI_PAYLOAD_MAGIC        0x31444250U
#define DSI_HEADER_VERSION       1U
#define DSI_HEADER_TYPE_PRBS31   3U
#define DSI_FLAG_START           0x0001U
#define DSI_FLAG_END             0x0002U
#define DSI_FLAG_LOOP            0x0004U

static void put_u16_le(uint8_t *destination, uint16_t value)
{
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
}

static uint16_t rgb565_framebuffer_word(uint16_t wire_word)
{
    return (uint16_t)(((wire_word & 0x001fU) << 11) |
                      (wire_word & 0x07e0U) |
                      ((wire_word >> 11) & 0x001fU));
}

static void put_u32_le(uint8_t *destination, uint32_t value)
{
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static void put_u64_le(uint8_t *destination, uint64_t value)
{
    for (size_t i = 0; i < sizeof(value); i++) {
        destination[i] = (uint8_t)(value >> (i * 8U));
    }
}

static uint32_t crc32c(const uint8_t *data, size_t length)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8U; bit++) {
            const uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (DSI_CRC32C_POLY & mask);
        }
    }
    return crc ^ UINT32_MAX;
}

static uint8_t prbs31_byte(uint32_t *state)
{
    uint8_t value = 0;
    for (unsigned bit = 0; bit < 8U; bit++) {
        value |= (uint8_t)(((*state >> 30) & 1U) << bit);
        const uint32_t feedback = ((*state >> 30) ^ (*state >> 27)) & 1U;
        *state = ((*state << 1) & DSI_PRBS31_SEED) | feedback;
    }
    return value;
}

static uint32_t clock_divider(const hbprobe_dsi_tx_config_t *config)
{
    const uint32_t requested_hz = config->pclk_khz * 1000U;
    return (DSI_DPI_SOURCE_HZ + requested_hz / 2U) / requested_hz;
}

void hbprobe_dsi_payload_default_config(hbprobe_dsi_tx_config_t *config)
{
    if (config == NULL) {
        return;
    }
    *config = (hbprobe_dsi_tx_config_t) {
        .magic = HBPROBE_DSI_TX_CONFIG_MAGIC,
        .version = HBPROBE_DSI_TX_CONFIG_VERSION,
        .size = sizeof(*config),
        .mode = HBPROBE_DSI_TX_MODE_RAW_INCREMENT,
        .lane_mbps = 80U,
        .pclk_khz = 6300U,
        .h_active = 1024U,
        .v_active = 64U,
    };
}

uint32_t hbprobe_dsi_payload_actual_pclk_hz(
    const hbprobe_dsi_tx_config_t *config)
{
    if (config == NULL || config->pclk_khz == 0U) {
        return 0U;
    }
    const uint32_t divider = clock_divider(config);
    if (divider == 0U || divider > DSI_DPI_MAX_DIV) {
        return 0U;
    }
    return DSI_DPI_SOURCE_HZ / divider;
}

size_t hbprobe_dsi_payload_frame_bytes(
    const hbprobe_dsi_tx_config_t *config)
{
    if (config == NULL) {
        return 0U;
    }
    return (size_t)config->h_active * config->v_active *
           DSI_BYTES_PER_PIXEL;
}

esp_err_t hbprobe_dsi_payload_validate(const hbprobe_dsi_tx_config_t *config)
{
    if (config == NULL || config->magic != HBPROBE_DSI_TX_CONFIG_MAGIC ||
        config->version != HBPROBE_DSI_TX_CONFIG_VERSION ||
        config->size != sizeof(*config)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->mode == HBPROBE_DSI_TX_MODE_BER_VERTICAL ||
        config->mode == HBPROBE_DSI_TX_MODE_RAW_TRACE) {
        return ESP_OK;
    }
    if (config->mode != HBPROBE_DSI_TX_MODE_RAW_INCREMENT &&
        config->mode != HBPROBE_DSI_TX_MODE_PRBS31) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->mode == HBPROBE_DSI_TX_MODE_RAW_INCREMENT &&
        (config->h_active & 127U) != 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->lane_mbps < 80U ||
        config->lane_mbps > DSI_LANE_MBPS_MAX ||
        config->pclk_khz < 938U || config->pclk_khz > 240000U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->h_active < DSI_TRANSPORT_HEADER / DSI_BYTES_PER_PIXEL ||
        config->h_active > DSI_H_ACTIVE_MAX ||
        config->h_active + DSI_HSYNC + DSI_HBACK + DSI_HFRONT >
            DSI_TIMING_MAX ||
        config->v_active == 0U ||
        config->v_active > DSI_TIMING_MAX - DSI_VSYNC - DSI_VBACK -
            DSI_VFRONT) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((hbprobe_dsi_payload_frame_bytes(config) & 7U) != 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t requested_hz = config->pclk_khz * 1000U;
    const uint32_t divider = clock_divider(config);
    if (divider == 0U || divider > DSI_DPI_MAX_DIV) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint32_t actual_hz = DSI_DPI_SOURCE_HZ / divider;
    if (actual_hz < requested_hz) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t nominal_htotal = config->h_active + DSI_HSYNC +
                                    DSI_HBACK + DSI_HFRONT;
    const uint64_t adjusted_htotal =
        ((uint64_t)actual_hz * nominal_htotal + requested_hz / 2U) /
        requested_hz;
    if (adjusted_htotal > DSI_TIMING_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint64_t word_count =
        (uint64_t)config->h_active * DSI_BYTES_PER_PIXEL;
    const uint64_t required_bits_per_line =
        (word_count + DSI_LINE_OVERHEAD_BYTES) * 8U;
    const uint64_t available_bit_pixels =
        (uint64_t)DSI_LANES * config->lane_mbps * 1000000U *
        nominal_htotal;
    if (required_bits_per_line * requested_hz > available_bit_pixels) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t hbprobe_dsi_payload_fill(void *frame_buffer,
                                   size_t frame_buffer_size,
                                   const hbprobe_dsi_tx_config_t *config)
{
    if (frame_buffer == NULL || config == NULL ||
        frame_buffer_size < hbprobe_dsi_payload_frame_bytes(config) ||
        config->mode == HBPROBE_DSI_TX_MODE_BER_VERTICAL) {
        return ESP_ERR_INVALID_ARG;
    }
    static const uint8_t crc_check[] = "123456789";
    if (crc32c(crc_check, sizeof(crc_check) - 1U) != DSI_CRC32C_CHECK) {
        return ESP_ERR_INVALID_STATE;
    }

    const size_t line_bytes =
        (size_t)config->h_active * DSI_BYTES_PER_PIXEL;
    uint8_t *frame = frame_buffer;
    for (uint32_t line_index = 0; line_index < config->v_active;
         line_index++) {
        uint8_t *line = frame + line_index * line_bytes;
        if (config->mode == HBPROBE_DSI_TX_MODE_RAW_INCREMENT ||
            config->mode == HBPROBE_DSI_TX_MODE_RAW_TRACE) {
            for (size_t byte_index = 0; byte_index < line_bytes;
                 byte_index += 2U) {
                const uint16_t wire_word =
                    (uint16_t)(uint8_t)byte_index |
                    ((uint16_t)(uint8_t)(byte_index + 1U) << 8);
                put_u16_le(line + byte_index,
                           rgb565_framebuffer_word(wire_word));
            }
            continue;
        }

        memset(line, 0, line_bytes);
        uint16_t flags = DSI_FLAG_LOOP;
        if (line_index == 0U) {
            flags |= DSI_FLAG_START;
        }
        if (line_index + 1U == config->v_active) {
            flags |= DSI_FLAG_END;
        }
        put_u32_le(line + 0U, DSI_PAYLOAD_MAGIC);
        line[4] = DSI_HEADER_VERSION;
        line[5] = DSI_HEADER_TYPE_PRBS31;
        put_u16_le(line + 6U, flags);
        put_u32_le(line + 8U, 1U);
        put_u32_le(line + 12U, 1U);
        put_u64_le(line + 16U, line_index);
        put_u16_le(line + 24U,
                   (uint16_t)(line_bytes - DSI_TRANSPORT_HEADER));
        put_u16_le(line + 26U, 0U);

        uint32_t prbs_state = DSI_PRBS31_SEED;
        for (size_t byte_index = DSI_TRANSPORT_HEADER;
             byte_index < line_bytes; byte_index++) {
            line[byte_index] = prbs31_byte(&prbs_state);
        }
        put_u32_le(line + 28U, crc32c(line, line_bytes));
    }
    return ESP_OK;
}

esp_err_t hbprobe_dsi_payload_stats_clear(void)
{
    return hbprobe_fpga_spi_reg_write8(DSI_REG_COMMAND, DSI_COMMAND_CLEAR);
}

esp_err_t hbprobe_dsi_payload_fpga_configure(
    const hbprobe_dsi_tx_config_t *config)
{
    if (config == NULL ||
        (config->mode != HBPROBE_DSI_TX_MODE_RAW_INCREMENT &&
         config->mode != HBPROBE_DSI_TX_MODE_PRBS31)) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint16_t word_count =
        (uint16_t)(config->h_active * DSI_BYTES_PER_PIXEL);
    esp_err_t ret = hbprobe_fpga_spi_reg_write8(DSI_REG_MODE,
                                                (uint8_t)config->mode);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_write8(DSI_REG_EXPECTED_DT,
                                          HBPROBE_DSI_PAYLOAD_DATA_TYPE);
    }
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_write8(DSI_REG_EXPECTED_WC_LO,
                                          (uint8_t)word_count);
    }
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_write8(DSI_REG_EXPECTED_WC_HI,
                                          (uint8_t)(word_count >> 8));
    }
    if (ret == ESP_OK) {
        ret = hbprobe_dsi_payload_stats_clear();
    }
    return ret;
}

static esp_err_t read_selected_counter(uint8_t selector, uint64_t *value)
{
    esp_err_t ret = hbprobe_fpga_spi_reg_write8(DSI_REG_SELECTOR, selector);
    uint64_t result = 0;
    for (uint8_t byte = 0; byte < sizeof(result) && ret == ESP_OK; byte++) {
        uint8_t part = 0;
        ret = hbprobe_fpga_spi_reg_read8(
            (uint8_t)(DSI_REG_SNAPSHOT_BASE + byte), &part);
        result |= (uint64_t)part << (byte * 8U);
    }
    if (ret == ESP_OK) {
        *value = result;
    }
    return ret;
}

esp_err_t hbprobe_dsi_payload_stats_snapshot(hbprobe_dsi_tx_stats_t *stats,
                                             uint8_t fpga_version)
{
    if (stats == NULL || fpga_version < HBPROBE_DSI_FPGA_PAYLOAD_VERSION ||
        fpga_version > HBPROBE_DSI_FPGA_VERSION_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(stats, 0, sizeof(*stats));
    stats->magic = HBPROBE_DSI_TX_STATS_MAGIC;
    stats->version = HBPROBE_DSI_TX_STATS_VERSION;
    stats->counter_count = HBPROBE_DSI_COUNTER_COUNT;
    stats->fpga_version = fpga_version;

    uint8_t old_status = 0;
    esp_err_t ret = hbprobe_fpga_spi_reg_read8(DSI_REG_STATUS, &old_status);
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_reg_write8(DSI_REG_COMMAND,
                                          DSI_COMMAND_SNAPSHOT);
    }
    uint8_t status = old_status;
    const uint8_t old_ack = old_status & DSI_STATUS_SNAPSHOT_ACK;
    for (uint32_t elapsed_ms = 0;
         ret == ESP_OK && elapsed_ms < DSI_STATS_TIMEOUT_MS; elapsed_ms++) {
        ret = hbprobe_fpga_spi_reg_read8(DSI_REG_STATUS, &status);
        if (ret != ESP_OK ||
            (status & DSI_STATUS_SNAPSHOT_ACK) != old_ack) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (ret == ESP_OK &&
        (status & DSI_STATUS_SNAPSHOT_ACK) == old_ack) {
        ret = ESP_ERR_TIMEOUT;
    }

    stats->fpga_status = status;
    for (uint8_t selector = 0;
         ret == ESP_OK && selector < HBPROBE_DSI_COUNTER_COUNT;
         selector++) {
        uint64_t value = 0;
        ret = read_selected_counter(selector, &value);
        if (ret == ESP_OK) {
            stats->value[selector] = value;
        }
    }
    stats->error = ret;
    return ret;
}

esp_err_t hbprobe_dsi_payload_wait_active(uint32_t timeout_ms,
                                         hbprobe_dsi_tx_stats_t *stats,
                                         uint8_t fpga_version)
{
    for (uint32_t elapsed_ms = 0; elapsed_ms < timeout_ms; elapsed_ms++) {
        esp_err_t ret = hbprobe_dsi_payload_stats_snapshot(stats,
                                                           fpga_version);
        if (ret != ESP_OK) {
            return ret;
        }
        if (stats->value[HBPROBE_DSI_COUNTER_TARGET_PACKETS] != 0U &&
            stats->value[HBPROBE_DSI_COUNTER_DSI_PAYLOAD_BYTES] != 0U) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return ESP_ERR_TIMEOUT;
}
