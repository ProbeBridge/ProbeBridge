#include "hbprobe_dap.h"

#include <inttypes.h>
#include <string.h>

#include "DAP_config.h"
#include "DAP.h"
#include "hbprobe_dedicated_io.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_clk_tree.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_private/gpio.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hal/spi_ll.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_sig_map.h"
#include "soc/spi_struct.h"

static const char *TAG = "hbprobe_dap";
static const char *s_unique_id = "0001A0000000";
static const char *s_version = "0.2.0";
#define HBPROBE_DEFAULT_SWD_IO_MODE HBPROBE_SWD_IO_DEDICATED
#define HBPROBE_DEFAULT_SWD_SPI_CLOCK_KHZ (DAP_DEFAULT_SWJ_CLOCK / 1000U)
#define HBPROBE_SPI_HS_CLK_FREQ_MAX (160U * 1000U * 1000U)
#define HBPROBE_SPI_MST_CLK_FREQ_MAX (80U * 1000U * 1000U)
#define HBPROBE_SWD_SPI_FAST_UPDATE_ON_SHAPE 1
#define HBPROBE_SWD_SPI_READ_ACK_DATA_COMBINED 0
#define HBPROBE_SWD_SPI_DUAL_PERIPH_RX32 1
#define HBPROBE_SWD_SPI_REQ_ACK_MIXED 0
#define HBPROBE_SWD_SPI_ACK4_ON_SPI2 0
typedef enum {
    HBPROBE_SWD_SPI_FAST_SHAPE_NONE = 0,
    HBPROBE_SWD_SPI_FAST_SHAPE_TX8,
    HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK12,
    HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_DUMMY4,
    HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX4,
    HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX5,
    HBPROBE_SWD_SPI_FAST_SHAPE_RX32,
    HBPROBE_SWD_SPI_FAST_SHAPE_RX33,
    HBPROBE_SWD_SPI_FAST_SHAPE_RX34,
    HBPROBE_SWD_SPI_FAST_SHAPE_RX36,
    HBPROBE_SWD_SPI_FAST_SHAPE_TX32,
    HBPROBE_SWD_SPI_FAST_SHAPE_TX33,
    HBPROBE_SWD_SPI_FAST_SHAPE_DUMMY_TX33,
} hbprobe_swd_spi_fast_shape_t;

typedef enum {
    HBPROBE_SWD_ROUTE_GPIO = 0,
    HBPROBE_SWD_ROUTE_GPIO_INPUT,
    HBPROBE_SWD_ROUTE_SPI_TX,
    HBPROBE_SWD_ROUTE_SPI_RX,
    HBPROBE_SWD_ROUTE_SPI2_RX,
    HBPROBE_SWD_ROUTE_SPI_REQ_ACK,
    HBPROBE_SWD_ROUTE_DEDICATED,
} hbprobe_swd_route_t;

static StaticSemaphore_t s_dap_lock_storage;
static SemaphoreHandle_t s_dap_lock;
static spi_device_handle_t s_swd_spi;
static spi_device_handle_t s_swd_spi_in;
static bool s_swd_spi_bus_initialized;
static bool s_swd_spi2_bus_initialized;
static bool s_swd_spi2_rx_ready;
static bool s_swd_spi2_ack4_ready;
static bool s_swd_spi_enabled;
static hbprobe_swd_io_mode_t s_swd_io_mode = HBPROBE_SWD_IO_GPIO_ONLY;
static uint32_t s_swd_spi_clock_hz;
static uint32_t s_swd_spi_read_clock_hz;
static uint32_t s_swd_spi_actual_khz;
static uint32_t s_swd_spi_read_actual_khz;
static uint32_t s_swd_spi_clock_reg;
static uint32_t s_swd_spi_source_pre_div = 2;
static uint32_t s_swd_spi_source_hs_div = 1;
static uint32_t s_swd_spi_source_mst_div = 2;
static uint32_t s_swd_spi_tx_user_reg;
static uint32_t s_swd_spi_rx_user_reg;
static uint32_t s_swd_spi_ctrl_reg;
static uint32_t s_swd_spi_misc_reg;
static hbprobe_swd_spi_fast_shape_t s_swd_spi_fast_shape;
static hbprobe_swd_route_t s_swd_route = HBPROBE_SWD_ROUTE_GPIO;
static bool s_swd_spi_rx32_prepared;
static uint32_t s_swd_spi_direct_rx_config_bits;
static esp_err_t s_swd_spi_init_err = ESP_OK;
static esp_err_t s_swd_spi_last_err = ESP_OK;
static uint32_t s_swd_spi_sequence_calls;
static uint32_t s_swd_spi_sequence_ok;
static uint32_t s_swd_spi_sequence_fail;
static uint32_t s_swd_spi_sequence_skip;
static uint32_t s_swd_spi_request_calls;
static uint32_t s_swd_spi_write_data_calls;
static uint32_t s_swd_spi_swj_sequence_calls;
static uint32_t s_swd_spi_read_bits_calls;
static uint32_t s_swd_spi_read_bits_ok;
static uint32_t s_swd_spi_read_bits_fail;
static uint32_t s_swd_spi_read_3_calls;
static uint32_t s_swd_spi_read_33_calls;
static uint32_t s_swd_spi_last_read_count;
static uint64_t s_swd_spi_last_read_raw;
static uint64_t s_swd_spi_last_read_value;
static uint32_t s_swd_spi_read_32_calls;
static uint32_t s_swd_spi_write_32_calls;
static uint32_t s_swd_spi_byte_data_fail;
static uint32_t s_swd_spi_last_read_transform;

static bool hbprobe_swd_spi2_prepare_rx32(void);
static bool hbprobe_swd_spi2_prepare_ack4(void);
static inline bool hbprobe_swd_spi_fast_apply_shape(hbprobe_swd_spi_fast_shape_t shape);
void hbprobe_vendor_link_anchor(void);

const char *info_get_unique_id(void)
{
    return s_unique_id;
}

const char *info_get_version(void)
{
    return s_version;
}

void hbprobe_dap_port_setup(void)
{
    const bool dedicated_mode = (s_swd_io_mode == HBPROBE_SWD_IO_DEDICATED);

    if (dedicated_mode) {
        hbprobe_dedicated_io_set_enabled(false);
        hbprobe_dedicated_io_release();
    }

    gpio_reset_pin(PIN_SWCLK_GPIO);
    gpio_reset_pin(PIN_SWDIO_GPIO);
    gpio_reset_pin(PIN_nRESET_GPIO);

    const gpio_config_t swclk_config = {
        .pin_bit_mask = BIT64(PIN_SWCLK_GPIO),
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&swclk_config);
    gpio_set_drive_capability(PIN_SWCLK_GPIO, GPIO_DRIVE_CAP_3);

    const gpio_config_t swdio_config = {
        .pin_bit_mask = BIT64(PIN_SWDIO_GPIO),
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&swdio_config);
    gpio_set_drive_capability(PIN_SWDIO_GPIO, GPIO_DRIVE_CAP_3);

    gpio_set_level(PIN_nRESET_GPIO, 1);
    const gpio_config_t nreset_config = {
        .pin_bit_mask = BIT64(PIN_nRESET_GPIO),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&nreset_config);
    gpio_set_drive_capability(PIN_nRESET_GPIO, GPIO_DRIVE_CAP_1);

    gpio_reset_pin(PIN_SWD_MARKER_GPIO);
    gpio_reset_pin(PIN_SWD_STAGE_GPIO);
    gpio_set_level(PIN_SWD_MARKER_GPIO, 0);
    gpio_set_level(PIN_SWD_STAGE_GPIO, 0);
    const gpio_config_t marker_config = {
        .pin_bit_mask = BIT64(PIN_SWD_MARKER_GPIO) | BIT64(PIN_SWD_STAGE_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&marker_config);
    gpio_set_drive_capability(PIN_SWD_MARKER_GPIO, GPIO_DRIVE_CAP_3);
    gpio_set_drive_capability(PIN_SWD_STAGE_GPIO, GPIO_DRIVE_CAP_3);
    HBPROBE_SWD_MARKER_CLR();
    HBPROBE_SWD_STAGE_CLR();

    gpio_set_level(PIN_SWCLK_GPIO, 1);
    gpio_set_level(PIN_SWDIO_GPIO, 1);
    gpio_set_level(PIN_nRESET_GPIO, 1);
    s_swd_route = HBPROBE_SWD_ROUTE_GPIO;

    if (dedicated_mode && hbprobe_dedicated_io_init() == ESP_OK) {
        hbprobe_dedicated_io_set_enabled(true);
        hbprobe_dedicated_write_mask(HBPROBE_DEDIC_SWCLK_MASK |
                                     HBPROBE_DEDIC_SWDIO_MASK |
                                     HBPROBE_DEDIC_MARKER_MASK |
                                     HBPROBE_DEDIC_STAGE_MASK,
                                     HBPROBE_DEDIC_SWCLK_MASK |
                                     HBPROBE_DEDIC_SWDIO_MASK);
        hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK |
                                        HBPROBE_DEDIC_SWDIO_MASK |
                                        HBPROBE_DEDIC_MARKER_MASK |
                                        HBPROBE_DEDIC_STAGE_MASK);
    }
}

static inline void IRAM_ATTR hbprobe_dap_output_signal(gpio_num_t gpio, uint32_t signal_idx)
{
    GPIO.func_out_sel_cfg[gpio].val = (signal_idx & 0x1FFU) | (1U << 10);
}

static inline void IRAM_ATTR hbprobe_dap_output_signal_periph_oe(gpio_num_t gpio,
                                                                 uint32_t signal_idx)
{
    GPIO.func_out_sel_cfg[gpio].val = signal_idx & 0x1FFU;
}

static inline uint32_t IRAM_ATTR hbprobe_dap_dedicated_out_idx(uint32_t channel)
{
    const int core_id = hbprobe_dedicated_io_core_id();
    const uint32_t base = (core_id == 1) ? CORE_GPIO_OUT_PAD_OUT8_IDX : CORE_GPIO_OUT_PAD_OUT0_IDX;
    return base + channel;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_dedicated(void)
{
    const uint32_t swclk_idx = hbprobe_dap_dedicated_out_idx(HBPROBE_DEDIC_SWCLK_CH);
    const uint32_t swdio_idx = hbprobe_dap_dedicated_out_idx(HBPROBE_DEDIC_SWDIO_CH);
    if (s_swd_route != HBPROBE_SWD_ROUTE_DEDICATED ||
        GPIO.func_out_sel_cfg[PIN_SWCLK_GPIO].out_sel != swclk_idx ||
        GPIO.func_out_sel_cfg[PIN_SWDIO_GPIO].out_sel != swdio_idx) {
        hbprobe_dap_output_signal_periph_oe(PIN_SWCLK_GPIO, swclk_idx);
        hbprobe_dap_output_signal_periph_oe(PIN_SWDIO_GPIO, swdio_idx);
        s_swd_route = HBPROBE_SWD_ROUTE_DEDICATED;
    }
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK);
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_dedicated_input(void)
{
    const uint32_t swclk_idx = hbprobe_dap_dedicated_out_idx(HBPROBE_DEDIC_SWCLK_CH);
    const uint32_t swdio_idx = hbprobe_dap_dedicated_out_idx(HBPROBE_DEDIC_SWDIO_CH);
    if (s_swd_route != HBPROBE_SWD_ROUTE_DEDICATED ||
        GPIO.func_out_sel_cfg[PIN_SWCLK_GPIO].out_sel != swclk_idx ||
        GPIO.func_out_sel_cfg[PIN_SWDIO_GPIO].out_sel != swdio_idx) {
        hbprobe_dap_output_signal_periph_oe(PIN_SWCLK_GPIO, swclk_idx);
        hbprobe_dap_output_signal_periph_oe(PIN_SWDIO_GPIO, swdio_idx);
        s_swd_route = HBPROBE_SWD_ROUTE_DEDICATED;
    }
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK);
    hbprobe_dedicated_output_disable(HBPROBE_DEDIC_SWDIO_MASK);
}

static inline void IRAM_ATTR hbprobe_dap_restore_swd_gpio(uint32_t swdio_level)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_GPIO) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
        hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SIG_GPIO_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_GPIO;
    }
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
    if (swdio_level) {
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else {
        GPIO.out_w1tc.val = PIN_SWDIO_MASK;
    }
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;
}

void IRAM_ATTR hbprobe_swd_gpio_restore(uint32_t swdio_level)
{
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
    hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SIG_GPIO_OUT_IDX);
    s_swd_route = HBPROBE_SWD_ROUTE_GPIO;
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
    if (swdio_level) {
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else {
        GPIO.out_w1tc.val = PIN_SWDIO_MASK;
    }
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;
}

static void hbprobe_swd_spi_state_clear(void)
{
    s_swd_spi_enabled = false;
    s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
    s_swd_spi_direct_rx_config_bits = 0;
    s_swd_spi2_rx_ready = false;
    s_swd_spi2_ack4_ready = false;
    s_swd_spi_clock_hz = 0;
    s_swd_spi_read_clock_hz = 0;
    s_swd_spi_actual_khz = 0;
    s_swd_spi_read_actual_khz = 0;
}

static inline void IRAM_ATTR hbprobe_dap_release_swd_turnaround(void)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_GPIO) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
        hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SIG_GPIO_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_GPIO;
    }
    GPIO.out_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_release_swd_input_clock(void)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_GPIO &&
        s_swd_route != HBPROBE_SWD_ROUTE_GPIO_INPUT) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_GPIO_INPUT;
    }
    GPIO.out_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_prepare_swdio_gpio_output(uint32_t swdio_level)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_GPIO) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
        hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SIG_GPIO_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_GPIO;
    }
    if (swdio_level) {
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else {
        GPIO.out_w1tc.val = PIN_SWDIO_MASK;
    }
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_spi_tx(void)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_SPI_TX) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SPI3_CK_PAD_OUT_IDX);
        hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SPI3_D_PAD_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_SPI_TX;
    }
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_spi_rx(void)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_SPI_RX) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SPI3_CK_PAD_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_SPI_RX;
    }
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_spi_rx_from_dedicated(void)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_SPI_RX) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SPI3_CK_PAD_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_SPI_RX;
    }
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_dedicated_input_from_spi_rx(void)
{
    hbprobe_dap_output_signal_periph_oe(PIN_SWCLK_GPIO,
                                        hbprobe_dap_dedicated_out_idx(HBPROBE_DEDIC_SWCLK_CH));
    s_swd_route = HBPROBE_SWD_ROUTE_DEDICATED;
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK);
    hbprobe_dedicated_output_disable(HBPROBE_DEDIC_SWDIO_MASK);
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_spi2_rx(void)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_SPI2_RX) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SPI2_CK_PAD_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_SPI2_RX;
    }
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_spi_req_ack(void)
{
    if (s_swd_route != HBPROBE_SWD_ROUTE_SPI_REQ_ACK) {
        hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SPI3_CK_PAD_OUT_IDX);
        /*
         * Command+dummy+MISO SIO mode needs the peripheral output-enable
         * signal on SWDIO, otherwise the GPIO matrix keeps SWDIO driven
         * during the ACK input phase.
         */
        hbprobe_dap_output_signal_periph_oe(PIN_SWDIO_GPIO, SPI3_D_PAD_OUT_IDX);
        s_swd_route = HBPROBE_SWD_ROUTE_SPI_REQ_ACK;
    }
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
}

typedef struct {
    uint32_t hs_div;
    uint32_t mst_div;
    uint32_t periph_hz;
    uint32_t actual_hz;
    spi_ll_clock_val_t clock_reg;
} hbprobe_swd_spi_clock_plan_t;

static bool hbprobe_swd_spi_select_clock(uint32_t src_freq,
                                         uint32_t target_freq,
                                         hbprobe_swd_spi_clock_plan_t *plan)
{
    if (src_freq == 0U || target_freq == 0U || plan == NULL) {
        return false;
    }

    bool found = false;
    uint32_t best_error = UINT32_MAX;
    hbprobe_swd_spi_clock_plan_t best = {0};

    for (uint32_t hs_div = 1U; hs_div <= 256U; ++hs_div) {
        const uint32_t hs_hz = src_freq / hs_div;
        if (hs_hz == 0U) {
            break;
        }
        if (hs_hz > HBPROBE_SPI_HS_CLK_FREQ_MAX) {
            continue;
        }

        for (uint32_t mst_div = 1U; mst_div <= 256U; ++mst_div) {
            const uint32_t periph_hz = hs_hz / mst_div;
            if (periph_hz == 0U) {
                break;
            }
            if (periph_hz > HBPROBE_SPI_MST_CLK_FREQ_MAX) {
                continue;
            }

            spi_ll_clock_val_t clock_reg = 0;
            const int actual = spi_ll_master_cal_clock((int)periph_hz,
                                                       (int)target_freq,
                                                       128,
                                                       &clock_reg);
            if (actual <= 0) {
                continue;
            }
            const uint32_t actual_hz = (uint32_t)actual;
            const uint32_t error = (actual_hz > target_freq) ?
                                   (actual_hz - target_freq) :
                                   (target_freq - actual_hz);

            if (!found || error < best_error ||
                (error == best_error && periph_hz > best.periph_hz)) {
                found = true;
                best_error = error;
                best = (hbprobe_swd_spi_clock_plan_t) {
                    .hs_div = hs_div,
                    .mst_div = mst_div,
                    .periph_hz = periph_hz,
                    .actual_hz = actual_hz,
                    .clock_reg = clock_reg,
                };
                if (error == 0U && periph_hz >= target_freq * 2U) {
                    /*
                     * Prefer an exact clock with internal divide-by-2 or better
                     * when available; otherwise keep searching so exact
                     * clk_equ_sysclk candidates can still be found.
                     */
                    break;
                }
            }
        }
    }

    if (!found) {
        return false;
    }
    *plan = best;
    return true;
}

static void hbprobe_swd_spi_apply_source_clock(void)
{
    HP_SYS_CLKRST.peri_clk_ctrl116.reg_gpspi2_clk_src_sel = 4;
    HP_SYS_CLKRST.peri_clk_ctrl116.reg_gpspi2_hs_clk_div_num = s_swd_spi_source_hs_div - 1U;
    HP_SYS_CLKRST.peri_clk_ctrl116.reg_gpspi2_mst_clk_div_num = s_swd_spi_source_mst_div - 1U;
    HP_SYS_CLKRST.peri_clk_ctrl116.reg_gpspi3_clk_src_sel = 4;
    HP_SYS_CLKRST.peri_clk_ctrl117.reg_gpspi3_hs_clk_div_num = s_swd_spi_source_hs_div - 1U;
    HP_SYS_CLKRST.peri_clk_ctrl117.reg_gpspi3_mst_clk_div_num = s_swd_spi_source_mst_div - 1U;
    GPSPI2.clock.val = s_swd_spi_clock_reg;
    GPSPI3.clock.val = s_swd_spi_clock_reg;
}

static void hbprobe_swd_spi_prepare_fast_regs(void)
{
    spi_user_reg_t user = GPSPI3.user;
    spi_ctrl_reg_t ctrl = GPSPI3.ctrl;
    spi_misc_reg_t misc = GPSPI3.misc;

    user.cs_setup = 0;
    user.cs_hold = 0;
    user.usr_command = 0;
    user.usr_addr = 0;
    user.usr_dummy = 0;
    user.usr_mosi_highpart = 0;
    user.usr_miso_highpart = 0;
    user.doutdin = 0;
    user.sio = 1;
    user.fwrite_dual = 0;
    user.fwrite_quad = 0;
    user.ck_out_edge = 0;
    user.usr_miso = 0;
    user.usr_mosi = 1;
    s_swd_spi_tx_user_reg = user.val;

    user.ck_out_edge = 1;
    user.usr_mosi = 0;
    user.usr_miso = 1;
    s_swd_spi_rx_user_reg = user.val;

    ctrl.dummy_out = 0;
    ctrl.faddr_dual = 0;
    ctrl.faddr_quad = 0;
    ctrl.fcmd_dual = 0;
    ctrl.fcmd_quad = 0;
    ctrl.fread_dual = 0;
    ctrl.fread_quad = 0;
    ctrl.d_pol = 1;
    ctrl.q_pol = 1;
    ctrl.wr_bit_order = 1;
    ctrl.rd_bit_order = 0;
    s_swd_spi_ctrl_reg = ctrl.val;

    misc.cs0_dis = 1;
    misc.cs1_dis = 1;
    misc.cs2_dis = 1;
    misc.ck_dis = 0;
    misc.ck_idle_edge = 1;
    misc.cs_keep_active = 0;
    s_swd_spi_misc_reg = misc.val;
}

static esp_err_t hbprobe_swd_spi_init(uint32_t clock_hz)
{
    uint32_t read_clock_hz = clock_hz;
    s_swd_spi_direct_rx_config_bits = 0;
    if (s_swd_spi_in != NULL) {
        ESP_RETURN_ON_ERROR(spi_bus_remove_device(s_swd_spi_in), TAG, "SPI3 input device remove failed");
        s_swd_spi_in = NULL;
    }
    if (s_swd_spi != NULL) {
        ESP_RETURN_ON_ERROR(spi_bus_remove_device(s_swd_spi), TAG, "SPI3 device remove failed");
        s_swd_spi = NULL;
    }
    if (s_swd_spi_bus_initialized) {
        esp_err_t free_err = spi_bus_free(SPI3_HOST);
        if (free_err != ESP_OK && free_err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "SPI3 bus free before reinit failed: %s", esp_err_to_name(free_err));
        }
        s_swd_spi_bus_initialized = false;
        esp_rom_delay_us(10);
    }
    if (s_swd_spi2_bus_initialized) {
        esp_err_t free_err = spi_bus_free(SPI2_HOST);
        if (free_err != ESP_OK && free_err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "SPI2 bus free before reinit failed: %s", esp_err_to_name(free_err));
        }
        s_swd_spi2_bus_initialized = false;
        s_swd_spi2_rx_ready = false;
        s_swd_spi2_ack4_ready = false;
        esp_rom_delay_us(10);
    }

    const spi_bus_config_t bus_cfg = {
        /*
         * Keep SWD pads under DAPLink/dedicated-GPIO control during SPI
         * peripheral init. The hot path switches GPIO matrix routing to
         * SPI3 only for the actual data phase; letting the IDF bus init bind
         * SCLK here can emit a stray SWCLK edge before the next SWD request.
         */
        .mosi_io_num = -1,
        .miso_io_num = -1,
        .sclk_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = 64,
        .flags = SPICOMMON_BUSFLAG_MASTER,
    };
    esp_err_t err = spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_DISABLED);
    if (err == ESP_ERR_INVALID_STATE) {
        spi_bus_free(SPI3_HOST);
        esp_rom_delay_us(10);
        err = spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_DISABLED);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI3 bus init failed: %s", esp_err_to_name(err));
        hbprobe_dap_restore_swd_gpio(1);
        return err;
    }
    s_swd_spi_bus_initialized = true;
    esp_rom_gpio_connect_in_signal(PIN_SWDIO_GPIO, SPI3_D_PAD_IN_IDX, false);

#if HBPROBE_SWD_SPI_DUAL_PERIPH_RX32
    err = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_DISABLED);
    if (err == ESP_ERR_INVALID_STATE) {
        spi_bus_free(SPI2_HOST);
        esp_rom_delay_us(10);
        err = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_DISABLED);
    }
    if (err == ESP_OK) {
        s_swd_spi2_bus_initialized = true;
        esp_rom_gpio_connect_in_signal(PIN_SWDIO_GPIO, SPI2_D_PAD_IN_IDX, false);
    } else {
        s_swd_spi2_bus_initialized = false;
        s_swd_spi2_rx_ready = false;
        s_swd_spi2_ack4_ready = false;
        ESP_LOGW(TAG, "SPI2 fixed RX bus init failed, falling back to SPI3 RX update path: %s",
                 esp_err_to_name(err));
    }
#endif

    /*
     * Upstream DAPLink SW_WRITE_BIT presents SWDIO, then clocks low->high.
     * SPI mode 3 keeps SWDIO stable for the target's rising-edge sample point
     * and is the proven-good request/write mode on the H750 target.
     */
    const spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = (int)clock_hz,
        .mode = 3,
        .spics_io_num = -1,
        .queue_size = 1,
        .flags = SPI_DEVICE_TXBIT_LSBFIRST | SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_3WIRE,
    };
    err = spi_bus_add_device(SPI3_HOST, &dev_cfg, &s_swd_spi);
    if (err != ESP_OK) {
        s_swd_spi_init_err = err;
        ESP_LOGE(TAG, "SPI3 SWD device add failed: %s", esp_err_to_name(err));
        hbprobe_dap_restore_swd_gpio(1);
        return err;
    }

    const spi_device_interface_config_t read_dev_cfg = {
        .clock_speed_hz = (int)read_clock_hz,
        /*
         * Upstream DAPLink SW_READ_BIT clears SWCLK, waits, samples SWDIO, then
         * sets SWCLK. With idle-high SWCLK, GP-SPI RX must sample on the
         * falling-edge/low-phase side, i.e. CPOL=1/CPHA=0 (SPI mode 2).
         */
        .mode = 2,
        .spics_io_num = -1,
        .queue_size = 1,
        .flags = SPI_DEVICE_TXBIT_LSBFIRST | SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_3WIRE,
    };
    err = spi_bus_add_device(SPI3_HOST, &read_dev_cfg, &s_swd_spi_in);
    if (err != ESP_OK) {
        s_swd_spi_init_err = err;
        ESP_LOGE(TAG, "SPI3 SWD input device add failed: %s", esp_err_to_name(err));
        spi_bus_remove_device(s_swd_spi);
        s_swd_spi = NULL;
        hbprobe_dap_restore_swd_gpio(1);
        return err;
    }
    s_swd_spi_clock_hz = clock_hz;
    s_swd_spi_read_clock_hz = read_clock_hz;
    int actual_khz = 0;
    err = spi_device_get_actual_freq(s_swd_spi, &actual_khz);
    s_swd_spi_actual_khz = (err == ESP_OK && actual_khz > 0) ? (uint32_t)actual_khz : 0U;
    actual_khz = 0;
    esp_err_t read_err = spi_device_get_actual_freq(s_swd_spi_in, &actual_khz);
    s_swd_spi_read_actual_khz = (read_err == ESP_OK && actual_khz > 0) ? (uint32_t)actual_khz : 0U;
    uint32_t source_hz = 0;
    esp_err_t clk_err = esp_clk_tree_src_get_freq_hz(SPI_CLK_SRC_DEFAULT,
                                                     ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED,
                                                     &source_hz);
    if (clk_err == ESP_OK && source_hz != 0U) {
        hbprobe_swd_spi_clock_plan_t plan = {0};
        if (hbprobe_swd_spi_select_clock(source_hz, clock_hz, &plan)) {
            s_swd_spi_source_hs_div = plan.hs_div;
            s_swd_spi_source_mst_div = plan.mst_div;
            s_swd_spi_source_pre_div = plan.hs_div * plan.mst_div;
            s_swd_spi_clock_reg = plan.clock_reg;
            s_swd_spi_actual_khz = plan.actual_hz / 1000U;
            s_swd_spi_read_actual_khz = plan.actual_hz / 1000U;
        } else {
            s_swd_spi_source_hs_div = 1U;
            s_swd_spi_source_mst_div = 2U;
            s_swd_spi_source_pre_div = 2U;
            s_swd_spi_clock_reg = GPSPI3.clock.val;
        }
        hbprobe_swd_spi_apply_source_clock();
    } else {
        s_swd_spi_clock_reg = GPSPI3.clock.val;
        s_swd_spi_source_pre_div = 2U;
        s_swd_spi_source_hs_div = 1U;
        s_swd_spi_source_mst_div = 2U;
    }
    hbprobe_swd_spi_prepare_fast_regs();
    (void)hbprobe_swd_spi2_prepare_rx32();
    (void)hbprobe_swd_spi2_prepare_ack4();
    s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
    s_swd_spi_init_err = err;
    hbprobe_dap_restore_swd_gpio(1);
    ESP_LOGI(TAG, "SWD SPI3 sequence accelerator ready at out=%" PRIu32 " Hz/%" PRIu32 " kHz in=%" PRIu32 " Hz/%" PRIu32 " kHz hs=%" PRIu32 " mst=%" PRIu32 " prediv=%" PRIu32 " clkreg=0x%08" PRIx32,
             clock_hz, s_swd_spi_actual_khz, read_clock_hz, s_swd_spi_read_actual_khz,
             s_swd_spi_source_hs_div, s_swd_spi_source_mst_div,
             s_swd_spi_source_pre_div, s_swd_spi_clock_reg);
    return err;
}

void hbprobe_swd_io_mode_set(hbprobe_swd_io_mode_t mode, uint32_t clock_khz)
{
    if (mode > HBPROBE_SWD_IO_SPI_REQACK_SPLIT) {
        mode = HBPROBE_DEFAULT_SWD_IO_MODE;
    }

    const bool wants_dedicated = (mode == HBPROBE_SWD_IO_DEDICATED) ||
                                 (mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA32) ||
                                 (mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA33) ||
                                 (mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA34);
    hbprobe_dedicated_io_set_enabled(false);
    if (!wants_dedicated) {
        hbprobe_dedicated_io_release();
    }

    if (mode == HBPROBE_SWD_IO_DEDICATED) {
        hbprobe_swd_spi_state_clear();
        hbprobe_dap_restore_swd_gpio(1);
        esp_err_t dedic_err = hbprobe_dedicated_io_init();
        if (dedic_err != ESP_OK && hbprobe_dedicated_io_core_id() >= 0) {
            hbprobe_dedicated_io_release();
            dedic_err = hbprobe_dedicated_io_init();
        }
        if (dedic_err == ESP_OK) {
            hbprobe_dedicated_io_set_enabled(true);
            s_swd_io_mode = HBPROBE_SWD_IO_DEDICATED;
        } else {
            s_swd_io_mode = HBPROBE_SWD_IO_GPIO_ONLY;
        }
    } else if (mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA32 ||
               mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA33 ||
               mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA34) {
        if (clock_khz == 0) {
            clock_khz = 1000;
        }
        if (clock_khz > 80000) {
            clock_khz = 80000;
        }
        if (clock_khz < 100) {
            clock_khz = 100;
        }

        esp_err_t dedic_err = hbprobe_dedicated_io_init();
        if (dedic_err != ESP_OK && hbprobe_dedicated_io_core_id() >= 0) {
            hbprobe_dedicated_io_release();
            dedic_err = hbprobe_dedicated_io_init();
        }
        esp_err_t spi_err = hbprobe_swd_spi_init(clock_khz * 1000U);
        if (dedic_err == ESP_OK && spi_err == ESP_OK) {
            s_swd_spi_enabled = true;
            s_swd_io_mode = mode;
            hbprobe_dedicated_io_set_enabled(true);
            hbprobe_dedicated_write_mask(HBPROBE_DEDIC_SWCLK_MASK |
                                         HBPROBE_DEDIC_SWDIO_MASK |
                                         HBPROBE_DEDIC_MARKER_MASK |
                                         HBPROBE_DEDIC_STAGE_MASK,
                                         HBPROBE_DEDIC_SWCLK_MASK |
                                         HBPROBE_DEDIC_SWDIO_MASK);
            hbprobe_dap_connect_swd_dedicated();
        } else {
            hbprobe_swd_spi_state_clear();
            hbprobe_dedicated_io_set_enabled(false);
            s_swd_io_mode = HBPROBE_SWD_IO_GPIO_ONLY;
            hbprobe_dap_restore_swd_gpio(1);
        }
    } else if (mode != HBPROBE_SWD_IO_GPIO_ONLY) {
        if (clock_khz == 0) {
            clock_khz = 1000;
        }
        if (clock_khz > 80000) {
            clock_khz = 80000;
        }
        if (clock_khz < 100) {
            clock_khz = 100;
        }
        if (hbprobe_swd_spi_init(clock_khz * 1000U) == ESP_OK) {
            s_swd_spi_enabled = true;
            s_swd_io_mode = mode;
        } else {
            s_swd_spi_enabled = false;
            s_swd_io_mode = HBPROBE_SWD_IO_GPIO_ONLY;
        }
    } else {
        hbprobe_swd_spi_state_clear();
        s_swd_io_mode = HBPROBE_SWD_IO_GPIO_ONLY;
        hbprobe_dap_restore_swd_gpio(1);
    }
    ESP_LOGI(TAG, "SWD I/O mode=%u requested=%" PRIu32 " Hz actual=%" PRIu32 " kHz read_actual=%" PRIu32 " kHz spi_err=%s dedicated=%u dedicated_err=%s",
             (unsigned)s_swd_io_mode,
             s_swd_spi_clock_hz, s_swd_spi_actual_khz, s_swd_spi_read_actual_khz,
             esp_err_to_name(s_swd_spi_init_err),
             hbprobe_dedicated_io_enabled() ? 1U : 0U,
             esp_err_to_name(hbprobe_dedicated_io_init_error()));
}

void hbprobe_swd_spi_accel_set(bool enabled, uint32_t clock_khz)
{
    hbprobe_swd_io_mode_set(enabled ? HBPROBE_SWD_IO_SPI_SPLIT : HBPROBE_DEFAULT_SWD_IO_MODE,
                            clock_khz);
}

void hbprobe_swd_io_clock_update(uint32_t clock_hz)
{
    hbprobe_swd_io_mode_t mode = s_swd_io_mode;
    if (mode == HBPROBE_SWD_IO_GPIO_ONLY || mode == HBPROBE_SWD_IO_DEDICATED || clock_hz == 0) {
        return;
    }

    uint32_t clock_khz = clock_hz / 1000U;
    if ((clock_hz % 1000U) >= 500U) {
        clock_khz++;
    }
    if (clock_khz == 0) {
        clock_khz = 1;
    }

    uint32_t target_hz = clock_khz * 1000U;
    if (target_hz == s_swd_spi_clock_hz && s_swd_spi_enabled) {
        return;
    }

    hbprobe_swd_io_mode_set(mode, clock_khz);
}

hbprobe_swd_io_mode_t hbprobe_swd_io_mode_get(void)
{
    return s_swd_io_mode;
}

void hbprobe_swd_spi_get_status(hbprobe_swd_spi_status_t *status)
{
    if (status == NULL) {
        return;
    }
    *status = (hbprobe_swd_spi_status_t) {
        .magic = 0x53575049U,
        .enabled = s_swd_spi_enabled ? 1U : 0U,
        .requested_hz = s_swd_spi_clock_hz,
        .actual_khz = s_swd_spi_actual_khz,
        .init_err = (int32_t)s_swd_spi_init_err,
        .last_err = (int32_t)s_swd_spi_last_err,
        .sequence_calls = s_swd_spi_sequence_calls,
        .sequence_ok = s_swd_spi_sequence_ok,
        .sequence_fail = s_swd_spi_sequence_fail,
        .sequence_skip = s_swd_spi_sequence_skip,
        .request_calls = s_swd_spi_request_calls,
        .write_data_calls = s_swd_spi_write_data_calls,
        .swj_sequence_calls = s_swd_spi_swj_sequence_calls,
        .swclk_out_sel = GPIO.func_out_sel_cfg[PIN_SWCLK_GPIO].out_sel,
        .swdio_out_sel = GPIO.func_out_sel_cfg[PIN_SWDIO_GPIO].out_sel,
        .read_bits_calls = s_swd_spi_read_bits_calls,
        .read_bits_ok = s_swd_spi_read_bits_ok,
        .read_bits_fail = s_swd_spi_read_bits_fail,
        .read_3_calls = s_swd_spi_read_3_calls,
        .read_33_calls = s_swd_spi_read_33_calls,
        .last_read_count = s_swd_spi_last_read_count,
        .last_read_raw_lo = (uint32_t)s_swd_spi_last_read_raw,
        .last_read_raw_hi = (uint32_t)(s_swd_spi_last_read_raw >> 32),
        .last_read_value_lo = (uint32_t)s_swd_spi_last_read_value,
        .last_read_value_hi = (uint32_t)(s_swd_spi_last_read_value >> 32),
        .read_actual_khz = s_swd_spi_read_actual_khz,
        .io_mode = (uint32_t)s_swd_io_mode,
        .read_32_calls = s_swd_spi_read_32_calls,
        .write_32_calls = s_swd_spi_write_32_calls,
        .byte_data_fail = s_swd_spi_byte_data_fail,
        .last_read_transform = s_swd_spi_last_read_transform,
        .dedicated_enabled = hbprobe_dedicated_io_enabled() ? 1U : 0U,
        .dedicated_out_mask = hbprobe_dedicated_io_out_mask(),
        .dedicated_in_mask = hbprobe_dedicated_io_in_mask(),
        .dedicated_init_err = (int32_t)hbprobe_dedicated_io_init_error(),
        .source_hs_div = s_swd_spi_source_hs_div,
        .source_mst_div = s_swd_spi_source_mst_div,
        .source_pre_div = s_swd_spi_source_pre_div,
        .clock_reg = s_swd_spi_clock_reg,
    };
}

static inline bool IRAM_ATTR hbprobe_swd_spi_apply_config(void)
{
    GPSPI3.cmd.update = 1;
    uint32_t guard = 1000000U;
    while ((GPSPI3.cmd.update != 0U) && (guard-- != 0U)) {
        __asm__ __volatile__("nop");
    }
    return GPSPI3.cmd.update == 0U;
}

static inline bool IRAM_ATTR hbprobe_swd_spi_wait_idle(void)
{
    uint32_t guard = 1000000U;
    while ((GPSPI3.cmd.usr != 0U) && (guard-- != 0U)) {
        __asm__ __volatile__("nop");
    }
    return GPSPI3.cmd.usr == 0U;
}

static inline bool IRAM_ATTR hbprobe_swd_spi2_apply_config(void)
{
    GPSPI2.cmd.update = 1;
    uint32_t guard = 1000000U;
    while ((GPSPI2.cmd.update != 0U) && (guard-- != 0U)) {
        __asm__ __volatile__("nop");
    }
    return GPSPI2.cmd.update == 0U;
}

static inline bool IRAM_ATTR hbprobe_swd_spi2_wait_idle(void)
{
    uint32_t guard = 1000000U;
    while ((GPSPI2.cmd.usr != 0U) && (guard-- != 0U)) {
        __asm__ __volatile__("nop");
    }
    return GPSPI2.cmd.usr == 0U;
}

static bool hbprobe_swd_spi2_prepare_rx32(void)
{
#if HBPROBE_SWD_SPI_DUAL_PERIPH_RX32
    if (!s_swd_spi2_bus_initialized) {
        s_swd_spi2_rx_ready = false;
        return false;
    }
    GPSPI2.user.val = s_swd_spi_rx_user_reg;
    GPSPI2.ctrl.val = s_swd_spi_ctrl_reg;
    GPSPI2.misc.val = s_swd_spi_misc_reg;
    GPSPI2.ms_dlen.ms_data_bitlen = 31U;
    GPSPI2.dma_conf.val &= ~((1U << 27) | (1U << 28));
    GPSPI2.data_buf[0].buf = 0U;
    GPSPI2.data_buf[1].buf = 0U;
    GPSPI2.dma_int_clr.val = 0xFFFFFFFFU;
    s_swd_spi2_rx_ready = hbprobe_swd_spi2_apply_config();
    return s_swd_spi2_rx_ready;
#else
    s_swd_spi2_rx_ready = false;
    return false;
#endif
}

static bool hbprobe_swd_spi2_prepare_ack4(void)
{
#if HBPROBE_SWD_SPI_ACK4_ON_SPI2
    if (!s_swd_spi2_bus_initialized) {
        s_swd_spi2_ack4_ready = false;
        return false;
    }
    GPSPI2.user.val = s_swd_spi_rx_user_reg;
    GPSPI2.ctrl.val = s_swd_spi_ctrl_reg;
    GPSPI2.misc.val = s_swd_spi_misc_reg;
    GPSPI2.ms_dlen.ms_data_bitlen = 3U;
    GPSPI2.dma_conf.val &= ~((1U << 27) | (1U << 28));
    GPSPI2.data_buf[0].buf = 0U;
    GPSPI2.data_buf[1].buf = 0U;
    GPSPI2.dma_int_clr.val = 0xFFFFFFFFU;
    s_swd_spi2_ack4_ready = hbprobe_swd_spi2_apply_config();
    if (s_swd_spi2_ack4_ready) {
        s_swd_spi2_rx_ready = false;
    }
    return s_swd_spi2_ack4_ready;
#else
    s_swd_spi2_ack4_ready = false;
    return false;
#endif
}

static inline void IRAM_ATTR hbprobe_swd_spi_config_tx(uint32_t bit_count)
{
    s_swd_spi_rx32_prepared = false;
    s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
    s_swd_spi_direct_rx_config_bits = 0;
    GPSPI3.user.val = s_swd_spi_tx_user_reg;
    GPSPI3.ctrl.val = s_swd_spi_ctrl_reg;
    GPSPI3.misc.val = s_swd_spi_misc_reg;
    GPSPI3.ms_dlen.ms_data_bitlen = bit_count - 1U;
}

static inline void IRAM_ATTR hbprobe_swd_spi_config_rx(uint32_t bit_count)
{
    s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
    s_swd_spi_direct_rx_config_bits = 0;
    GPSPI3.user.val = s_swd_spi_rx_user_reg;
    GPSPI3.ctrl.val = s_swd_spi_ctrl_reg;
    GPSPI3.misc.val = s_swd_spi_misc_reg;
    GPSPI3.ms_dlen.ms_data_bitlen = bit_count - 1U;
}

static inline uint32_t IRAM_ATTR hbprobe_swd_spi_word_bit(uint32_t bit_count,
                                                          const uint32_t *words)
{
    const uint32_t bit = bit_count - 1U;
    return (words[bit >> 5] >> (bit & 31U)) & 1U;
}

static inline bool IRAM_ATTR hbprobe_swd_spi_direct_tx_words(uint32_t bit_count,
                                                             const uint32_t *words,
                                                             uint32_t word_count,
                                                             bool release_for_turnaround)
{
    s_swd_spi_sequence_calls++;
    if (!s_swd_spi_enabled || s_swd_spi == NULL || words == NULL ||
        bit_count == 0U || bit_count > 512U || word_count == 0U || word_count > 16U) {
        s_swd_spi_sequence_skip++;
        s_swd_spi_last_err = ESP_ERR_INVALID_ARG;
        return false;
    }

    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_sequence_fail++;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    hbprobe_dap_connect_swd_spi_tx();
    hbprobe_swd_spi_config_tx(bit_count);
    GPSPI3.dma_conf.val &= ~((1U << 27) | (1U << 28));
    for (uint32_t i = 0; i < word_count; i++) {
        GPSPI3.data_buf[i].buf = words[i];
    }
    GPSPI3.dma_int_clr.val = 0xFFFFFFFFU;
    if (!hbprobe_swd_spi_apply_config()) {
        hbprobe_dap_restore_swd_gpio(hbprobe_swd_spi_word_bit(bit_count, words));
        s_swd_spi_sequence_fail++;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    GPSPI3.cmd.usr = 1;
    if (!hbprobe_swd_spi_wait_idle()) {
        hbprobe_dap_restore_swd_gpio(hbprobe_swd_spi_word_bit(bit_count, words));
        s_swd_spi_sequence_fail++;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    if (release_for_turnaround) {
        hbprobe_dap_release_swd_turnaround();
    } else {
        hbprobe_dap_restore_swd_gpio(hbprobe_swd_spi_word_bit(bit_count, words));
    }
    s_swd_spi_sequence_ok++;
    s_swd_spi_last_err = ESP_OK;
    return true;
}

static inline bool IRAM_ATTR hbprobe_swd_spi_direct_tx(uint32_t bit_count,
                                                       uint32_t word0,
                                                       uint32_t word1)
{
    const uint32_t words[2] = {word0, word1};
    const uint32_t word_count = (bit_count + 31U) >> 5;
    return hbprobe_swd_spi_direct_tx_words(bit_count, words, word_count, false);
}

static inline bool IRAM_ATTR hbprobe_swd_spi_direct_rx(uint32_t bit_count,
                                                       uint32_t *word0,
                                                       uint32_t *word1)
{
    if (!s_swd_spi_enabled || s_swd_spi_in == NULL || word0 == NULL ||
        bit_count == 0U || bit_count > 64U) {
        s_swd_spi_last_err = ESP_ERR_INVALID_ARG;
        return false;
    }

    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    hbprobe_dap_connect_swd_spi_rx();
    s_swd_spi_rx32_prepared = false;
    hbprobe_swd_spi_config_rx(bit_count);
    GPSPI3.dma_conf.val &= ~((1U << 27) | (1U << 28));
    GPSPI3.data_buf[0].buf = 0;
    GPSPI3.data_buf[1].buf = 0;
    GPSPI3.dma_int_clr.val = 0xFFFFFFFFU;
    if (!hbprobe_swd_spi_apply_config()) {
        hbprobe_dap_restore_swd_gpio(1U);
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    GPSPI3.cmd.usr = 1;
    if (!hbprobe_swd_spi_wait_idle()) {
        hbprobe_dap_restore_swd_gpio(1U);
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    *word0 = GPSPI3.data_buf[0].buf;
    if (word1 != NULL) {
        *word1 = GPSPI3.data_buf[1].buf;
    }
    /*
     * Keep SWDIO as input for the following parity bit. SWDIO was already
     * restored to GPIO by the request phase; touching it here only lengthens
     * the RDATA32 -> parity gap.
     */
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
    s_swd_route = HBPROBE_SWD_ROUTE_GPIO_INPUT;
    s_swd_spi_last_err = ESP_OK;
    return true;
}

static bool IRAM_ATTR hbprobe_swd_spi_sequence_out_common(uint32_t count, const uint8_t *data)
{
    if (data == NULL || count == 0U || count > 512U) {
        s_swd_spi_sequence_calls++;
        s_swd_spi_sequence_skip++;
        s_swd_spi_last_err = ESP_ERR_INVALID_ARG;
        return false;
    }

    uint32_t words[16] = {0};
    const uint32_t bytes = (count + 7U) / 8U;
    for (uint32_t i = 0; i < bytes; i++) {
        words[i >> 2] |= (uint32_t)data[i] << (8U * (i & 3U));
    }
    return hbprobe_swd_spi_direct_tx_words(count, words, (count + 31U) >> 5, false);
}

bool IRAM_ATTR hbprobe_swd_spi_sequence_out(uint32_t count, const uint8_t *data)
{
    return hbprobe_swd_spi_sequence_out_common(count, data);
}

bool IRAM_ATTR hbprobe_swd_spi_request_out(uint32_t request)
{
    s_swd_spi_request_calls++;
    uint8_t parity = (uint8_t)((request ^ (request >> 1) ^ (request >> 2) ^ (request >> 3)) & 1U);
    uint8_t packet = (uint8_t)(0x81U | ((request & 0x0FU) << 1) | ((uint32_t)parity << 5));
    const uint32_t word = packet;
    const bool ok = hbprobe_swd_spi_direct_tx_words(8U, &word, 1U, true);
    if (ok) {
        HBPROBE_SWD_MARKER_SET();
    }
    return ok;
}

bool IRAM_ATTR hbprobe_swd_spi_write_data_out(uint32_t data)
{
    s_swd_spi_write_data_calls++;
    return hbprobe_swd_spi_direct_tx(33U, data, __builtin_parity(data) & 1U);
}

bool IRAM_ATTR hbprobe_swd_spi_data32_out(uint32_t data)
{
    s_swd_spi_write_data_calls++;
    s_swd_spi_write_32_calls++;
    return hbprobe_swd_spi_direct_tx(32U, data, 0U);
}

static uint64_t IRAM_ATTR hbprobe_swd_spi_unpack_rx_bits(const uint8_t *rx, uint32_t count)
{
    uint64_t value = 0;
    for (uint32_t i = 0; i < count; i++) {
        if ((rx[i / 8U] & (uint8_t)(0x80U >> (i & 7U))) != 0U) {
            value |= 1ULL << i;
        }
    }
    return value;
}

static inline uint32_t IRAM_ATTR hbprobe_swd_reverse_bits_each_byte_fast(uint32_t x)
{
    x = ((x & 0xF0F0F0F0U) >> 4) | ((x & 0x0F0F0F0FU) << 4);
    x = ((x & 0xCCCCCCCCU) >> 2) | ((x & 0x33333333U) << 2);
    x = ((x & 0xAAAAAAAAU) >> 1) | ((x & 0x55555555U) << 1);
    return x;
}

static inline uint64_t IRAM_ATTR hbprobe_swd_spi_unpack_rx_32_34_fast(uint32_t raw0,
                                                                      uint32_t raw1,
                                                                      uint32_t count)
{
    uint64_t value = hbprobe_swd_reverse_bits_each_byte_fast(raw0);
    if (count > 32U) {
        const uint32_t extra_count = count - 32U;
        const uint32_t extra_mask = (1U << extra_count) - 1U;
        const uint32_t extra = hbprobe_swd_reverse_bits_each_byte_fast(raw1) & extra_mask;
        value |= (uint64_t)extra << 32;
    }
    return value;
}

static bool IRAM_ATTR hbprobe_swd_spi_read_raw_bits(uint32_t count, uint64_t *bits)
{
    if (!s_swd_spi_enabled || s_swd_spi_in == NULL || bits == NULL || count == 0U || count > 64U) {
        return false;
    }

    uint32_t rx_words[2] = {0};
    if (!hbprobe_swd_spi_direct_rx(count, &rx_words[0], &rx_words[1])) {
        return false;
    }

    s_swd_spi_last_read_count = count;
    s_swd_spi_last_read_raw = ((uint64_t)rx_words[1] << 32) | rx_words[0];
    *bits = hbprobe_swd_spi_unpack_rx_bits((const uint8_t *)rx_words, count);
    return true;
}

bool IRAM_ATTR hbprobe_swd_spi_bits_in(uint32_t count, uint64_t *bits)
{
    s_swd_spi_read_bits_calls++;
    if (count == 3U) {
        s_swd_spi_read_3_calls++;
    } else if (count == 33U) {
        s_swd_spi_read_33_calls++;
    }
    if (!s_swd_spi_enabled || s_swd_spi_in == NULL || bits == NULL || count == 0U || count > 64U) {
        s_swd_spi_read_bits_fail++;
        return false;
    }

    uint64_t value = 0;
    if (!hbprobe_swd_spi_read_raw_bits(count, &value)) {
        s_swd_spi_read_bits_fail++;
        return false;
    }

    s_swd_spi_last_read_value = value;
    *bits = value;
    s_swd_spi_read_bits_ok++;
    return true;
}

bool IRAM_ATTR hbprobe_swd_spi_prepare_data_in_bits(uint32_t bit_count)
{
    if (!s_swd_spi_enabled || s_swd_spi_in == NULL || bit_count < 32U || bit_count > 34U) {
        s_swd_spi_rx32_prepared = false;
        s_swd_spi_last_err = ESP_ERR_INVALID_ARG;
        return false;
    }
    if (s_swd_spi_direct_rx_config_bits == bit_count &&
        s_swd_route == HBPROBE_SWD_ROUTE_DEDICATED) {
        s_swd_spi_rx32_prepared = true;
        s_swd_spi_last_err = ESP_OK;
        return true;
    }
    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_rx32_prepared = false;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    if (s_swd_spi_direct_rx_config_bits != bit_count) {
        hbprobe_swd_spi_config_rx(bit_count);
        GPSPI3.dma_int_clr.val = 0xFFFFFFFFU;
        GPSPI3.dma_conf.val &= ~((1U << 27) | (1U << 28));
        if (!hbprobe_swd_spi_apply_config()) {
            s_swd_spi_direct_rx_config_bits = 0;
            s_swd_spi_rx32_prepared = false;
            s_swd_spi_last_err = ESP_ERR_TIMEOUT;
            return false;
        }
        s_swd_spi_direct_rx_config_bits = bit_count;
    }

    s_swd_spi_rx32_prepared = true;
    s_swd_spi_last_err = ESP_OK;
    if (s_swd_route != HBPROBE_SWD_ROUTE_DEDICATED) {
        hbprobe_dap_connect_swd_dedicated();
    }
    return true;
}

bool IRAM_ATTR hbprobe_swd_spi_data32_in(uint32_t *data)
{
    s_swd_spi_read_bits_calls++;
    s_swd_spi_read_32_calls++;
    if (data == NULL) {
        s_swd_spi_byte_data_fail++;
        return false;
    }

    uint64_t raw = 0;
    if (!hbprobe_swd_spi_read_raw_bits(32U, &raw)) {
        s_swd_spi_read_bits_fail++;
        s_swd_spi_byte_data_fail++;
        return false;
    }

    const uint32_t value = (uint32_t)raw;
    *data = value;
    s_swd_spi_last_read_value = value;
    s_swd_spi_last_read_transform = 0U;
    s_swd_spi_read_bits_ok++;
    return true;
}

bool IRAM_ATTR hbprobe_swd_spi_data32_in_parity(uint32_t *data, uint32_t *parity_bit)
{
    s_swd_spi_read_bits_calls++;
    s_swd_spi_read_32_calls++;
    if (data == NULL || parity_bit == NULL) {
        s_swd_spi_byte_data_fail++;
        return false;
    }
    if (!s_swd_spi_enabled || s_swd_spi_in == NULL) {
        s_swd_spi_read_bits_fail++;
        s_swd_spi_byte_data_fail++;
        s_swd_spi_last_err = ESP_ERR_INVALID_STATE;
        return false;
    }
    if (!s_swd_spi_rx32_prepared && !hbprobe_swd_spi_prepare_data32_in()) {
        s_swd_spi_read_bits_fail++;
        s_swd_spi_byte_data_fail++;
        return false;
    }

    hbprobe_dap_connect_swd_spi_rx();
    s_swd_spi_rx32_prepared = false;
    HBPROBE_SWD_MARKER_CLR();
    GPSPI3.cmd.usr = 1;
    if (!hbprobe_swd_spi_wait_idle()) {
        hbprobe_dap_restore_swd_gpio(1U);
        s_swd_spi_read_bits_fail++;
        s_swd_spi_byte_data_fail++;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    const uint32_t rx_word = GPSPI3.data_buf[0].buf;
    s_swd_spi_last_read_count = 32U;
    s_swd_spi_last_read_raw = rx_word;

    HBPROBE_SWD_MARKER_SET();
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
    HBPROBE_SWD_MARKER_CLR();
    GPIO.out_w1tc.val = PIN_SWCLK_MASK;
    const uint32_t parity = (GPIO.in.val & PIN_SWDIO_MASK) ? 1U : 0U;
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;

    const uint32_t value = (uint32_t)hbprobe_swd_spi_unpack_rx_bits((const uint8_t *)&rx_word, 32U);
    *data = value;
    *parity_bit = parity;
    s_swd_spi_last_read_value = value;
    s_swd_spi_last_read_transform = 0U;
    s_swd_spi_read_bits_ok++;
    s_swd_spi_last_err = ESP_OK;
    return true;
}

bool IRAM_ATTR hbprobe_swd_spi_prepare_data32_in(void)
{
    return hbprobe_swd_spi_prepare_data_in_bits(32U);
}

bool IRAM_ATTR hbprobe_swd_spi_bits_in_dedicated(uint32_t bit_count, uint64_t *bits)
{
    s_swd_spi_read_bits_calls++;
    if (bit_count == 32U) {
        s_swd_spi_read_32_calls++;
    }
    if (bits == NULL || bit_count < 32U || bit_count > 34U) {
        s_swd_spi_byte_data_fail++;
        s_swd_spi_last_err = ESP_ERR_INVALID_ARG;
        return false;
    }
    if (!s_swd_spi_enabled || s_swd_spi_in == NULL || !hbprobe_dedicated_io_enabled()) {
        s_swd_spi_read_bits_fail++;
        s_swd_spi_byte_data_fail++;
        s_swd_spi_last_err = ESP_ERR_INVALID_STATE;
        return false;
    }
    if (!s_swd_spi_rx32_prepared && !hbprobe_swd_spi_prepare_data_in_bits(bit_count)) {
        s_swd_spi_read_bits_fail++;
        s_swd_spi_byte_data_fail++;
        return false;
    }

    HBPROBE_SWD_MARKER_SET();
    hbprobe_dap_connect_swd_spi_rx_from_dedicated();
    s_swd_spi_rx32_prepared = false;
    GPSPI3.cmd.usr = 1;
    HBPROBE_SWD_MARKER_CLR();

    HBPROBE_SWD_MARKER_SET();
    const bool idle_ok = hbprobe_swd_spi_wait_idle();
    HBPROBE_SWD_MARKER_CLR();
    if (!idle_ok) {
        hbprobe_dap_connect_swd_dedicated_input_from_spi_rx();
        s_swd_spi_read_bits_fail++;
        s_swd_spi_byte_data_fail++;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    HBPROBE_SWD_MARKER_SET();
    const uint32_t rx_words[2] = {
        GPSPI3.data_buf[0].buf,
        GPSPI3.data_buf[1].buf,
    };
    hbprobe_dap_connect_swd_dedicated_input_from_spi_rx();
    HBPROBE_SWD_MARKER_CLR();

    HBPROBE_SWD_MARKER_SET();
    const uint64_t value = hbprobe_swd_spi_unpack_rx_32_34_fast(rx_words[0], rx_words[1], bit_count);
    *bits = value;
    s_swd_spi_last_read_count = bit_count;
    s_swd_spi_last_read_raw = ((uint64_t)rx_words[1] << 32) | rx_words[0];
    s_swd_spi_last_read_value = value;
    s_swd_spi_last_read_transform = 3U;
    s_swd_spi_read_bits_ok++;
    s_swd_spi_last_err = ESP_OK;
    HBPROBE_SWD_MARKER_CLR();
    return true;
}

static inline uint32_t IRAM_ATTR hbprobe_swd_reverse_bits_each_byte(uint32_t x)
{
    x = ((x & 0xF0F0F0F0U) >> 4) | ((x & 0x0F0F0F0FU) << 4);
    x = ((x & 0xCCCCCCCCU) >> 2) | ((x & 0x33333333U) << 2);
    x = ((x & 0xAAAAAAAAU) >> 1) | ((x & 0x55555555U) << 1);
    return x;
}

static inline uint32_t IRAM_ATTR hbprobe_swd_parity32(uint32_t x)
{
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    return (0x6996U >> (x & 0x0FU)) & 1U;
}

static inline uint8_t IRAM_ATTR hbprobe_swd_request_packet(uint32_t request)
{
    const uint32_t p = (request ^ (request >> 1) ^ (request >> 2) ^ (request >> 3)) & 1U;
    return (uint8_t)(0x81U | ((request & 0x0FU) << 1) | (p << 5));
}

static inline void IRAM_ATTR hbprobe_swd_gpio_clock_cycle(void)
{
    *(volatile uint32_t *)GPIO_OUT_W1TC_REG = PIN_SWCLK_MASK;
    *(volatile uint32_t *)GPIO_OUT_W1TS_REG = PIN_SWCLK_MASK;
}

static inline uint32_t IRAM_ATTR hbprobe_swd_gpio_read_bit(void)
{
    *(volatile uint32_t *)GPIO_OUT_W1TC_REG = PIN_SWCLK_MASK;
    const uint32_t bit = (*(volatile uint32_t *)GPIO_IN_REG & PIN_SWDIO_MASK) ? 1U : 0U;
    *(volatile uint32_t *)GPIO_OUT_W1TS_REG = PIN_SWCLK_MASK;
    return bit;
}

static inline uint32_t IRAM_ATTR hbprobe_swd_gpio_read_ack(void)
{
    volatile uint32_t * const out_clr = (volatile uint32_t *)GPIO_OUT_W1TC_REG;
    volatile uint32_t * const out_set = (volatile uint32_t *)GPIO_OUT_W1TS_REG;
    volatile uint32_t * const in_reg = (volatile uint32_t *)GPIO_IN_REG;
    uint32_t ack;

    *out_clr = PIN_SWCLK_MASK;
    ack = (*in_reg & PIN_SWDIO_MASK) ? 1U : 0U;
    *out_set = PIN_SWCLK_MASK;
    *out_clr = PIN_SWCLK_MASK;
    ack |= (*in_reg & PIN_SWDIO_MASK) ? 2U : 0U;
    *out_set = PIN_SWCLK_MASK;
    *out_clr = PIN_SWCLK_MASK;
    ack |= (*in_reg & PIN_SWDIO_MASK) ? 4U : 0U;
    *out_set = PIN_SWCLK_MASK;
    return ack;
}

static inline void IRAM_ATTR hbprobe_swd_gpio_write_bit(uint32_t bit)
{
    volatile uint32_t * const out_clr = (volatile uint32_t *)GPIO_OUT_W1TC_REG;
    volatile uint32_t * const out_set = (volatile uint32_t *)GPIO_OUT_W1TS_REG;
    if (bit & 1U) {
        *out_set = PIN_SWDIO_MASK;
    } else {
        *out_clr = PIN_SWDIO_MASK;
    }
    *out_clr = PIN_SWCLK_MASK;
    *out_set = PIN_SWCLK_MASK;
}

static inline void IRAM_ATTR hbprobe_swd_gpio_idle_cycles(uint32_t count)
{
    if (count == 0U) {
        return;
    }
    volatile uint32_t * const out_clr = (volatile uint32_t *)GPIO_OUT_W1TC_REG;
    volatile uint32_t * const out_set = (volatile uint32_t *)GPIO_OUT_W1TS_REG;
    *out_clr = PIN_SWDIO_MASK;
    while (count-- != 0U) {
        *out_clr = PIN_SWCLK_MASK;
        *out_set = PIN_SWCLK_MASK;
    }
    *out_set = PIN_SWDIO_MASK;
}

static inline bool IRAM_ATTR hbprobe_swd_spi_fast_apply_shape(hbprobe_swd_spi_fast_shape_t shape)
{
    if (s_swd_spi_fast_shape == shape) {
        return true;
    }

    s_swd_spi_direct_rx_config_bits = 0;
    switch (shape) {
    case HBPROBE_SWD_SPI_FAST_SHAPE_TX8:
        GPSPI3.user.val = s_swd_spi_tx_user_reg;
        GPSPI3.ms_dlen.ms_data_bitlen = 7U;
        break;
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK12: {
        spi_user_reg_t user = GPSPI3.user;
        user.val = s_swd_spi_rx_user_reg;
        user.usr_command = 1;
        user.usr_dummy = 1;
        user.usr_addr = 0;
        user.usr_mosi = 0;
        user.usr_miso = 1;
        user.usr_dummy_idle = 0;
        user.usr_mosi_highpart = 0;
        user.usr_miso_highpart = 0;
        GPSPI3.user.val = user.val;
        GPSPI3.user1.usr_dummy_cyclelen = 0U;  /* one SWD turnaround clock */
        GPSPI3.user2.usr_command_bitlen = 7U;  /* 8-bit SWD request */
        GPSPI3.ms_dlen.ms_data_bitlen = 2U;    /* 3-bit SWD ACK */
        break;
    }
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_DUMMY4: {
        spi_user_reg_t user = GPSPI3.user;
        user.val = s_swd_spi_rx_user_reg;
        user.usr_command = 1;
        user.usr_dummy = 1;
        user.usr_addr = 0;
        user.usr_mosi = 0;
        user.usr_miso = 1;
        user.usr_dummy_idle = 0;
        user.usr_mosi_highpart = 0;
        user.usr_miso_highpart = 0;
        GPSPI3.user.val = user.val;
        GPSPI3.user1.usr_dummy_cyclelen = 0U;  /* one SWD turnaround clock */
        GPSPI3.user2.usr_command_bitlen = 7U;  /* 8-bit SWD request */
        GPSPI3.ms_dlen.ms_data_bitlen = 3U;    /* 3-bit ACK + write turnaround */
        break;
    }
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX4: {
        spi_user_reg_t user = GPSPI3.user;
        user.val = s_swd_spi_rx_user_reg;
        user.usr_command = 1;
        user.usr_dummy = 0;
        user.usr_addr = 0;
        user.usr_mosi = 0;
        user.usr_miso = 1;
        user.usr_dummy_idle = 0;
        user.usr_mosi_highpart = 0;
        user.usr_miso_highpart = 0;
        GPSPI3.user.val = user.val;
        GPSPI3.user2.usr_command_bitlen = 7U;  /* 8-bit SWD request */
        GPSPI3.ms_dlen.ms_data_bitlen = 3U;    /* turnaround + 3-bit ACK */
        break;
    }
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX5: {
        spi_user_reg_t user = GPSPI3.user;
        user.val = s_swd_spi_rx_user_reg;
        user.usr_command = 1;
        user.usr_dummy = 0;
        user.usr_addr = 0;
        user.usr_mosi = 0;
        user.usr_miso = 1;
        user.usr_dummy_idle = 0;
        user.usr_mosi_highpart = 0;
        user.usr_miso_highpart = 0;
        GPSPI3.user.val = user.val;
        GPSPI3.user2.usr_command_bitlen = 7U;  /* 8-bit SWD request */
        GPSPI3.ms_dlen.ms_data_bitlen = 4U;    /* turnaround + 3-bit ACK + write turnaround */
        break;
    }
    case HBPROBE_SWD_SPI_FAST_SHAPE_TX32:
        GPSPI3.user.val = s_swd_spi_tx_user_reg;
        GPSPI3.ms_dlen.ms_data_bitlen = 31U;
        break;
    case HBPROBE_SWD_SPI_FAST_SHAPE_TX33:
        GPSPI3.user.val = s_swd_spi_tx_user_reg;
        GPSPI3.ms_dlen.ms_data_bitlen = 32U;
        break;
    case HBPROBE_SWD_SPI_FAST_SHAPE_DUMMY_TX33: {
        spi_user_reg_t user = GPSPI3.user;
        user.val = s_swd_spi_tx_user_reg;
        user.usr_command = 0;
        user.usr_dummy = 1;
        user.usr_addr = 0;
        user.usr_mosi = 1;
        user.usr_miso = 0;
        user.usr_dummy_idle = 0;
        user.usr_mosi_highpart = 0;
        user.usr_miso_highpart = 0;
        GPSPI3.user.val = user.val;
        GPSPI3.user1.usr_dummy_cyclelen = 0U;  /* one SWD write turnaround clock */
        GPSPI3.ms_dlen.ms_data_bitlen = 32U;   /* 32-bit WDATA + parity */
        break;
    }
    case HBPROBE_SWD_SPI_FAST_SHAPE_RX32:
        GPSPI3.user.val = s_swd_spi_rx_user_reg;
        GPSPI3.ms_dlen.ms_data_bitlen = 31U;
        break;
    case HBPROBE_SWD_SPI_FAST_SHAPE_RX33:
        GPSPI3.user.val = s_swd_spi_rx_user_reg;
        GPSPI3.ms_dlen.ms_data_bitlen = 32U;
        break;
    case HBPROBE_SWD_SPI_FAST_SHAPE_RX34:
        GPSPI3.user.val = s_swd_spi_rx_user_reg;
        GPSPI3.ms_dlen.ms_data_bitlen = 33U;
        break;
    case HBPROBE_SWD_SPI_FAST_SHAPE_RX36:
        GPSPI3.user.val = s_swd_spi_rx_user_reg;
        GPSPI3.ms_dlen.ms_data_bitlen = 35U;
        break;
    default:
        return false;
    }
    GPSPI3.ctrl.val = s_swd_spi_ctrl_reg;
    GPSPI3.misc.val = s_swd_spi_misc_reg;
    GPSPI3.dma_conf.val &= ~((1U << 27) | (1U << 28));
    GPSPI3.dma_int_clr.val = 0xFFFFFFFFU;
#if HBPROBE_SWD_SPI_FAST_UPDATE_ON_SHAPE
    if (!hbprobe_swd_spi_apply_config()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
        return false;
    }
#endif
    s_swd_spi_fast_shape = shape;
    return true;
}

static inline bool IRAM_ATTR hbprobe_swd_spi_req_ack_start_wait(hbprobe_swd_spi_fast_shape_t shape,
                                                                uint8_t packet,
                                                                uint32_t *raw_ack)
{
    if (raw_ack == NULL) {
        s_swd_spi_last_err = ESP_ERR_INVALID_ARG;
        return false;
    }
    if (!hbprobe_swd_spi_fast_apply_shape(shape)) {
        return false;
    }
    GPSPI3.user2.usr_command_value = packet;
    GPSPI3.data_buf[0].buf = 0U;
    GPSPI3.data_buf[1].buf = 0U;
    /*
     * USER2 is a CONF-state register. The command value changes per request,
     * so this tiny mixed transaction must update even when the shape is cached.
     */
    if (!hbprobe_swd_spi_apply_config()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
        return false;
    }
    GPSPI3.cmd.usr = 1;
    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
        return false;
    }
    *raw_ack = GPSPI3.data_buf[0].buf;
    return true;
}

static inline bool IRAM_ATTR hbprobe_swd_spi_tx8_mode2_request_start_wait(uint8_t packet)
{
    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    hbprobe_dap_connect_swd_spi_req_ack();

    spi_user_reg_t user = GPSPI3.user;
    user.val = s_swd_spi_rx_user_reg;
    user.usr_command = 0;
    user.usr_dummy = 0;
    user.usr_addr = 0;
    user.usr_mosi = 1;
    user.usr_miso = 0;
    user.usr_dummy_idle = 0;
    user.usr_mosi_highpart = 0;
    user.usr_miso_highpart = 0;
    GPSPI3.user.val = user.val;
    GPSPI3.ms_dlen.ms_data_bitlen = 7U;
    GPSPI3.ctrl.val = s_swd_spi_ctrl_reg;
    GPSPI3.misc.val = s_swd_spi_misc_reg;
    GPSPI3.data_buf[0].buf = packet;
    GPSPI3.data_buf[1].buf = 0U;
    GPSPI3.dma_conf.val &= ~((1U << 27) | (1U << 28));
    GPSPI3.dma_int_clr.val = 0xFFFFFFFFU;
    s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;

    if (!hbprobe_swd_spi_apply_config()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    GPSPI3.cmd.usr = 1;
    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
        return false;
    }

    hbprobe_dap_release_swd_turnaround();
    s_swd_spi_request_calls++;
    s_swd_spi_last_err = ESP_OK;
    return true;
}

static inline bool IRAM_ATTR hbprobe_swd_spi_req_ack12_start_wait(uint8_t packet,
                                                                  uint32_t *raw_ack)
{
    return hbprobe_swd_spi_req_ack_start_wait(HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK12,
                                              packet, raw_ack);
}

static inline uint32_t IRAM_ATTR hbprobe_swd_spi_req_ack_decode(hbprobe_swd_spi_fast_shape_t shape,
                                                                uint32_t raw_ack)
{
    const uint32_t bits = hbprobe_swd_reverse_bits_each_byte(raw_ack);
    switch (shape) {
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK12:
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_DUMMY4:
        return ((bits & 0x01U) << 2) | (bits & 0x02U) | ((bits & 0x04U) >> 2);
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX4:
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX5:
        return (bits >> 1) & 0x07U;
    default:
        return DAP_TRANSFER_ERROR;
    }
}

static inline uint32_t IRAM_ATTR hbprobe_swd_spi_req_ack_rx_bits(hbprobe_swd_spi_fast_shape_t shape)
{
    switch (shape) {
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK12:
        return 3U;
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_DUMMY4:
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX4:
        return 4U;
    case HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX5:
        return 5U;
    default:
        return 0U;
    }
}

static inline bool IRAM_ATTR hbprobe_swd_spi_fast_start_wait(void)
{
    GPSPI3.cmd.usr = 1;
    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
        return false;
    }
    return true;
}

static inline bool IRAM_ATTR hbprobe_swd_spi2_rx32_start_wait(uint32_t *raw)
{
    if (!s_swd_spi2_rx_ready || raw == NULL) {
        s_swd_spi_last_err = ESP_ERR_INVALID_STATE;
        return false;
    }
    GPSPI2.data_buf[0].buf = 0U;
    GPSPI2.data_buf[1].buf = 0U;
    GPSPI2.cmd.usr = 1;
    if (!hbprobe_swd_spi2_wait_idle()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi2_rx_ready = false;
        return false;
    }
    *raw = GPSPI2.data_buf[0].buf;
    return true;
}

static inline bool IRAM_ATTR hbprobe_swd_spi2_ack4_start_wait(uint32_t *raw)
{
    if (!s_swd_spi2_ack4_ready || raw == NULL) {
        s_swd_spi_last_err = ESP_ERR_INVALID_STATE;
        return false;
    }
    GPSPI2.data_buf[0].buf = 0U;
    GPSPI2.data_buf[1].buf = 0U;
    GPSPI2.cmd.usr = 1;
    if (!hbprobe_swd_spi2_wait_idle()) {
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi2_ack4_ready = false;
        return false;
    }
    *raw = GPSPI2.data_buf[0].buf;
    return true;
}

static inline void IRAM_ATTR hbprobe_swd_spi_fast_fail(uint8_t *ack_out)
{
    hbprobe_dap_restore_swd_gpio(1U);
    HBPROBE_SWD_MARKER_CLR();
    HBPROBE_SWD_STAGE_CLR();
    if (ack_out != NULL) {
        *ack_out = DAP_TRANSFER_ERROR;
    }
}

static bool IRAM_ATTR hbprobe_swd_spi_reqack_transfer_fast(uint32_t request,
                                                           uint32_t *data,
                                                           uint8_t *ack_out)
{
    if (ack_out == NULL || DAP_Data.swd_conf.turnaround != 1U) {
        return false;
    }

    const hbprobe_swd_io_mode_t mode = s_swd_io_mode;
    const bool use_dummy = mode == HBPROBE_SWD_IO_SPI_REQACK_DUMMY;
    const bool use_rx = mode == HBPROBE_SWD_IO_SPI_REQACK_RX;
    const bool use_split = mode == HBPROBE_SWD_IO_SPI_REQACK_SPLIT;
    if (!s_swd_spi_enabled || s_swd_spi == NULL || s_swd_spi_in == NULL ||
        (!use_dummy && !use_rx && !use_split)) {
        return false;
    }

    uint32_t ack;
    uint32_t bit;
    uint32_t val = 0U;
    const bool is_read = (request & DAP_TRANSFER_RnW) != 0U;
    const hbprobe_swd_spi_fast_shape_t ack_shape = use_dummy ?
        HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK12 :
        HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK_RX4;
    const uint32_t read_spi_bits = use_dummy ? 34U : 33U;
    const hbprobe_swd_spi_fast_shape_t read_shape = use_dummy ?
        HBPROBE_SWD_SPI_FAST_SHAPE_RX34 :
        HBPROBE_SWD_SPI_FAST_SHAPE_RX33;

    HBPROBE_SWD_STAGE_SET();

    if (!hbprobe_swd_spi_wait_idle()) {
        hbprobe_swd_spi_fast_fail(ack_out);
        return true;
    }

    uint32_t raw_ack = 0U;
    if (use_split) {
        const uint8_t request_packet = hbprobe_swd_request_packet(request);

        /*
         * Diagnostic split mode: drive the request with a standalone TX8
         * transaction using the same sample edge as RX/mode2, then release
         * SWDIO and sample turnaround+ACK with a separate RX/mode2
         * transaction. This checks whether the older TX/mode3 request path
         * is the reason standalone request+ACK modes read all-ones ACK.
         */
        HBPROBE_SWD_MARKER_SET();      /* pulse 0: TX8 mode2 request */
        if (!hbprobe_swd_spi_tx8_mode2_request_start_wait(request_packet)) {
            HBPROBE_SWD_MARKER_CLR();
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }
        HBPROBE_SWD_MARKER_CLR();

        HBPROBE_SWD_MARKER_SET();      /* pulse 1: RX4 turnaround+ACK */
        if (!hbprobe_swd_spi_direct_rx(4U, &raw_ack, NULL)) {
            HBPROBE_SWD_MARKER_CLR();
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }
        HBPROBE_SWD_MARKER_CLR();
    } else {
        hbprobe_dap_connect_swd_spi_req_ack();
        if (!hbprobe_swd_spi_fast_apply_shape(ack_shape)) {
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }
        GPSPI3.user2.usr_command_value = hbprobe_swd_request_packet(request);
        GPSPI3.data_buf[0].buf = 0U;
        GPSPI3.data_buf[1].buf = 0U;
        if (!hbprobe_swd_spi_apply_config()) {
            s_swd_spi_last_err = ESP_ERR_TIMEOUT;
            s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }

        /* Marker pulses in this branch are decoded by skill/analyze_swd_reqack_gap.py. */
        HBPROBE_SWD_MARKER_SET();      /* pulse 0: req+ACK SPI transaction wait */
        GPSPI3.cmd.usr = 1;
        if (!hbprobe_swd_spi_wait_idle()) {
            HBPROBE_SWD_MARKER_CLR();
            s_swd_spi_last_err = ESP_ERR_TIMEOUT;
            s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }
        HBPROBE_SWD_MARKER_CLR();

        HBPROBE_SWD_MARKER_SET();      /* pulse 1: ACK raw FIFO read */
        raw_ack = GPSPI3.data_buf[0].buf;
        HBPROBE_SWD_MARKER_CLR();
    }

    HBPROBE_SWD_MARKER_SET();      /* pulse 2: ACK decode and state update */
    ack = hbprobe_swd_spi_req_ack_decode(ack_shape, raw_ack);
    s_swd_spi_last_read_count = hbprobe_swd_spi_req_ack_rx_bits(ack_shape);
    s_swd_spi_last_read_raw = raw_ack;
    s_swd_spi_last_read_value = ack;
    s_swd_spi_last_read_transform = use_dummy ? 4U : (use_split ? 8U : 5U);
    HBPROBE_SWD_MARKER_CLR();

    if (ack == DAP_TRANSFER_OK) {
        if (is_read) {
            HBPROBE_SWD_MARKER_SET();  /* pulse 3: RX33/RX34 shape/buffer preload */
            if (!hbprobe_swd_spi_fast_apply_shape(read_shape)) {
                HBPROBE_SWD_MARKER_CLR();
                hbprobe_swd_spi_fast_fail(ack_out);
                return true;
            }
            GPSPI3.data_buf[0].buf = 0U;
            GPSPI3.data_buf[1].buf = 0U;
            HBPROBE_SWD_MARKER_CLR();
        } else if (data != NULL) {
            HBPROBE_SWD_MARKER_SET();  /* pulse 3: DUMMY1+DOUT33 shape/buffer preload */
            if (!hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_DUMMY_TX33)) {
                HBPROBE_SWD_MARKER_CLR();
                hbprobe_swd_spi_fast_fail(ack_out);
                return true;
            }
            GPSPI3.data_buf[0].buf = *data;
            GPSPI3.data_buf[1].buf = hbprobe_swd_parity32(*data);
            HBPROBE_SWD_MARKER_CLR();
        }
    }

    if (ack == DAP_TRANSFER_OK) {
        if (is_read) {
            HBPROBE_SWD_MARKER_SET();  /* pulse 4: GPIO matrix route to RX SPI */
            hbprobe_dap_connect_swd_spi_rx();
            HBPROBE_SWD_MARKER_CLR();

            HBPROBE_SWD_MARKER_SET();  /* pulse 5: RX33/RX34 transaction launch */
            GPSPI3.cmd.usr = 1;
            HBPROBE_SWD_MARKER_CLR();
            if (!hbprobe_swd_spi_wait_idle()) {
                s_swd_spi_last_err = ESP_ERR_TIMEOUT;
                s_swd_spi_fast_shape = HBPROBE_SWD_SPI_FAST_SHAPE_NONE;
                hbprobe_swd_spi_fast_fail(ack_out);
                return true;
            }
            const uint32_t raw0 = GPSPI3.data_buf[0].buf;
            const uint32_t raw1 = GPSPI3.data_buf[1].buf;

            HBPROBE_SWD_MARKER_SET();  /* pulse 6: RX33/RX34 FIFO/unpack and SPI->GPIO route */
            const uint64_t bits = hbprobe_swd_spi_unpack_rx_32_34_fast(raw0, raw1, read_spi_bits);
            if (read_spi_bits >= 34U) {
                val = (uint32_t)((bits << 1) | ((bits >> 32) & 1U));
                bit = (uint32_t)((bits >> 33) & 1U);
            } else {
                val = (uint32_t)bits;
                bit = (uint32_t)((bits >> 32) & 1U);
            }
            s_swd_spi_last_read_count = read_spi_bits;
            s_swd_spi_last_read_raw = ((uint64_t)raw1 << 32) | raw0;
            s_swd_spi_last_read_value = val;
            s_swd_spi_last_read_transform = use_dummy ? 6U : (use_split ? 9U : 7U);
            s_swd_spi_read_bits_calls++;
            s_swd_spi_read_32_calls++;
            if (read_spi_bits >= 34U) {
                hbprobe_dap_prepare_swdio_gpio_output(1U);
            } else {
                hbprobe_dap_release_swd_input_clock();
            }
            HBPROBE_SWD_MARKER_CLR();

            if ((hbprobe_swd_parity32(val) ^ bit) & 1U) {
                ack = DAP_TRANSFER_ERROR;
                s_swd_spi_byte_data_fail++;
            } else if (data != NULL) {
                *data = val;
            }
            s_swd_spi_read_bits_ok++;

            if (read_spi_bits < 34U) {
                HBPROBE_SWD_MARKER_SET();
                for (uint32_t n = DAP_Data.swd_conf.turnaround; n != 0U; n--) {
                    hbprobe_swd_gpio_clock_cycle();
                }
                hbprobe_dap_prepare_swdio_gpio_output(1U);
                HBPROBE_SWD_MARKER_CLR();
            }
        } else {
            if (data == NULL) {
                ack = DAP_TRANSFER_ERROR;
            } else {
                HBPROBE_SWD_MARKER_SET();
                hbprobe_dap_connect_swd_spi_req_ack();
                HBPROBE_SWD_MARKER_CLR();
                if (!hbprobe_swd_spi_fast_start_wait()) {
                    hbprobe_swd_spi_fast_fail(ack_out);
                    return true;
                }

                HBPROBE_SWD_MARKER_SET();
                hbprobe_dap_restore_swd_gpio(1U);
                HBPROBE_SWD_MARKER_CLR();
                s_swd_spi_write_data_calls++;
                s_swd_spi_write_32_calls++;
            }
        }

        if (request & DAP_TRANSFER_TIMESTAMP) {
            DAP_Data.timestamp = TIMESTAMP_GET();
        }
        hbprobe_swd_gpio_idle_cycles(DAP_Data.transfer.idle_cycles);
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else if ((ack == DAP_TRANSFER_WAIT) || (ack == DAP_TRANSFER_FAULT)) {
        if (DAP_Data.swd_conf.data_phase && is_read) {
            for (uint32_t n = 33U; n != 0U; n--) {
                hbprobe_swd_gpio_clock_cycle();
            }
        }
        for (uint32_t n = DAP_Data.swd_conf.turnaround; n != 0U; n--) {
            hbprobe_swd_gpio_clock_cycle();
        }
        hbprobe_dap_prepare_swdio_gpio_output(1U);
        if (DAP_Data.swd_conf.data_phase && !is_read) {
            GPIO.out_w1tc.val = PIN_SWDIO_MASK;
            for (uint32_t n = 33U; n != 0U; n--) {
                hbprobe_swd_gpio_clock_cycle();
            }
        }
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else {
        uint32_t recovery_cycles = DAP_Data.swd_conf.turnaround + 33U;
        for (uint32_t n = recovery_cycles; n != 0U; n--) {
            hbprobe_swd_gpio_clock_cycle();
        }
        hbprobe_dap_prepare_swdio_gpio_output(1U);
    }

    s_swd_spi_last_err = (ack == DAP_TRANSFER_ERROR) ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
    *ack_out = (uint8_t)ack;
    HBPROBE_SWD_MARKER_CLR();
    HBPROBE_SWD_STAGE_CLR();
    return true;
}

bool IRAM_ATTR hbprobe_swd_spi_transfer_fast(uint32_t request, uint32_t *data, uint8_t *ack_out)
{
    if (s_swd_io_mode == HBPROBE_SWD_IO_SPI_REQACK_DUMMY ||
        s_swd_io_mode == HBPROBE_SWD_IO_SPI_REQACK_RX ||
        s_swd_io_mode == HBPROBE_SWD_IO_SPI_REQACK_SPLIT) {
        return hbprobe_swd_spi_reqack_transfer_fast(request, data, ack_out);
    }

    if (!s_swd_spi_enabled || s_swd_spi == NULL || s_swd_spi_in == NULL ||
        s_swd_io_mode != HBPROBE_SWD_IO_SPI_RX32 || ack_out == NULL) {
        return false;
    }

    uint32_t ack;
    uint32_t bit;
    uint32_t val = 0U;
    const bool is_read = (request & DAP_TRANSFER_RnW) != 0U;

    HBPROBE_SWD_STAGE_SET();

    if (!hbprobe_swd_spi_wait_idle()) {
        hbprobe_swd_spi_fast_fail(ack_out);
        return true;
    }

#if HBPROBE_SWD_SPI_REQ_ACK_MIXED
    /*
     * CH3 pulse 0: one GP-SPI transaction sends request[7:0], emits the
     * turnaround dummy clock, and receives ACK[2:0]. SWDIO uses peripheral OE
     * so SIO mode can release the line for target ACK.
     */
    HBPROBE_SWD_MARKER_SET();
    hbprobe_dap_connect_swd_spi_req_ack();
    uint32_t raw_ack = 0U;
    if (!hbprobe_swd_spi_req_ack12_start_wait(hbprobe_swd_request_packet(request), &raw_ack)) {
        hbprobe_swd_spi_fast_fail(ack_out);
        return true;
    }
    HBPROBE_SWD_MARKER_CLR();

    /*
     * CH3 pulse 1: ACK raw FIFO unpack plus any post-ACK shape preload needed
     * before the data phase. Read OK can go directly to SPI2 RX32.
     */
    HBPROBE_SWD_MARKER_SET();
    ack = hbprobe_swd_reverse_bits_each_byte(raw_ack) & 0x07U;
    s_swd_spi_last_read_count = 3U;
    s_swd_spi_last_read_raw = raw_ack;
    s_swd_spi_last_read_value = ack;
    if (ack != DAP_TRANSFER_OK || !is_read) {
        hbprobe_dap_release_swd_turnaround();
    }
    if (ack == DAP_TRANSFER_OK) {
        if (is_read) {
            if (!s_swd_spi2_rx_ready &&
                !hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_RX32)) {
                hbprobe_swd_spi_fast_fail(ack_out);
                return true;
            }
            GPSPI3.data_buf[0].buf = 0U;
            GPSPI3.data_buf[1].buf = 0U;
        } else if (data != NULL) {
            if (!hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_TX32)) {
                hbprobe_swd_spi_fast_fail(ack_out);
                return true;
            }
            GPSPI3.data_buf[0].buf = *data;
        }
    }
    HBPROBE_SWD_MARKER_CLR();
#else
    hbprobe_dap_connect_swd_spi_tx();
    if (!hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_TX8)) {
        hbprobe_swd_spi_fast_fail(ack_out);
        return true;
    }
    GPSPI3.data_buf[0].buf = hbprobe_swd_request_packet(request);
    if (!hbprobe_swd_spi_fast_start_wait()) {
        hbprobe_swd_spi_fast_fail(ack_out);
        return true;
    }

    /*
     * CH3 pulse 0: TX8 request end -> GPIO turnaround ready, including the
     * next data-phase SPI shape preload. This is the request->TA switch cost.
     */
    HBPROBE_SWD_MARKER_SET();
    hbprobe_dap_release_swd_input_clock();
    if (is_read) {
#if HBPROBE_SWD_SPI_READ_ACK_DATA_COMBINED && !HBPROBE_SWD_SPI_ACK4_ON_SPI2
        if (DAP_Data.swd_conf.data_phase) {
            if (!hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_RX36)) {
                hbprobe_swd_spi_fast_fail(ack_out);
                return true;
            }
        } else if (!s_swd_spi2_rx_ready &&
                   !hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_RX32)) {
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }
#else
        if (!s_swd_spi2_rx_ready &&
            !hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_RX32)) {
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }
#endif
        GPSPI3.data_buf[0].buf = 0U;
        GPSPI3.data_buf[1].buf = 0U;
    } else if (data != NULL) {
        if (!hbprobe_swd_spi_fast_apply_shape(HBPROBE_SWD_SPI_FAST_SHAPE_TX32)) {
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }
        GPSPI3.data_buf[0].buf = *data;
    }
    HBPROBE_SWD_MARKER_CLR();

#if HBPROBE_SWD_SPI_ACK4_ON_SPI2
    /*
     * CH3 pulse 1: GPIO input clock -> SPI2 ACK4 route. SPI2 clocks the SWD
     * turnaround bit plus ACK[2:0] at the requested adapter clock.
     */
    HBPROBE_SWD_MARKER_SET();
    hbprobe_dap_connect_swd_spi2_rx();
    HBPROBE_SWD_MARKER_CLR();
    uint32_t raw_ack4 = 0U;
    if (!s_swd_spi2_ack4_ready) {
        hbprobe_swd_spi_fast_fail(ack_out);
        return true;
    }
    GPSPI2.data_buf[0].buf = 0U;
    GPSPI2.data_buf[1].buf = 0U;
    HBPROBE_SWD_MARKER_SET();      /* pulse 2: ACK4 SPI transaction wait */
    GPSPI2.cmd.usr = 1;
    if (!hbprobe_swd_spi2_wait_idle()) {
        HBPROBE_SWD_MARKER_CLR();
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        s_swd_spi2_ack4_ready = false;
        hbprobe_swd_spi_fast_fail(ack_out);
        return true;
    }
    HBPROBE_SWD_MARKER_CLR();

    HBPROBE_SWD_MARKER_SET();      /* pulse 3: ACK4 raw FIFO read */
    raw_ack4 = GPSPI2.data_buf[0].buf;
    HBPROBE_SWD_MARKER_CLR();

    /*
     * CH3 pulse 4: ACK4 FIFO unpack/decode plus conditional GPIO restore.
     */
    HBPROBE_SWD_MARKER_SET();
    const uint32_t ack4_bits = hbprobe_swd_reverse_bits_each_byte(raw_ack4) & 0x0FU;
    ack = (ack4_bits >> 1) & 0x07U;
    s_swd_spi_last_read_count = 4U;
    s_swd_spi_last_read_raw = raw_ack4;
    s_swd_spi_last_read_value = ack;
    if (ack != DAP_TRANSFER_OK || !is_read) {
        hbprobe_dap_release_swd_input_clock();
    }
    HBPROBE_SWD_MARKER_CLR();
#else
    for (uint32_t n = DAP_Data.swd_conf.turnaround; n != 0U; n--) {
        hbprobe_swd_gpio_clock_cycle();
    }

#if HBPROBE_SWD_SPI_READ_ACK_DATA_COMBINED && !HBPROBE_SWD_SPI_ACK4_ON_SPI2
    if (is_read && DAP_Data.swd_conf.data_phase) {
        /*
         * CH3 pulse 1: turnaround end -> RX36 SPI launch. RX36 receives
         * ACK[2:0], RDATA[31:0], and parity in one hardware transaction.
         */
        HBPROBE_SWD_MARKER_SET();
        hbprobe_dap_connect_swd_spi_rx();
        HBPROBE_SWD_MARKER_CLR();
        if (!hbprobe_swd_spi_fast_start_wait()) {
            hbprobe_swd_spi_fast_fail(ack_out);
            return true;
        }

        /*
         * CH3 pulse 2: RX36 complete -> host output restored. This contains
         * raw FIFO read, bit unpack, parity check, and SPI-to-GPIO route.
         */
        HBPROBE_SWD_MARKER_SET();
        const uint32_t raw0 = GPSPI3.data_buf[0].buf;
        const uint32_t raw1 = GPSPI3.data_buf[1].buf;
        const uint64_t bits = (uint64_t)hbprobe_swd_reverse_bits_each_byte(raw0) |
                              ((uint64_t)hbprobe_swd_reverse_bits_each_byte(raw1) << 32);
        ack = (uint32_t)(bits & 0x07U);
        val = (uint32_t)((bits >> 3) & 0xFFFFFFFFU);
        bit = (uint32_t)((bits >> 35) & 1U);
        s_swd_spi_last_read_count = 36U;
        s_swd_spi_last_read_raw = ((uint64_t)raw1 << 32) | raw0;
        s_swd_spi_last_read_value = val;
        s_swd_spi_last_read_transform = 2U;
        s_swd_spi_read_bits_calls++;
        s_swd_spi_read_32_calls++;
        hbprobe_dap_release_swd_turnaround();
        if (ack == DAP_TRANSFER_OK) {
            if ((hbprobe_swd_parity32(val) ^ bit) & 1U) {
                ack = DAP_TRANSFER_ERROR;
                s_swd_spi_byte_data_fail++;
            } else if (data != NULL) {
                *data = val;
            }
            s_swd_spi_read_bits_ok++;
            for (uint32_t n = DAP_Data.swd_conf.turnaround; n != 0U; n--) {
                hbprobe_swd_gpio_clock_cycle();
            }
            GPIO.enable_w1ts.val = PIN_SWDIO_MASK;
            if (request & DAP_TRANSFER_TIMESTAMP) {
                DAP_Data.timestamp = TIMESTAMP_GET();
            }
            hbprobe_swd_gpio_idle_cycles(DAP_Data.transfer.idle_cycles);
            GPIO.out_w1ts.val = PIN_SWDIO_MASK;
        } else {
            GPIO.enable_w1ts.val = PIN_SWDIO_MASK;
            GPIO.out_w1ts.val = PIN_SWDIO_MASK;
        }
        HBPROBE_SWD_MARKER_CLR();
        goto transfer_finish;
    }
#endif

    ack = hbprobe_swd_gpio_read_ack();
#endif
#endif

    if (ack == DAP_TRANSFER_OK) {
        if (is_read) {
            /*
             * CH3 pulse 1: ACK OK -> RX32 SPI launch. Shape is preloaded, so
             * this isolates GPIO-to-SPI route and output-enable work.
             */
            HBPROBE_SWD_MARKER_SET();
            if (s_swd_spi2_rx_ready) {
                hbprobe_dap_connect_swd_spi2_rx();
            } else {
                hbprobe_dap_connect_swd_spi_rx();
            }
            HBPROBE_SWD_MARKER_CLR();
            uint32_t raw = 0U;
            bool rx_ok;
            if (s_swd_spi2_rx_ready) {
                rx_ok = hbprobe_swd_spi2_rx32_start_wait(&raw);
            } else {
                rx_ok = hbprobe_swd_spi_fast_start_wait();
                raw = GPSPI3.data_buf[0].buf;
            }
            if (!rx_ok) {
                hbprobe_swd_spi_fast_fail(ack_out);
                return true;
            }
            /*
             * CH3 pulse 7: RX32 complete -> GPIO parity sample ready. This
             * includes raw FIFO read, byte-bit unpack, and SPI-to-GPIO route.
             */
            HBPROBE_SWD_MARKER_SET();
            val = hbprobe_swd_reverse_bits_each_byte(raw);
            s_swd_spi_last_read_count = 32U;
            s_swd_spi_last_read_raw = raw;
            s_swd_spi_last_read_value = val;
            s_swd_spi_last_read_transform = 1U;
            s_swd_spi_read_bits_calls++;
            s_swd_spi_read_32_calls++;
            hbprobe_dap_release_swd_input_clock();
            HBPROBE_SWD_MARKER_CLR();
            bit = hbprobe_swd_gpio_read_bit();
            if ((hbprobe_swd_parity32(val) ^ bit) & 1U) {
                ack = DAP_TRANSFER_ERROR;
                s_swd_spi_byte_data_fail++;
            } else if (data != NULL) {
                *data = val;
            }
            s_swd_spi_read_bits_ok++;

            /*
             * CH3 pulse 3: parity sampled -> host turnaround/output restore.
             */
            HBPROBE_SWD_MARKER_SET();
            for (uint32_t n = DAP_Data.swd_conf.turnaround; n != 0U; n--) {
                hbprobe_swd_gpio_clock_cycle();
            }
            hbprobe_dap_prepare_swdio_gpio_output(1U);
            HBPROBE_SWD_MARKER_CLR();
        } else {
            if (data == NULL) {
                ack = DAP_TRANSFER_ERROR;
            } else {
                /*
                 * CH3 pulse 1: ACK OK -> WDATA32 SPI launch, including host
                 * turnaround, SWDIO output enable, and GPIO-to-SPI route.
                 */
                HBPROBE_SWD_MARKER_SET();
                for (uint32_t n = DAP_Data.swd_conf.turnaround; n != 0U; n--) {
                    hbprobe_swd_gpio_clock_cycle();
                }
                hbprobe_dap_connect_swd_spi_tx();
                HBPROBE_SWD_MARKER_CLR();
                GPSPI3.data_buf[0].buf = *data;
                if (!hbprobe_swd_spi_fast_start_wait()) {
                    hbprobe_swd_spi_fast_fail(ack_out);
                    return true;
                }
                /*
                 * CH3 pulse 2: WDATA32 complete -> GPIO parity bit ready.
                 */
                HBPROBE_SWD_MARKER_SET();
                hbprobe_dap_restore_swd_gpio(hbprobe_swd_parity32(*data));
                HBPROBE_SWD_MARKER_CLR();
                hbprobe_swd_gpio_write_bit(hbprobe_swd_parity32(*data));
                s_swd_spi_write_data_calls++;
                s_swd_spi_write_32_calls++;
            }
        }

        if (request & DAP_TRANSFER_TIMESTAMP) {
            DAP_Data.timestamp = TIMESTAMP_GET();
        }
        hbprobe_swd_gpio_idle_cycles(DAP_Data.transfer.idle_cycles);
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else if ((ack == DAP_TRANSFER_WAIT) || (ack == DAP_TRANSFER_FAULT)) {
        if (DAP_Data.swd_conf.data_phase && is_read) {
            for (uint32_t n = 33U; n != 0U; n--) {
                hbprobe_swd_gpio_clock_cycle();
            }
        }
        for (uint32_t n = DAP_Data.swd_conf.turnaround; n != 0U; n--) {
            hbprobe_swd_gpio_clock_cycle();
        }
        hbprobe_dap_prepare_swdio_gpio_output(1U);
        if (DAP_Data.swd_conf.data_phase && !is_read) {
            GPIO.out_w1tc.val = PIN_SWDIO_MASK;
            for (uint32_t n = 33U; n != 0U; n--) {
                hbprobe_swd_gpio_clock_cycle();
            }
        }
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else {
        for (uint32_t n = DAP_Data.swd_conf.turnaround + 33U; n != 0U; n--) {
            hbprobe_swd_gpio_clock_cycle();
        }
        hbprobe_dap_prepare_swdio_gpio_output(1U);
    }

#if HBPROBE_SWD_SPI_READ_ACK_DATA_COMBINED && !HBPROBE_SWD_SPI_ACK4_ON_SPI2
transfer_finish:
#endif
    s_swd_spi_last_err = (ack == DAP_TRANSFER_ERROR) ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
    *ack_out = (uint8_t)ack;
    HBPROBE_SWD_MARKER_CLR();
    HBPROBE_SWD_STAGE_CLR();
    return true;
}

uint8_t hbprobe_dap_reset_target(void)
{
    gpio_set_level(PIN_nRESET_GPIO, 0);
    esp_rom_delay_us(10000);
    gpio_set_level(PIN_nRESET_GPIO, 1);
    esp_rom_delay_us(50000);
    return 1;
}

void hbprobe_dap_init(void)
{
    hbprobe_vendor_link_anchor();
    if (s_dap_lock == NULL) {
        s_dap_lock = xSemaphoreCreateMutexStatic(&s_dap_lock_storage);
    }
    hbprobe_dap_port_setup();
    DAP_Setup();
    /*
     * Dedicated GPIO bundles are CPU-core local. app_main runs before TinyUSB
     * handles DAP traffic, so do not create the default dedicated bundle here.
     * The first DAP_Connect/vendor mode command will initialize it on the task
     * core that actually executes the SWD hot path.
     */
    s_swd_io_mode = HBPROBE_DEFAULT_SWD_IO_MODE;
}

size_t hbprobe_dap_process_packet(const uint8_t *request, size_t request_len,
                                  uint8_t *response, size_t response_capacity)
{
    if (request_len == 0 || response_capacity == 0) {
        return 0;
    }

    if (s_dap_lock != NULL) {
        xSemaphoreTake(s_dap_lock, portMAX_DELAY);
    }
    uint32_t counts = DAP_ProcessCommand(request, response);
    if (s_dap_lock != NULL) {
        xSemaphoreGive(s_dap_lock);
    }
    size_t response_len = counts & 0xFFFFU;
    if (response_len > response_capacity) {
        response[0] = 0xFFU;
        return 1;
    }
    return response_len;
}
