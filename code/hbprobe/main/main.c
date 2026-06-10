#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/parlio_rx.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_private/esp_cache_private.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/cache_hal.h"
#include "hal/cache_ll.h"
#include "hal/gdma_hal.h"
#include "hal/gdma_hal_axi.h"
#include "hal/gpio_ll.h"
#include "hal/gdma_ll.h"
#include "hal/parlio_ll.h"
#include "soc/gpio_struct.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_sig_map.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/interrupts.h"
#include "soc/io_mux_reg.h"
#include "soc/lp_clkrst_struct.h"
#include "soc/parl_io_reg.h"
#include "soc/parl_io_struct.h"
#include "soc/soc.h"

#define PARLIO_SAMPLE_WIDTH            16U
#define PARLIO_CLK_FREQ_HZ             40000000U
#define PARLIO_CLK_SRC                 PARLIO_CLK_SRC_PLL_F160M
#define PARLIO_DMA_BURST_SIZE          64U
#define PARLIO_RX_QUEUE_DEPTH          4U
#define PARLIO_TARGET_BUFFER_SIZE      (256U * 1024U)
#define PARLIO_MIN_BUFFER_SIZE         (32U * 1024U)
#define PARLIO_STATUS_PERIOD_MS        1000U
#define PARLIO_SOFT_EOF_BYTES_MAX      0xFFFFU
#define CLK_OUT_BIT                    (CLK_OUT_GPIO - 32)

/* Reserved for later DAPLink functions in this minimal PARLIO test firmware. */
#define RESERVED_CDC_GPIO3             GPIO_NUM_3
#define RESERVED_CDC_GPIO4             GPIO_NUM_4
#define RESERVED_SWO_GPIO              GPIO_NUM_5
#define RESERVED_T_NRST_GPIO           GPIO_NUM_6
#define RESERVED_SWCLK_GPIO            GPIO_NUM_7
#define RESERVED_SWDIO_GPIO            GPIO_NUM_8

#define LA0_GPIO                       GPIO_NUM_20
#define LA1_GPIO                       GPIO_NUM_21
#define LA2_GPIO                       GPIO_NUM_22
#define LA3_GPIO                       GPIO_NUM_23
#define LA4_GPIO                       GPIO_NUM_24
#define LA5_GPIO                       GPIO_NUM_25
#define LA6_GPIO                       GPIO_NUM_26
#define LA7_GPIO                       GPIO_NUM_27
#define LA8_GPIO                       GPIO_NUM_32
#define LA9_GPIO                       GPIO_NUM_33
#define LA10_GPIO                      GPIO_NUM_36
#define LA11_GPIO                      GPIO_NUM_37
#define LA12_GPIO                      GPIO_NUM_38
#define LA13_GPIO                      GPIO_NUM_45
#define LA14_GPIO                      GPIO_NUM_46
#define LA15_GPIO                      GPIO_NUM_47
#define CLK_OUT_GPIO                   GPIO_NUM_48

static const gpio_num_t s_data_gpios[PARLIO_SAMPLE_WIDTH] = {
    LA0_GPIO,  LA1_GPIO,  LA2_GPIO,  LA3_GPIO,
    LA4_GPIO,  LA5_GPIO,  LA6_GPIO,  LA7_GPIO,
    LA8_GPIO,  LA9_GPIO,  LA10_GPIO, LA11_GPIO,
    LA12_GPIO, LA13_GPIO, LA14_GPIO, LA15_GPIO,
};

typedef struct {
    volatile uint32_t partial_count;
    volatile uint32_t partial_bytes;
    volatile uint32_t eof_count;
    volatile uint32_t timeout_count;
    volatile uint32_t requeue_ok_count;
    volatile uint32_t requeue_fail_count;
    volatile uint32_t rx_fifo_overflow_count;
    volatile uint32_t gdma_error_count;
    volatile uint32_t gdma_desc_empty_count;
} parlio_counters_t;

static parlio_rx_unit_handle_t s_rx_unit;
static parlio_rx_delimiter_handle_t s_delimiter;
static void *s_dma_buffer;
static size_t s_dma_buffer_size;
static size_t s_dma_buffer_alignment;
static bool s_dma_buffer_is_internal = true;
static size_t s_rx_trans_size;
static size_t s_rx_trans_count;
static intr_handle_t s_parlio_rx_intr_handle;
static gdma_hal_context_t s_axi_gdma_hal;
static parlio_counters_t s_counters;
static parlio_receive_config_t s_recv_cfg;

static size_t align_down_size(size_t value, size_t alignment);
static bool IRAM_ATTR parlio_partial_receive_cb(parlio_rx_unit_handle_t rx_unit,
                                                const parlio_rx_event_data_t *edata,
                                                void *user_data)
{
    (void)rx_unit;
    (void)user_data;
    s_counters.partial_count++;
    s_counters.partial_bytes += (uint32_t)edata->recv_bytes;
    return false;
}

static bool IRAM_ATTR parlio_receive_done_cb(parlio_rx_unit_handle_t rx_unit,
                                             const parlio_rx_event_data_t *edata,
                                             void *user_data)
{
    (void)user_data;
    bool hp_task_woken = false;
    s_counters.eof_count++;
    esp_err_t ret = parlio_rx_unit_receive_from_isr(rx_unit, edata->data, s_rx_trans_size, &s_recv_cfg, &hp_task_woken);
    if (ret == ESP_OK) {
        s_counters.requeue_ok_count++;
    } else {
        s_counters.requeue_fail_count++;
    }
    return hp_task_woken;
}

static bool IRAM_ATTR parlio_timeout_cb(parlio_rx_unit_handle_t rx_unit,
                                        const parlio_rx_event_data_t *edata,
                                        void *user_data)
{
    (void)edata;
    (void)user_data;
    bool hp_task_woken = false;
    s_counters.timeout_count++;
    esp_err_t ret = parlio_rx_unit_receive_from_isr(rx_unit, s_dma_buffer, s_rx_trans_size, &s_recv_cfg, &hp_task_woken);
    if (ret == ESP_OK) {
        s_counters.requeue_ok_count++;
    } else {
        s_counters.requeue_fail_count++;
    }
    return hp_task_woken;
}

static size_t get_rx_transaction_size(void)
{
    size_t trans_size = align_down_size(PARLIO_SOFT_EOF_BYTES_MAX, s_dma_buffer_alignment);
    if (trans_size == 0 || trans_size > s_dma_buffer_size) {
        trans_size = align_down_size(s_dma_buffer_size, s_dma_buffer_alignment);
    }
    return trans_size;
}

static size_t get_rx_transaction_count(void)
{
    size_t trans_count = s_dma_buffer_size / s_rx_trans_size;
    if (trans_count == 0) {
        trans_count = 1;
    }
    if (trans_count > PARLIO_RX_QUEUE_DEPTH) {
        trans_count = PARLIO_RX_QUEUE_DEPTH;
    }
    return trans_count;
}

static void print_config_summary(size_t soft_eof_bytes)
{
    printf("PARLIO config summary: width=%u clk_src=PLL_F160M exp_clk=%u"
           " sample_mode=internal_software_enable clk_out=%d dma_burst=%u eof_bytes=%u trans_bytes=%u trans_count=%u\n",
           PARLIO_SAMPLE_WIDTH,
           (unsigned)PARLIO_CLK_FREQ_HZ,
           CLK_OUT_GPIO,
           PARLIO_DMA_BURST_SIZE,
           (unsigned)soft_eof_bytes,
           (unsigned)s_rx_trans_size,
           (unsigned)s_rx_trans_count);
}

static void IRAM_ATTR parlio_rx_overflow_isr(void *arg)
{
    (void)arg;
    uint32_t status = parlio_ll_rx_get_interrupt_status(&PARL_IO);
    if (status & PARLIO_LL_EVENT_RX_FIFO_FULL) {
        s_counters.rx_fifo_overflow_count++;
        parlio_ll_clear_interrupt_status(&PARL_IO, PARLIO_LL_EVENT_RX_FIFO_FULL);
    }
}

static void gdma_monitor_init(void)
{
    gdma_hal_config_t cfg = {
        .group_id = GDMA_LL_AXI_GROUP_START_ID,
    };
    gdma_axi_hal_init(&s_axi_gdma_hal, &cfg);
}

static void poll_gdma_errors(void)
{
    for (int chan = 0; chan < GDMA_LL_AXI_PAIRS_PER_GROUP; chan++) {
        uint32_t status = gdma_hal_read_intr_status(&s_axi_gdma_hal, chan, GDMA_CHANNEL_DIRECTION_RX, true);
        uint32_t clear_mask = 0;

        if (status & GDMA_LL_EVENT_RX_DESC_ERROR) {
            s_counters.gdma_error_count++;
            clear_mask |= GDMA_LL_EVENT_RX_DESC_ERROR;
        }
        if (status & GDMA_LL_EVENT_RX_DESC_EMPTY) {
            s_counters.gdma_desc_empty_count++;
            clear_mask |= GDMA_LL_EVENT_RX_DESC_EMPTY;
        }

        if (clear_mask) {
            gdma_hal_clear_intr(&s_axi_gdma_hal, chan, GDMA_CHANNEL_DIRECTION_RX, clear_mask);
        }
    }
}

static size_t get_dma_alignment(void)
{
    size_t alignment = cache_hal_get_cache_line_size(CACHE_LL_LEVEL_INT_MEM, CACHE_TYPE_DATA);
    if (alignment < 4) {
        alignment = 4;
    }
    return alignment;
}

static size_t align_down_size(size_t value, size_t alignment)
{
    return value & ~(alignment - 1U);
}

static esp_err_t allocate_dma_buffer(void)
{
    const uint32_t preferred_caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t generic_dma_caps = MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    const size_t alignment = get_dma_alignment();
    size_t preferred_size = PARLIO_TARGET_BUFFER_SIZE;
    void *buf = NULL;

    s_dma_buffer_alignment = alignment;

    buf = heap_caps_aligned_calloc(alignment, 1, preferred_size, preferred_caps);
    if (buf) {
        s_dma_buffer = buf;
        s_dma_buffer_size = preferred_size;
        s_dma_buffer_is_internal = true;
        return ESP_OK;
    }

    size_t largest_internal = align_down_size(heap_caps_get_largest_free_block(preferred_caps), alignment);
    if (largest_internal >= PARLIO_MIN_BUFFER_SIZE) {
        buf = heap_caps_aligned_calloc(alignment, 1, largest_internal, preferred_caps);
        if (buf) {
            s_dma_buffer = buf;
            s_dma_buffer_size = largest_internal;
            s_dma_buffer_is_internal = true;
            return ESP_OK;
        }
    }

    size_t largest_dma = align_down_size(heap_caps_get_largest_free_block(generic_dma_caps), alignment);
    if (largest_dma >= PARLIO_MIN_BUFFER_SIZE) {
        buf = heap_caps_aligned_calloc(alignment, 1, largest_dma, generic_dma_caps);
        if (buf) {
            s_dma_buffer = buf;
            s_dma_buffer_size = largest_dma;
            s_dma_buffer_is_internal = false;
            return ESP_OK;
        }
    }

    return ESP_ERR_NO_MEM;
}

static void install_parlio_overflow_interrupt(void)
{
    parlio_ll_clear_interrupt_status(&PARL_IO, UINT32_MAX);
    parlio_ll_enable_interrupt(&PARL_IO, PARLIO_LL_EVENT_RX_FIFO_FULL, true);
    ESP_ERROR_CHECK(esp_intr_alloc_intrstatus(ETS_HP_PARLIO_RX_INTR_SOURCE,
                                              ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_LOWMED,
                                              (uint32_t)parlio_ll_get_interrupt_status_reg(&PARL_IO),
                                              PARLIO_LL_EVENT_RX_FIFO_FULL,
                                              parlio_rx_overflow_isr,
                                              NULL,
                                              &s_parlio_rx_intr_handle));
}

static void print_buffer_summary(void)
{
    printf("buffer address/size: %p / %u bytes (%s, align=%u)\n",
           s_dma_buffer,
           (unsigned)s_dma_buffer_size,
           s_dma_buffer_is_internal ? "internal_dma" : "generic_dma",
           (unsigned)s_dma_buffer_alignment);
}

static void print_hw_summary(void)
{
    printf("PARLIO hw summary: clk_en=%" PRIu32 " clk_src_sel=%" PRIu32 " div_num=%" PRIu32
           " div_numr=%" PRIu32 " div_denom=%" PRIu32 " rx_start=%" PRIu32
           " smp_mode=%" PRIu32 " sw_en=%" PRIu32 " gating=%" PRIu32
           " fifo_cycles=%" PRIu32 "\n",
           (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_en,
           (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_src_sel,
           (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_div_num,
           (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl118.reg_parlio_rx_clk_div_numerator,
           (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl118.reg_parlio_rx_clk_div_denominator,
           (uint32_t)PARL_IO.rx_start_cfg.rx_start,
           (uint32_t)PARL_IO.rx_mode_cfg.rx_smp_mode_sel,
           (uint32_t)PARL_IO.rx_mode_cfg.rx_sw_en,
           (uint32_t)PARL_IO.rx_genrl_cfg.rx_gating_en,
           (uint32_t)parlio_ll_rx_get_fifo_cycle_cnt(&PARL_IO));
}

static void clkout_diag_force_open_gates(void)
{
    HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_en = 1;
    LP_AON_CLKRST.hp_clk_ctrl.hp_pad_parlio_rx_clk_en = 1;
}

static void force_gpio48_matrix_output(int out_sig_idx)
{
    /* Force GPIO48 onto the GPIO matrix output path before selecting PARLIO RX clock. */
    gpio_reset_pin(CLK_OUT_GPIO);
    gpio_set_pull_mode(CLK_OUT_GPIO, GPIO_FLOATING);
    gpio_set_drive_capability(CLK_OUT_GPIO, GPIO_DRIVE_CAP_3);

    esp_rom_gpio_connect_out_signal(CLK_OUT_GPIO, out_sig_idx, false, false);

    GPIO.func_out_sel_cfg[CLK_OUT_GPIO].oen_sel = 1;
    GPIO.enable1_w1ts.val = BIT(CLK_OUT_BIT);

    printf("GPIO48 force out: idx=%d out_sel=%u oen_sel=%u oe=%u\n",
           out_sig_idx,
           (unsigned)GPIO.func_out_sel_cfg[CLK_OUT_GPIO].out_sel,
           (unsigned)GPIO.func_out_sel_cfg[CLK_OUT_GPIO].oen_sel,
           (unsigned)((GPIO.enable1.val >> CLK_OUT_BIT) & 1U));
}

static void clkout_diag_print_regs(uint32_t matrix_index)
{
    uint32_t hp_clk_en = (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_en;
    uint32_t lp_pad_clk_en = (uint32_t)LP_AON_CLKRST.hp_clk_ctrl.hp_pad_parlio_rx_clk_en;
    uint32_t rx_clk_inv = (uint32_t)PARL_IO.rx_clk_cfg.rx_clk_o_inv;
    uint32_t rx_mode = REG_READ(PARL_IO_RX_MODE_CFG_REG);
    uint32_t rx_data = REG_READ(PARL_IO_RX_DATA_CFG_REG);
    uint32_t rx_gen = REG_READ(PARL_IO_RX_GENRL_CFG_REG);
    uint32_t rx_start = REG_READ(PARL_IO_RX_START_CFG_REG);
    uint32_t rx_clk = REG_READ(PARL_IO_RX_CLK_CFG_REG);
    uint32_t rx_st0 = REG_READ(PARL_IO_RX_ST0_REG);
    uint32_t rx_st1 = REG_READ(PARL_IO_RX_ST1_REG);
    uint32_t gpio48_sel = REG_READ(GPIO_FUNC48_OUT_SEL_CFG_REG);

    printf("clkout_diag: idx=%" PRIu32 " inv=%" PRIu32 " hp_rx_clk_en=%" PRIu32 " lp_pad_rx_clk_en=%" PRIu32
           " RX_MODE=0x%08" PRIX32 " RX_DATA=0x%08" PRIX32 " RX_GEN=0x%08" PRIX32
           " RX_START=0x%08" PRIX32 " RX_CLK=0x%08" PRIX32 " RX_ST0=0x%08" PRIX32
           " RX_ST1=0x%08" PRIX32 " GPIO48_SEL=0x%08" PRIX32 "\n",
           matrix_index,
           rx_clk_inv,
           hp_clk_en,
           lp_pad_clk_en,
           rx_mode,
           rx_data,
           rx_gen,
           rx_start,
           rx_clk,
           rx_st0,
           rx_st1,
           gpio48_sel);
}

static void parlio_test_init(void)
{
    esp_err_t ret = allocate_dma_buffer();
    if (ret != ESP_OK) {
        printf("error: dma buffer alloc failed (%s)\n", esp_err_to_name(ret));
        abort();
    }

    s_rx_trans_size = get_rx_transaction_size();
    s_rx_trans_count = get_rx_transaction_count();
    size_t soft_eof_bytes = s_rx_trans_size;

    parlio_rx_unit_config_t rx_cfg = {
        .trans_queue_depth = PARLIO_RX_QUEUE_DEPTH,
        .max_recv_size = s_dma_buffer_size,
        .dma_burst_size = PARLIO_DMA_BURST_SIZE,
        .data_width = PARLIO_SAMPLE_WIDTH,
        .clk_src = PARLIO_CLK_SRC,
        .ext_clk_freq_hz = 0,
        .exp_clk_freq_hz = PARLIO_CLK_FREQ_HZ,
        .clk_in_gpio_num = GPIO_NUM_NC,
        .clk_out_gpio_num = CLK_OUT_GPIO,
        .valid_gpio_num = GPIO_NUM_NC,
        .flags = {
            /* TRM/LL: rx_genrl_cfg.rx_gating_en = 0 keeps clock ungated when using internal CLK_OUT. */
            .clk_gate_en = 0,
        },
    };
    memcpy(rx_cfg.data_gpio_nums, s_data_gpios, sizeof(s_data_gpios));

    /* TRM/LL mapping:
     * - HP_SYS_CLKRST.peri_clk_ctrl117/118: selected by parlio_new_rx_unit() via parlio_ll_rx_set_clock_source()
     *   and parlio_ll_rx_set_clock_div() for PLL_F160M / 40 MHz.
     * - PARL_IO.rx_data_cfg.rx_bus_wid_sel: configured by the driver from data_width = 16.
     * - PARL_IO.rx_mode_cfg.rx_smp_mode_sel = 2 and rx_sw_en: driven by soft delimiter start/stop.
     * - GPIO48 CLK_OUT: routed by the driver using soc_parlio_signals[].rx_units[].clk_out_sig.
     */
    ESP_ERROR_CHECK(parlio_new_rx_unit(&rx_cfg, &s_rx_unit));
    ESP_ERROR_CHECK(gpio_output_enable(CLK_OUT_GPIO));

    parlio_rx_soft_delimiter_config_t deli_cfg = {
        .sample_edge = PARLIO_SAMPLE_EDGE_POS,
        .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .eof_data_len = soft_eof_bytes,
        .timeout_ticks = 0,
    };
    ESP_ERROR_CHECK(parlio_new_rx_soft_delimiter(&deli_cfg, &s_delimiter));

    parlio_rx_event_callbacks_t cbs = {
        .on_partial_receive = parlio_partial_receive_cb,
        .on_receive_done = parlio_receive_done_cb,
        .on_timeout = parlio_timeout_cb,
    };
    ESP_ERROR_CHECK(parlio_rx_unit_register_event_callbacks(s_rx_unit, &cbs, NULL));

    install_parlio_overflow_interrupt();

    ESP_ERROR_CHECK(parlio_rx_unit_enable(s_rx_unit, true));
    ESP_ERROR_CHECK(gpio_output_enable(CLK_OUT_GPIO));
    ESP_ERROR_CHECK(parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_delimiter, true));

    s_recv_cfg = (parlio_receive_config_t) {
        .delimiter = s_delimiter,
        .flags = {
            .partial_rx_en = 0,
            .indirect_mount = 0,
        },
    };
    for (size_t i = 0; i < s_rx_trans_count; i++) {
        uint8_t *trans_buf = (uint8_t *)s_dma_buffer + (i * s_rx_trans_size);
        ESP_ERROR_CHECK(parlio_rx_unit_receive(s_rx_unit, trans_buf, s_rx_trans_size, &s_recv_cfg));
    }
    force_gpio48_matrix_output(PARLIO_RX_CLK_PAD_OUT_IDX);

    print_config_summary(soft_eof_bytes);
    print_buffer_summary();
    print_hw_summary();
    clkout_diag_force_open_gates();
    clkout_diag_print_regs(PARLIO_RX_CLK_PAD_OUT_IDX);
}

void app_main(void)
{
    /* Keep reserved pin macros visible to the compiler in this minimal build. */
    (void)RESERVED_CDC_GPIO3;
    (void)RESERVED_CDC_GPIO4;
    (void)RESERVED_SWO_GPIO;
    (void)RESERVED_T_NRST_GPIO;
    (void)RESERVED_SWCLK_GPIO;
    (void)RESERVED_SWDIO_GPIO;

    printf("boot ok\n");
    gdma_monitor_init();
    parlio_test_init();

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(PARLIO_STATUS_PERIOD_MS));
        poll_gdma_errors();
        clkout_diag_force_open_gates();
        uint32_t fifo_cycles = parlio_ll_rx_get_fifo_cycle_cnt(&PARL_IO);
        uint32_t clk_en = (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_en;
        uint32_t clk_src_sel = (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_src_sel;
        uint32_t div_num = (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_div_num;
        uint32_t div_numr = (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl118.reg_parlio_rx_clk_div_numerator;
        uint32_t div_denom = (uint32_t)HP_SYS_CLKRST.peri_clk_ctrl118.reg_parlio_rx_clk_div_denominator;
        uint32_t rx_start = (uint32_t)PARL_IO.rx_start_cfg.rx_start;
        uint32_t smp_mode = (uint32_t)PARL_IO.rx_mode_cfg.rx_smp_mode_sel;
        uint32_t sw_en = (uint32_t)PARL_IO.rx_mode_cfg.rx_sw_en;
        printf("status: partial=%" PRIu32 " partial_bytes=%" PRIu32 " eof=%" PRIu32
               " timeout=%" PRIu32 " requeue_ok=%" PRIu32 " requeue_fail=%" PRIu32
               " rx_fifo_overflow=%" PRIu32
               " gdma_err=%" PRIu32 " gdma_desc_empty=%" PRIu32
               " fifo_cycles=%" PRIu32
               " clk_en=%" PRIu32 " clk_src=%" PRIu32 " div=%" PRIu32 "/%" PRIu32 "/%" PRIu32
               " rx_start=%" PRIu32 " smp_mode=%" PRIu32 " sw_en=%" PRIu32 "\n",
               s_counters.partial_count,
               s_counters.partial_bytes,
               s_counters.eof_count,
               s_counters.timeout_count,
               s_counters.requeue_ok_count,
               s_counters.requeue_fail_count,
               s_counters.rx_fifo_overflow_count,
               s_counters.gdma_error_count,
               s_counters.gdma_desc_empty_count,
               fifo_cycles,
               clk_en,
               clk_src_sel,
               div_num,
               div_numr,
               div_denom,
               rx_start,
               smp_mode,
               sw_en);
        clkout_diag_print_regs(PARLIO_RX_CLK_PAD_OUT_IDX);
    }
}
