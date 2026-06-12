#include "hbprobe_dap.h"

#include <inttypes.h>
#include <string.h>

#include "DAP_config.h"
#include "DAP.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_clk_tree.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_private/gpio.h"
#include "esp_rom_sys.h"
#include "hal/spi_ll.h"
#include "soc/gpio_sig_map.h"
#include "soc/spi_struct.h"

static const char *TAG = "hbprobe_dap";
static const char *s_unique_id = "0001A0000000";
static const char *s_version = "0.2.0";
#define HBPROBE_DEFAULT_SWD_IO_MODE HBPROBE_SWD_IO_SPI_RX32
#define HBPROBE_DEFAULT_SWD_SPI_CLOCK_KHZ (DAP_DEFAULT_SWJ_CLOCK / 1000U)
#define HBPROBE_SPI_PERIPH_SRC_FREQ_MAX (80U * 1000U * 1000U)
static spi_device_handle_t s_swd_spi;
static spi_device_handle_t s_swd_spi_in;
static bool s_swd_spi_bus_initialized;
static bool s_swd_spi_enabled;
static hbprobe_swd_io_mode_t s_swd_io_mode = HBPROBE_SWD_IO_GPIO_ONLY;
static uint32_t s_swd_spi_clock_hz;
static uint32_t s_swd_spi_read_clock_hz;
static uint32_t s_swd_spi_actual_khz;
static uint32_t s_swd_spi_read_actual_khz;
static uint32_t s_swd_spi_clock_reg;
static uint32_t s_swd_spi_source_pre_div = 2;
static uint32_t s_swd_spi_tx_user_reg;
static uint32_t s_swd_spi_rx_user_reg;
static uint32_t s_swd_spi_ctrl_reg;
static uint32_t s_swd_spi_misc_reg;
static bool s_swd_spi_rx32_prepared;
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
    gpio_set_level(PIN_SWD_MARKER_GPIO, 0);
    const gpio_config_t marker_config = {
        .pin_bit_mask = BIT64(PIN_SWD_MARKER_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&marker_config);
    gpio_set_drive_capability(PIN_SWD_MARKER_GPIO, GPIO_DRIVE_CAP_3);
    HBPROBE_SWD_MARKER_CLR();

    gpio_set_level(PIN_SWCLK_GPIO, 1);
    gpio_set_level(PIN_SWDIO_GPIO, 1);
    gpio_set_level(PIN_nRESET_GPIO, 1);
}

static inline void IRAM_ATTR hbprobe_dap_output_signal(gpio_num_t gpio, uint32_t signal_idx)
{
    GPIO.func_out_sel_cfg[gpio].val = (signal_idx & 0x1FFU) | (1U << 10);
}

static inline void IRAM_ATTR hbprobe_dap_restore_swd_gpio(uint32_t swdio_level)
{
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
    hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SIG_GPIO_OUT_IDX);
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
    if (swdio_level) {
        GPIO.out_w1ts.val = PIN_SWDIO_MASK;
    } else {
        GPIO.out_w1tc.val = PIN_SWDIO_MASK;
    }
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_release_swd_turnaround(void)
{
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
    hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SIG_GPIO_OUT_IDX);
    GPIO.out_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_spi_tx(void)
{
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SPI3_CK_PAD_OUT_IDX);
    hbprobe_dap_output_signal(PIN_SWDIO_GPIO, SPI3_D_PAD_OUT_IDX);
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK | PIN_SWDIO_MASK;
}

static inline void IRAM_ATTR hbprobe_dap_connect_swd_spi_rx(void)
{
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SPI3_CK_PAD_OUT_IDX);
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
}

static uint32_t hbprobe_swd_spi_find_source_pre_div(uint32_t src_freq, uint32_t target_freq)
{
    uint32_t min_div = ((src_freq / HBPROBE_SPI_PERIPH_SRC_FREQ_MAX) + 1U) & ~1U;
    if (min_div < 2U) {
        min_div = 2U;
    }

    uint32_t total_div = target_freq ? (src_freq / target_freq) : min_div;
    uint32_t limit = total_div < SPI_LL_SRC_PRE_DIV_MAX ? total_div : SPI_LL_SRC_PRE_DIV_MAX;
    for (uint32_t pre_div = min_div; pre_div <= limit; pre_div += 2U) {
        if ((total_div % pre_div) != 0U) {
            continue;
        }
        if ((total_div / pre_div) > SPI_LL_PERIPH_CLK_DIV_MAX) {
            continue;
        }
        return pre_div;
    }
    return min_div;
}

static void hbprobe_swd_spi_apply_source_clock(void)
{
    const uint32_t hs_div = s_swd_spi_source_pre_div / 2U;
    HP_SYS_CLKRST.peri_clk_ctrl116.reg_gpspi3_clk_src_sel = 4;
    HP_SYS_CLKRST.peri_clk_ctrl117.reg_gpspi3_hs_clk_div_num = (hs_div ? hs_div : 1U) - 1U;
    HP_SYS_CLKRST.peri_clk_ctrl117.reg_gpspi3_mst_clk_div_num = 1U;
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

    const spi_bus_config_t bus_cfg = {
        .mosi_io_num = PIN_SWDIO_GPIO,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SWCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = 64,
        .flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_SCLK | SPICOMMON_BUSFLAG_MOSI,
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
        s_swd_spi_source_pre_div = hbprobe_swd_spi_find_source_pre_div(source_hz, clock_hz);
        const uint32_t periph_hz = source_hz / s_swd_spi_source_pre_div;
        spi_ll_clock_val_t clock_reg = 0;
        const int direct_hz = spi_ll_master_cal_clock((int)periph_hz, (int)clock_hz, 128, &clock_reg);
        s_swd_spi_clock_reg = clock_reg;
        if (direct_hz > 0) {
            s_swd_spi_actual_khz = (uint32_t)direct_hz / 1000U;
            s_swd_spi_read_actual_khz = (uint32_t)direct_hz / 1000U;
        }
        hbprobe_swd_spi_apply_source_clock();
    } else {
        s_swd_spi_clock_reg = GPSPI3.clock.val;
        s_swd_spi_source_pre_div = 2U;
    }
    hbprobe_swd_spi_prepare_fast_regs();
    s_swd_spi_init_err = err;
    hbprobe_dap_restore_swd_gpio(1);
    ESP_LOGI(TAG, "SWD SPI3 sequence accelerator ready at out=%" PRIu32 " Hz/%" PRIu32 " kHz in=%" PRIu32 " Hz/%" PRIu32 " kHz prediv=%" PRIu32 " clkreg=0x%08" PRIx32,
             clock_hz, s_swd_spi_actual_khz, read_clock_hz, s_swd_spi_read_actual_khz,
             s_swd_spi_source_pre_div, s_swd_spi_clock_reg);
    return err;
}

void hbprobe_swd_io_mode_set(hbprobe_swd_io_mode_t mode, uint32_t clock_khz)
{
    if (mode > HBPROBE_SWD_IO_SPI_BYTE) {
        mode = HBPROBE_SWD_IO_GPIO_ONLY;
    }

    if (mode != HBPROBE_SWD_IO_GPIO_ONLY) {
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
        s_swd_spi_enabled = false;
        s_swd_io_mode = HBPROBE_SWD_IO_GPIO_ONLY;
        s_swd_spi_clock_hz = 0;
        s_swd_spi_read_clock_hz = 0;
        s_swd_spi_actual_khz = 0;
        s_swd_spi_read_actual_khz = 0;
        hbprobe_dap_restore_swd_gpio(1);
    }
    ESP_LOGI(TAG, "SWD I/O mode=%u requested=%" PRIu32 " Hz actual=%" PRIu32 " kHz read_actual=%" PRIu32 " kHz init_err=%s",
             (unsigned)s_swd_io_mode,
             s_swd_spi_clock_hz, s_swd_spi_actual_khz, s_swd_spi_read_actual_khz,
             esp_err_to_name(s_swd_spi_init_err));
}

void hbprobe_swd_spi_accel_set(bool enabled, uint32_t clock_khz)
{
    hbprobe_swd_io_mode_set(enabled ? HBPROBE_SWD_IO_SPI_SPLIT : HBPROBE_SWD_IO_GPIO_ONLY,
                            clock_khz);
}

void hbprobe_swd_io_clock_update(uint32_t clock_hz)
{
    hbprobe_swd_io_mode_t mode = s_swd_io_mode;
    if (mode == HBPROBE_SWD_IO_GPIO_ONLY || clock_hz == 0) {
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

static inline void IRAM_ATTR hbprobe_swd_spi_config_tx(uint32_t bit_count)
{
    s_swd_spi_rx32_prepared = false;
    GPSPI3.user.val = s_swd_spi_tx_user_reg;
    GPSPI3.ctrl.val = s_swd_spi_ctrl_reg;
    GPSPI3.misc.val = s_swd_spi_misc_reg;
    GPSPI3.ms_dlen.ms_data_bitlen = bit_count - 1U;
}

static inline void IRAM_ATTR hbprobe_swd_spi_config_rx(uint32_t bit_count)
{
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

bool IRAM_ATTR hbprobe_swd_spi_prepare_data32_in(void)
{
    if (!s_swd_spi_enabled || s_swd_spi_in == NULL) {
        s_swd_spi_rx32_prepared = false;
        s_swd_spi_last_err = ESP_ERR_INVALID_STATE;
        return false;
    }
    if (!hbprobe_swd_spi_wait_idle()) {
        s_swd_spi_rx32_prepared = false;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    hbprobe_swd_spi_config_rx(32U);
    GPSPI3.dma_conf.val &= ~((1U << 27) | (1U << 28));
    GPSPI3.data_buf[0].buf = 0;
    GPSPI3.data_buf[1].buf = 0;
    GPSPI3.dma_int_clr.val = 0xFFFFFFFFU;
    if (!hbprobe_swd_spi_apply_config()) {
        s_swd_spi_rx32_prepared = false;
        s_swd_spi_last_err = ESP_ERR_TIMEOUT;
        return false;
    }

    s_swd_spi_rx32_prepared = true;
    s_swd_spi_last_err = ESP_OK;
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
    const uint32_t value = (uint32_t)hbprobe_swd_spi_unpack_rx_bits((const uint8_t *)&rx_word, 32U);

    HBPROBE_SWD_MARKER_SET();
    hbprobe_dap_output_signal(PIN_SWCLK_GPIO, SIG_GPIO_OUT_IDX);
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1ts.val = PIN_SWCLK_MASK;
    GPIO.enable_w1tc.val = PIN_SWDIO_MASK;
    HBPROBE_SWD_MARKER_CLR();
    GPIO.out_w1tc.val = PIN_SWCLK_MASK;
    const uint32_t parity = (GPIO.in.val & PIN_SWDIO_MASK) ? 1U : 0U;
    GPIO.out_w1ts.val = PIN_SWCLK_MASK;

    *data = value;
    *parity_bit = parity;
    s_swd_spi_last_read_value = value;
    s_swd_spi_last_read_transform = 0U;
    s_swd_spi_read_bits_ok++;
    s_swd_spi_last_err = ESP_OK;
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
    hbprobe_dap_port_setup();
    DAP_Setup();
    hbprobe_swd_io_mode_set(HBPROBE_DEFAULT_SWD_IO_MODE, HBPROBE_DEFAULT_SWD_SPI_CLOCK_KHZ);
}

size_t hbprobe_dap_process_packet(const uint8_t *request, size_t request_len,
                                  uint8_t *response, size_t response_capacity)
{
    if (request_len == 0 || response_capacity == 0) {
        return 0;
    }

    uint32_t counts = DAP_ProcessCommand(request, response);
    size_t response_len = counts & 0xFFFFU;
    if (response_len > response_capacity) {
        response[0] = 0xFFU;
        return 1;
    }
    return response_len;
}
