#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/parlio_tx.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"

#if P4_TB_ENABLE_DSI_TX_SMOKE
#include "esp32p4_dsi_tx_smoke.h"
#endif

#define TB_CACHE_LINE_SIZE 64U
#define TB_TX_CLK_GPIO GPIO_NUM_17
#define TB_DMA_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT)
#define TB_DEFAULT_PATTERN TB_PATTERN_COUNTER16
#define TB_DEFAULT_FREQUENCY_HZ 10000000U
#define TB_SPI4_CS_SETUP_SCK_CYCLES 2U
#define TB_SPI4_CS_HOLD_SCK_CYCLES 2U
#define TB_SPI4_CS_HIGH_SCK_CYCLES 4U

typedef enum {
    TB_PATTERN_NONE = 0,
    TB_PATTERN_COUNTER8,
    TB_PATTERN_COUNTER16,
    TB_PATTERN_GRAY16,
    TB_PATTERN_WALKING16,
    TB_PATTERN_ADVMIX16,
    TB_PATTERN_SPI4,
    TB_PATTERN_STATIC16,
} tb_pattern_t;

static const char *TAG = "esp32p4_tb";

static const gpio_num_t s_data_gpios[16] = {
    GPIO_NUM_26, GPIO_NUM_27, GPIO_NUM_28, GPIO_NUM_29,
    GPIO_NUM_30, GPIO_NUM_31, GPIO_NUM_32, GPIO_NUM_33,
    GPIO_NUM_20, GPIO_NUM_21, GPIO_NUM_22, GPIO_NUM_6,
    GPIO_NUM_13, GPIO_NUM_14, GPIO_NUM_15, GPIO_NUM_12,
};

static parlio_tx_unit_handle_t s_tx_unit;
static uint8_t *s_payload;
static size_t s_payload_bytes;
static tb_pattern_t s_pattern;
static uint32_t s_frequency_hz;
static uint32_t s_last_error;
static uint16_t s_static16_value;
static gpio_drive_cap_t s_data_drive_cap = GPIO_DRIVE_CAP_1;
static gpio_drive_cap_t s_clk_drive_cap = GPIO_DRIVE_CAP_1;
static uint64_t s_gpio_debug_output_mask;
static uint64_t s_gpio_debug_level_mask;

static void tb_force_gpio_output_enable(gpio_num_t gpio_num)
{
    if (gpio_num < 0) {
        return;
    }
    if (gpio_num < 32) {
        GPIO.enable_w1ts.val = BIT(gpio_num);
    } else {
        GPIO.enable1_w1ts.val = BIT(gpio_num - 32);
    }
}

static void tb_force_tx_clk_output(void)
{
    gpio_reset_pin(TB_TX_CLK_GPIO);
    gpio_set_pull_mode(TB_TX_CLK_GPIO, GPIO_FLOATING);
    gpio_set_drive_capability(TB_TX_CLK_GPIO, s_clk_drive_cap);
    esp_rom_gpio_connect_out_signal(TB_TX_CLK_GPIO,
                                    PARLIO_TX_CLK_PAD_OUT_IDX,
                                    false, false);
    GPIO.func_out_sel_cfg[TB_TX_CLK_GPIO].oen_sel = 1;
    tb_force_gpio_output_enable(TB_TX_CLK_GPIO);
}

static const char *tb_pattern_name(tb_pattern_t pattern)
{
    switch (pattern) {
    case TB_PATTERN_COUNTER8:
        return "counter8";
    case TB_PATTERN_COUNTER16:
        return "counter16";
    case TB_PATTERN_GRAY16:
        return "gray16";
    case TB_PATTERN_WALKING16:
        return "walking16";
    case TB_PATTERN_ADVMIX16:
        return "advmix16";
    case TB_PATTERN_SPI4:
        return "spi4";
    case TB_PATTERN_STATIC16:
        return "static16";
    default:
        return "none";
    }
}

static void tb_release_payload(void)
{
    heap_caps_free(s_payload);
    s_payload = NULL;
    s_payload_bytes = 0;
}

static void tb_stop(void)
{
    if (s_tx_unit != NULL) {
        (void)parlio_tx_unit_disable(s_tx_unit);
        (void)parlio_del_tx_unit(s_tx_unit);
        s_tx_unit = NULL;
    }
    tb_release_payload();
    s_pattern = TB_PATTERN_NONE;
    s_frequency_hz = 0;
}

static bool tb_parse_gpio_ref(const char *text, gpio_num_t *gpio_num)
{
    if (text == NULL || gpio_num == NULL || text[0] == '\0') {
        return false;
    }
    if ((text[0] == 'D' || text[0] == 'd') && text[1] != '\0') {
        char *end = NULL;
        uint32_t lane = (uint32_t)strtoul(text + 1, &end, 0);
        if (end != text + 1 && *end == '\0' && lane < 16U) {
            *gpio_num = s_data_gpios[lane];
            return true;
        }
    }
    if ((text[0] == 'C' || text[0] == 'c') &&
        (text[1] == 'L' || text[1] == 'l') &&
        (text[2] == 'K' || text[2] == 'k') &&
        text[3] == '\0') {
        *gpio_num = TB_TX_CLK_GPIO;
        return true;
    }
    char *end = NULL;
    uint32_t value = (uint32_t)strtoul(text, &end, 0);
    if (end == text || *end != '\0' || value >= GPIO_NUM_MAX) {
        return false;
    }
    *gpio_num = (gpio_num_t)value;
    return true;
}

static esp_err_t tb_gpio_debug_set(gpio_num_t gpio_num, const char *mode,
                                   gpio_drive_cap_t drive_cap)
{
    if (gpio_num < 0 || gpio_num >= GPIO_NUM_MAX || mode == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    tb_stop();
    const uint64_t pin_mask = BIT64(gpio_num);
    if (strcmp(mode, "input") == 0 || strcmp(mode, "in") == 0 ||
        strcmp(mode, "z") == 0) {
        gpio_reset_pin(gpio_num);
        const gpio_config_t input_cfg = {
            .pin_bit_mask = pin_mask,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t ret = gpio_config(&input_cfg);
        if (ret == ESP_OK) {
            s_gpio_debug_output_mask &= ~pin_mask;
            s_gpio_debug_level_mask &= ~pin_mask;
        }
        return ret;
    }

    int level = -1;
    if (strcmp(mode, "low") == 0 || strcmp(mode, "0") == 0) {
        level = 0;
    } else if (strcmp(mode, "high") == 0 || strcmp(mode, "1") == 0) {
        level = 1;
    } else if (strcmp(mode, "toggle") == 0 || strcmp(mode, "tog") == 0) {
        if ((s_gpio_debug_output_mask & pin_mask) != 0U) {
            level = (s_gpio_debug_level_mask & pin_mask) ? 0 : 1;
        } else {
            level = gpio_get_level(gpio_num) ? 0 : 1;
        }
    } else {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_reset_pin(gpio_num);
    const gpio_config_t output_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&output_cfg);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = gpio_set_drive_capability(gpio_num, drive_cap);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = gpio_set_level(gpio_num, level);
    if (ret == ESP_OK) {
        s_gpio_debug_output_mask |= pin_mask;
        if (level != 0) {
            s_gpio_debug_level_mask |= pin_mask;
        } else {
            s_gpio_debug_level_mask &= ~pin_mask;
        }
    }
    return ret;
}

static esp_err_t tb_gpio_debug_set_all(const char *mode,
                                       gpio_drive_cap_t drive_cap)
{
    esp_err_t first_error = ESP_OK;
    for (uint32_t i = 0; i < 16U; i++) {
        esp_err_t ret = tb_gpio_debug_set(s_data_gpios[i], mode, drive_cap);
        if (first_error == ESP_OK && ret != ESP_OK) {
            first_error = ret;
        }
    }
    esp_err_t ret = tb_gpio_debug_set(TB_TX_CLK_GPIO, mode, drive_cap);
    if (first_error == ESP_OK && ret != ESP_OK) {
        first_error = ret;
    }
    return first_error;
}

static void tb_print_status(void)
{
    printf("status pattern=%s frequency_hz=%" PRIu32
           " payload_bytes=%u tx_clk_gpio=%d last_error=0x%08" PRIx32
           " data_drive=%d clk_drive=%d"
           " internal_free=%u internal_largest=%u\n",
           tb_pattern_name(s_pattern),
           s_frequency_hz,
           (unsigned)s_payload_bytes,
           (int)TB_TX_CLK_GPIO,
           s_last_error,
           (int)s_data_drive_cap,
           (int)s_clk_drive_cap,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static esp_err_t tb_alloc_payload(size_t bytes)
{
    tb_release_payload();
    s_payload = heap_caps_aligned_alloc(TB_CACHE_LINE_SIZE, bytes, TB_DMA_CAPS);
    if (s_payload == NULL) {
        s_payload_bytes = 0;
        return ESP_ERR_NO_MEM;
    }
    s_payload_bytes = bytes;
    memset(s_payload, 0, s_payload_bytes);
    return ESP_OK;
}

static esp_err_t tb_prepare_counter8(void)
{
    const size_t samples = 256U;
    ESP_RETURN_ON_ERROR(tb_alloc_payload(samples), TAG, "alloc counter8 payload failed");
    for (size_t i = 0; i < samples; i++) {
        s_payload[i] = (uint8_t)i;
    }
    return ESP_OK;
}

static esp_err_t tb_prepare_counter16(bool gray)
{
    const size_t samples = 65536U;
    ESP_RETURN_ON_ERROR(tb_alloc_payload(samples * 2U), TAG, "alloc counter16 payload failed");
    for (uint32_t i = 0; i < samples; i++) {
        uint16_t value = (uint16_t)i;
        if (gray) {
            value = (uint16_t)(value ^ (value >> 1U));
        }
        s_payload[2U * i] = (uint8_t)(value & 0xFFU);
        s_payload[2U * i + 1U] = (uint8_t)(value >> 8U);
    }
    return ESP_OK;
}

static esp_err_t tb_prepare_static16(uint16_t value)
{
    const size_t samples = 1024U;
    ESP_RETURN_ON_ERROR(tb_alloc_payload(samples * 2U), TAG, "alloc static16 payload failed");
    for (uint32_t i = 0; i < samples; i++) {
        s_payload[2U * i] = (uint8_t)(value & 0xFFU);
        s_payload[2U * i + 1U] = (uint8_t)(value >> 8U);
    }
    return ESP_OK;
}

static esp_err_t tb_prepare_walking16(void)
{
    const size_t samples = 32U;
    ESP_RETURN_ON_ERROR(tb_alloc_payload(samples * 2U), TAG, "alloc walking16 payload failed");
    for (uint32_t i = 0; i < samples; i++) {
        uint16_t value = (uint16_t)(1U << (i & 15U));
        s_payload[2U * i] = (uint8_t)(value & 0xFFU);
        s_payload[2U * i + 1U] = (uint8_t)(value >> 8U);
    }
    return ESP_OK;
}

static esp_err_t tb_prepare_advmix16(void)
{
    static const uint16_t symbols[16] = {
        0x0000, 0xFFFF, 0x00FF, 0xFF00, 0x3333, 0xCCCC, 0x5555, 0xAAAA,
        0x3C3C, 0xC3C3, 0x6969, 0x9696, 0x5AA5, 0xA55A, 0x8778, 0x7887,
    };
    const size_t samples = 65536U;
    ESP_RETURN_ON_ERROR(tb_alloc_payload(samples * 2U), TAG, "alloc advmix16 payload failed");
    for (uint32_t i = 0; i < samples; i++) {
        /*
         * One PRLE u64 word covers 32 samples per 2-channel pair. Change the
         * full 16-bit sample every 64 samples to create short 2-word RLE runs:
         * low enough entropy to exercise RLE, still much denser than idle/SPI CS.
         */
        const uint32_t symbol = i / 64U;
        const uint16_t value = symbols[symbol & 15U];
        s_payload[2U * i] = (uint8_t)(value & 0xFFU);
        s_payload[2U * i + 1U] = (uint8_t)(value >> 8U);
    }
    return ESP_OK;
}

static uint8_t tb_spi4_mosi_byte(uint32_t bus, uint32_t byte_index)
{
    static const uint8_t seq[4][8] = {
        {0x9a, 0xa5, 0x3c, 0xc3, 0x5a, 0x81, 0x7e, 0x24},
        {0x6d, 0x96, 0xf0, 0x0f, 0x33, 0xcc, 0x55, 0xaa},
        {0x12, 0x48, 0x84, 0x21, 0xde, 0xad, 0xbe, 0xef},
        {0xfe, 0x01, 0x87, 0x78, 0x69, 0x96, 0xb4, 0x4b},
    };
    return seq[bus & 3U][byte_index & 7U];
}

static uint8_t tb_spi4_miso_byte(uint32_t bus, uint32_t byte_index)
{
    return (uint8_t)(tb_spi4_mosi_byte(bus, byte_index) ^
                     (uint8_t)(0xa5U + bus * 0x11U));
}

typedef enum {
    TB_SPI4_PHASE_CS_HIGH = 0,
    TB_SPI4_PHASE_CS_SETUP_LOW,
    TB_SPI4_PHASE_TRANSFER,
    TB_SPI4_PHASE_CS_HOLD_LOW,
} tb_spi4_phase_t;

typedef struct {
    uint32_t sclk_hz;
    uint32_t half_phase;
    uint32_t half_hz;
    uint32_t setup_samples;
    uint32_t hold_samples;
    uint32_t high_samples;
    uint32_t delay_left;
    uint32_t byte_index;
    uint8_t bit_index;
    uint8_t mosi_bit;
    uint8_t miso_bit;
    bool sclk;
    bool finish_byte_on_fall;
    bool load_next_on_high;
    tb_spi4_phase_t phase;
} tb_spi4_bus_state_t;

static void tb_spi4_bus_load_bit(tb_spi4_bus_state_t *bus, uint32_t bus_index)
{
    bus->mosi_bit = (uint8_t)((tb_spi4_mosi_byte(bus_index, bus->byte_index) >>
                               (7U - bus->bit_index)) & 1U);
    bus->miso_bit = (uint8_t)((tb_spi4_miso_byte(bus_index, bus->byte_index) >>
                               (7U - bus->bit_index)) & 1U);
}

static void tb_spi4_bus_init(tb_spi4_bus_state_t *bus, uint32_t sclk_hz,
                             uint32_t sample_hz, uint32_t bus_index)
{
    memset(bus, 0, sizeof(*bus));
    bus->sclk_hz = sclk_hz;
    bus->half_hz = sclk_hz * 2U;
    const uint32_t sclk_period_samples = (sample_hz + sclk_hz - 1U) / sclk_hz;
    bus->setup_samples = sclk_period_samples * TB_SPI4_CS_SETUP_SCK_CYCLES;
    bus->hold_samples = sclk_period_samples * TB_SPI4_CS_HOLD_SCK_CYCLES;
    bus->high_samples = sclk_period_samples * TB_SPI4_CS_HIGH_SCK_CYCLES;
    if (bus->setup_samples < 4U) {
        bus->setup_samples = 4U;
    }
    if (bus->hold_samples < 4U) {
        bus->hold_samples = 4U;
    }
    if (bus->high_samples < 8U) {
        bus->high_samples = 8U;
    }
    bus->phase = TB_SPI4_PHASE_CS_HIGH;
    bus->delay_left = bus->high_samples;
    tb_spi4_bus_load_bit(bus, bus_index);
}

static uint8_t tb_spi4_current_bit(uint32_t bus_index, const tb_spi4_bus_state_t *bus,
                                   bool miso)
{
    if (bus->phase == TB_SPI4_PHASE_CS_HIGH ||
        bus->phase == TB_SPI4_PHASE_CS_HOLD_LOW) {
        return 0;
    }
    return miso ? bus->miso_bit : bus->mosi_bit;
}

static bool tb_spi4_delay_done(tb_spi4_bus_state_t *bus)
{
    if (bus->delay_left > 0U) {
        bus->delay_left--;
        return false;
    }
    return true;
}

static void tb_spi4_bus_advance(tb_spi4_bus_state_t *bus, uint32_t bus_index,
                                uint32_t sample_hz)
{
    if (bus->phase == TB_SPI4_PHASE_CS_HIGH) {
        bus->sclk = false;
        bus->half_phase = 0;
        bus->mosi_bit = 0;
        bus->miso_bit = 0;
        if (!tb_spi4_delay_done(bus)) {
            return;
        }
        bus->phase = TB_SPI4_PHASE_CS_SETUP_LOW;
        bus->delay_left = bus->setup_samples;
        bus->bit_index = 0;
        bus->finish_byte_on_fall = false;
        bus->load_next_on_high = false;
        tb_spi4_bus_load_bit(bus, bus_index);
        return;
    }

    if (bus->phase == TB_SPI4_PHASE_CS_SETUP_LOW) {
        bus->sclk = false;
        bus->half_phase = 0;
        if (!tb_spi4_delay_done(bus)) {
            return;
        }
        bus->phase = TB_SPI4_PHASE_TRANSFER;
        return;
    }

    if (bus->phase == TB_SPI4_PHASE_CS_HOLD_LOW) {
        bus->sclk = false;
        bus->half_phase = 0;
        if (!tb_spi4_delay_done(bus)) {
            return;
        }
        bus->phase = TB_SPI4_PHASE_CS_HIGH;
        bus->delay_left = bus->high_samples;
        bus->mosi_bit = 0;
        bus->miso_bit = 0;
        return;
    }

    if (bus->sclk && bus->load_next_on_high) {
        tb_spi4_bus_load_bit(bus, bus_index);
        bus->load_next_on_high = false;
    }

    bus->half_phase += bus->half_hz;
    while (bus->half_phase >= sample_hz) {
        bus->half_phase -= sample_hz;
        bus->sclk = !bus->sclk;
        if (bus->sclk) {
            if (bus->bit_index >= 7U) {
                bus->finish_byte_on_fall = true;
            } else {
                bus->bit_index++;
                bus->load_next_on_high = true;
            }
        } else {
            if (bus->finish_byte_on_fall) {
                bus->phase = TB_SPI4_PHASE_CS_HOLD_LOW;
                bus->sclk = false;
                bus->bit_index = 0;
                bus->delay_left = bus->hold_samples;
                bus->byte_index++;
                bus->mosi_bit = 0;
                bus->miso_bit = 0;
                bus->finish_byte_on_fall = false;
                bus->load_next_on_high = false;
                break;
            }
        }
    }
}

static esp_err_t tb_prepare_spi4(uint32_t sample_hz)
{
    static const uint32_t sclk_hz[4] = {300000U, 7000000U, 13000000U, 19000000U};
    const size_t samples = 131072U;
    tb_spi4_bus_state_t bus[4];

    if (sample_hz < 40000000U) {
        ESP_LOGW(TAG, "spi4 sample clock %" PRIu32
                 " is below the recommended 40 MHz for 19 MHz SCLK",
                 sample_hz);
    }
    ESP_RETURN_ON_ERROR(tb_alloc_payload(samples * 2U), TAG, "alloc spi4 payload failed");

    for (uint32_t i = 0; i < 4U; i++) {
        tb_spi4_bus_init(&bus[i], sclk_hz[i], sample_hz, i);
    }

    for (uint32_t sample = 0; sample < samples; sample++) {
        uint16_t value = 0;
        for (uint32_t i = 0; i < 4U; i++) {
            const uint32_t base = i * 4U;
            if (bus[i].sclk) {
                value |= (uint16_t)(1U << base);
            }
            if (tb_spi4_current_bit(i, &bus[i], false)) {
                value |= (uint16_t)(1U << (base + 1U));
            }
            if (tb_spi4_current_bit(i, &bus[i], true)) {
                value |= (uint16_t)(1U << (base + 2U));
            }
            if (bus[i].phase == TB_SPI4_PHASE_CS_HIGH) {
                value |= (uint16_t)(1U << (base + 3U));
            }
        }
        s_payload[2U * sample] = (uint8_t)(value & 0xFFU);
        s_payload[2U * sample + 1U] = (uint8_t)(value >> 8U);
        for (uint32_t i = 0; i < 4U; i++) {
            tb_spi4_bus_advance(&bus[i], i, sample_hz);
        }
    }
    return ESP_OK;
}

static esp_err_t tb_start(tb_pattern_t pattern, uint32_t frequency_hz)
{
    if (frequency_hz == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    tb_stop();

    uint32_t data_width = 16U;
    esp_err_t ret = ESP_OK;
    switch (pattern) {
    case TB_PATTERN_COUNTER8:
        data_width = 8U;
        ret = tb_prepare_counter8();
        break;
    case TB_PATTERN_COUNTER16:
        data_width = 16U;
        ret = tb_prepare_counter16(false);
        break;
    case TB_PATTERN_GRAY16:
        data_width = 16U;
        ret = tb_prepare_counter16(true);
        break;
    case TB_PATTERN_WALKING16:
        data_width = 16U;
        ret = tb_prepare_walking16();
        break;
    case TB_PATTERN_ADVMIX16:
        data_width = 16U;
        ret = tb_prepare_advmix16();
        break;
    case TB_PATTERN_SPI4:
        data_width = 16U;
        ret = tb_prepare_spi4(frequency_hz);
        break;
    case TB_PATTERN_STATIC16:
        data_width = 16U;
        ret = tb_prepare_static16(s_static16_value);
        break;
    default:
        ret = ESP_ERR_INVALID_ARG;
        break;
    }
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        tb_stop();
        return ret;
    }

    parlio_tx_unit_config_t tx_cfg = {
        .clk_src = PARLIO_CLK_SRC_DEFAULT,
        .clk_in_gpio_num = -1,
        .input_clk_src_freq_hz = 0,
        .output_clk_freq_hz = frequency_hz,
        .data_width = data_width,
        .clk_out_gpio_num = TB_TX_CLK_GPIO,
        .valid_gpio_num = -1,
        .trans_queue_depth = 2,
        .max_transfer_size = s_payload_bytes,
        .dma_burst_size = 64,
        .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .shift_edge = PARLIO_SHIFT_EDGE_POS,
        .flags.clk_gate_en = false,
    };
    for (uint32_t i = 0; i < PARLIO_TX_UNIT_MAX_DATA_WIDTH; i++) {
        tx_cfg.data_gpio_nums[i] = -1;
    }
    for (uint32_t i = 0; i < data_width; i++) {
        tx_cfg.data_gpio_nums[i] = s_data_gpios[i];
        (void)gpio_set_drive_capability(s_data_gpios[i], s_data_drive_cap);
    }
    (void)gpio_set_drive_capability(TB_TX_CLK_GPIO, s_clk_drive_cap);

    ret = parlio_new_tx_unit(&tx_cfg, &s_tx_unit);
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        tb_stop();
        return ret;
    }
    ret = parlio_tx_unit_enable(s_tx_unit);
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        tb_stop();
        return ret;
    }
    ret = esp_cache_msync(s_payload, s_payload_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        tb_stop();
        return ret;
    }

    const parlio_transmit_config_t trans_cfg = {
        .idle_value = 0,
        .flags = {
            .loop_transmission = true,
        },
    };
    ret = parlio_tx_unit_transmit(s_tx_unit, s_payload, s_payload_bytes * 8U,
                                  &trans_cfg);
    if (ret != ESP_OK) {
        s_last_error = (uint32_t)ret;
        tb_stop();
        return ret;
    }
    tb_force_tx_clk_output();

    s_pattern = pattern;
    s_frequency_hz = frequency_hz;
    s_last_error = 0;
    return ESP_OK;
}

static void tb_print_help(void)
{
    printf("commands:\n");
    printf("  help\n");
    printf("  status\n");
    printf("  stop\n");
    printf("  gray16 <freq_hz> [data_drive] [clk_drive]\n");
    printf("  counter16 <freq_hz> [data_drive] [clk_drive]\n");
    printf("  counter8 <freq_hz> [data_drive] [clk_drive]\n");
    printf("  walking16 <freq_hz> [data_drive] [clk_drive]\n");
    printf("  advmix16 <freq_hz> [data_drive] [clk_drive]\n");
    printf("  spi4 <freq_hz> [data_drive] [clk_drive]  # 4 SPI groups: 300k/7M/13M/19M SCLK\n");
    printf("  static16 <value> <freq_hz> [data_drive] [clk_drive]\n");
    printf("  gpio <gpio|D0..D15|CLK> <input|low|high|toggle> [drive]\n");
    printf("  gpio-all <input|low|high|toggle> [drive]\n");
    printf("notes:\n");
    printf("  freq_hz is PARLIO TX clock/sample rate; D0 toggles at freq_hz/2.\n");
    printf("  drive caps are 0..3; default data=1 clk=1 to reduce jumper-wire ringing.\n");
    printf("  pins: D0..D15=GPIO26..33,20,21,22,6,13,14,15,12; CLK=GPIO17.\n");
}

static char *tb_skip_spaces(char *p)
{
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    return p;
}

static void tb_handle_line(char *line)
{
    char *cmd = tb_skip_spaces(line);
    char *arg = cmd;
    while (*arg != '\0' && !isspace((unsigned char)*arg)) {
        arg++;
    }
    if (*arg != '\0') {
        *arg++ = '\0';
    }
    arg = tb_skip_spaces(arg);

    if (cmd[0] == '\0') {
        return;
    } else if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
        tb_print_help();
    } else if (strcmp(cmd, "status") == 0) {
        tb_print_status();
    } else if (strcmp(cmd, "stop") == 0) {
        tb_stop();
        printf("ok stopped\n");
    } else if (strcmp(cmd, "gpio") == 0) {
        char *gpio_arg = arg;
        while (*arg != '\0' && !isspace((unsigned char)*arg)) {
            arg++;
        }
        if (*arg != '\0') {
            *arg++ = '\0';
        }
        arg = tb_skip_spaces(arg);
        char *mode_arg = arg;
        while (*arg != '\0' && !isspace((unsigned char)*arg)) {
            arg++;
        }
        if (*arg != '\0') {
            *arg++ = '\0';
        }
        arg = tb_skip_spaces(arg);
        gpio_num_t gpio_num = GPIO_NUM_NC;
        if (!tb_parse_gpio_ref(gpio_arg, &gpio_num) || mode_arg[0] == '\0') {
            printf("error usage: gpio <gpio|D0..D15|CLK> <input|low|high|toggle> [drive]\n");
            return;
        }
        gpio_drive_cap_t drive_cap = s_data_drive_cap;
        if (*arg != '\0') {
            char *end = NULL;
            uint32_t drive = (uint32_t)strtoul(arg, &end, 0);
            if (arg == end || drive > 3U) {
                printf("error invalid drive\n");
                return;
            }
            drive_cap = (gpio_drive_cap_t)drive;
        }
        esp_err_t ret = tb_gpio_debug_set(gpio_num, mode_arg, drive_cap);
        s_last_error = (uint32_t)ret;
        if (ret == ESP_OK) {
            printf("ok gpio gpio=%d mode=%s level=%d drive=%d\n",
                   (int)gpio_num, mode_arg, gpio_get_level(gpio_num),
                   (int)drive_cap);
        } else {
            printf("error gpio_failed gpio=%d mode=%s ret=0x%08" PRIx32 "\n",
                   (int)gpio_num, mode_arg, (uint32_t)ret);
        }
    } else if (strcmp(cmd, "gpio-all") == 0) {
        char *mode_arg = arg;
        while (*arg != '\0' && !isspace((unsigned char)*arg)) {
            arg++;
        }
        if (*arg != '\0') {
            *arg++ = '\0';
        }
        arg = tb_skip_spaces(arg);
        if (mode_arg[0] == '\0') {
            printf("error usage: gpio-all <input|low|high|toggle> [drive]\n");
            return;
        }
        gpio_drive_cap_t drive_cap = s_data_drive_cap;
        if (*arg != '\0') {
            char *end = NULL;
            uint32_t drive = (uint32_t)strtoul(arg, &end, 0);
            if (arg == end || drive > 3U) {
                printf("error invalid drive\n");
                return;
            }
            drive_cap = (gpio_drive_cap_t)drive;
        }
        esp_err_t ret = tb_gpio_debug_set_all(mode_arg, drive_cap);
        s_last_error = (uint32_t)ret;
        if (ret == ESP_OK) {
            printf("ok gpio-all mode=%s drive=%d\n", mode_arg, (int)drive_cap);
        } else {
            printf("error gpio_all_failed mode=%s ret=0x%08" PRIx32 "\n",
                   mode_arg, (uint32_t)ret);
        }
    } else if (strcmp(cmd, "static16") == 0) {
        char *end = NULL;
        uint32_t value = (uint32_t)strtoul(arg, &end, 0);
        if (arg == end || value > 0xFFFFU) {
            printf("error invalid static16 value\n");
            return;
        }
        arg = tb_skip_spaces(end);
        uint32_t hz = (uint32_t)strtoul(arg, &end, 0);
        if (arg == end || hz == 0U) {
            printf("error invalid frequency\n");
            return;
        }
        arg = tb_skip_spaces(end);
        gpio_drive_cap_t data_drive = s_data_drive_cap;
        gpio_drive_cap_t clk_drive = s_clk_drive_cap;
        if (*arg != '\0') {
            uint32_t drive = (uint32_t)strtoul(arg, &end, 0);
            if (arg == end || drive > 3U) {
                printf("error invalid data_drive\n");
                return;
            }
            data_drive = (gpio_drive_cap_t)drive;
            arg = tb_skip_spaces(end);
            if (*arg != '\0') {
                drive = (uint32_t)strtoul(arg, &end, 0);
                if (arg == end || drive > 3U) {
                    printf("error invalid clk_drive\n");
                    return;
                }
                clk_drive = (gpio_drive_cap_t)drive;
            } else {
                clk_drive = data_drive;
            }
        }
        s_static16_value = (uint16_t)value;
        s_data_drive_cap = data_drive;
        s_clk_drive_cap = clk_drive;
        esp_err_t ret = tb_start(TB_PATTERN_STATIC16, hz);
        if (ret == ESP_OK) {
            printf("ok started pattern=static16 value=0x%04" PRIx32
                   " frequency_hz=%" PRIu32
                   " payload_bytes=%u data_drive=%d clk_drive=%d\n",
                   value, hz, (unsigned)s_payload_bytes,
                   (int)s_data_drive_cap, (int)s_clk_drive_cap);
        } else {
            printf("error start_failed ret=0x%08" PRIx32 "\n", (uint32_t)ret);
        }
    } else if (strcmp(cmd, "gray16") == 0 ||
               strcmp(cmd, "counter16") == 0 ||
               strcmp(cmd, "counter8") == 0 ||
               strcmp(cmd, "walking16") == 0 ||
               strcmp(cmd, "advmix16") == 0 ||
               strcmp(cmd, "spi4") == 0) {
        char *end = NULL;
        uint32_t hz = (uint32_t)strtoul(arg, &end, 0);
        if (arg == end || hz == 0U) {
            printf("error invalid frequency\n");
            return;
        }
        arg = tb_skip_spaces(end);
        gpio_drive_cap_t data_drive = s_data_drive_cap;
        gpio_drive_cap_t clk_drive = s_clk_drive_cap;
        if (*arg != '\0') {
            uint32_t drive = (uint32_t)strtoul(arg, &end, 0);
            if (arg == end || drive > 3U) {
                printf("error invalid data_drive\n");
                return;
            }
            data_drive = (gpio_drive_cap_t)drive;
            arg = tb_skip_spaces(end);
            if (*arg != '\0') {
                drive = (uint32_t)strtoul(arg, &end, 0);
                if (arg == end || drive > 3U) {
                    printf("error invalid clk_drive\n");
                    return;
                }
                clk_drive = (gpio_drive_cap_t)drive;
            } else {
                clk_drive = data_drive;
            }
        }
        tb_pattern_t pattern = TB_PATTERN_COUNTER8;
        if (strcmp(cmd, "gray16") == 0) {
            pattern = TB_PATTERN_GRAY16;
        } else if (strcmp(cmd, "counter16") == 0) {
            pattern = TB_PATTERN_COUNTER16;
        } else if (strcmp(cmd, "walking16") == 0) {
            pattern = TB_PATTERN_WALKING16;
        } else if (strcmp(cmd, "advmix16") == 0) {
            pattern = TB_PATTERN_ADVMIX16;
        } else if (strcmp(cmd, "spi4") == 0) {
            pattern = TB_PATTERN_SPI4;
        }
        s_data_drive_cap = data_drive;
        s_clk_drive_cap = clk_drive;
        esp_err_t ret = tb_start(pattern, hz);
        if (ret == ESP_OK) {
            printf("ok started pattern=%s frequency_hz=%" PRIu32
                   " payload_bytes=%u data_drive=%d clk_drive=%d\n",
                   tb_pattern_name(pattern), hz, (unsigned)s_payload_bytes,
                   (int)s_data_drive_cap, (int)s_clk_drive_cap);
        } else {
            printf("error start_failed ret=0x%08" PRIx32 "\n", (uint32_t)ret);
        }
    } else {
        printf("error unknown command: %s\n", cmd);
    }
}

void app_main(void)
{
    setvbuf(stdin, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);

#if P4_TB_ENABLE_DSI_TX_SMOKE
    esp32p4_dsi_tx_smoke_console();
    return;
#endif

    printf("\nESP32-P4 PARLIO TX testbench ready\n");
    tb_print_help();
    esp_err_t ret = tb_start(TB_DEFAULT_PATTERN, TB_DEFAULT_FREQUENCY_HZ);
    if (ret == ESP_OK) {
        printf("default started pattern=%s frequency_hz=%" PRIu32
               " payload_bytes=%u data_drive=%d clk_drive=%d\n",
               tb_pattern_name(TB_DEFAULT_PATTERN),
               (uint32_t)TB_DEFAULT_FREQUENCY_HZ,
               (unsigned)s_payload_bytes,
               (int)s_data_drive_cap,
               (int)s_clk_drive_cap);
    } else {
        printf("default start_failed ret=0x%08" PRIx32 "\n", (uint32_t)ret);
    }
    printf("tb> ");
    fflush(stdout);

    char line[128];
    while (true) {
        if (fgets(line, sizeof(line), stdin) == NULL) {
            vTaskDelay(pdMS_TO_TICKS(10));
            clearerr(stdin);
            continue;
        }
        line[strcspn(line, "\r\n")] = '\0';
        tb_handle_line(line);
        printf("tb> ");
        fflush(stdout);
    }
}
