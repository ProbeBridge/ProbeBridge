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
#include "esp_ldo_regulator.h"
#include "esp_private/esp_cache_private.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/cache_hal.h"
#include "hal/cache_ll.h"
#include "hal/gdma_hal.h"
#include "hal/gdma_hal_axi.h"
#include "hal/gdma_ll.h"
#include "hal/gpio_ll.h"
#include "hal/parlio_ll.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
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
#define PARLIO_RX_QUEUE_DEPTH          1U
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
    volatile uint32_t rx_fifo_overflow_count;
} parlio_counters_t;

static parlio_rx_unit_handle_t s_rx_unit;
static parlio_rx_delimiter_handle_t s_delimiter;
static void *s_dma_buffer;
static size_t s_dma_buffer_size;
static size_t s_dma_buffer_alignment;
static bool s_dma_buffer_is_internal = true;
static intr_handle_t s_parlio_rx_intr_handle;
static parlio_counters_t s_counters;
static parlio_receive_config_t s_recv_cfg;
static esp_ldo_channel_handle_t s_ldo_vo4;

static size_t align_down_size(size_t value, size_t alignment);

static void board_power_init(void)
{
    const esp_ldo_channel_config_t ldo4_config = {
        .chan_id = 4,
        .voltage_mv = 3300,
        .flags.adjustable = true,
    };

    ESP_ERROR_CHECK(esp_ldo_acquire_channel(&ldo4_config, &s_ldo_vo4));
    printf("board power: ESP_LDO_VO4 configured to 3.3V for VDDPST_5/GPIO48 domain\n");
}

static void print_config_summary(size_t soft_eof_bytes)
{
    printf("PARLIO config summary: width=%u clk_src=PLL_F160M exp_clk=%u"
           " sample_mode=internal_software_enable clk_out=%d dma_burst=%u eof_bytes=%u trans_bytes=%u\n",
           PARLIO_SAMPLE_WIDTH,
           (unsigned)PARLIO_CLK_FREQ_HZ,
           CLK_OUT_GPIO,
           PARLIO_DMA_BURST_SIZE,
           (unsigned)soft_eof_bytes,
           (unsigned)s_dma_buffer_size);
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

static void parlio_test_init(void)
{
    esp_err_t ret = allocate_dma_buffer();
    if (ret != ESP_OK) {
        printf("error: dma buffer alloc failed (%s)\n", esp_err_to_name(ret));
        abort();
    }

    size_t soft_eof_bytes = PARLIO_SOFT_EOF_BYTES_MAX;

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

    install_parlio_overflow_interrupt();

    ESP_ERROR_CHECK(parlio_rx_unit_enable(s_rx_unit, true));
    ESP_ERROR_CHECK(gpio_output_enable(CLK_OUT_GPIO));
    ESP_ERROR_CHECK(parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_delimiter, true));

    s_recv_cfg = (parlio_receive_config_t) {
        .delimiter = s_delimiter,
        .flags = {
            .partial_rx_en = 1,
            .indirect_mount = 0,
        },
    };
    ESP_ERROR_CHECK(parlio_rx_unit_receive(s_rx_unit, s_dma_buffer, s_dma_buffer_size, &s_recv_cfg));
    force_gpio48_matrix_output(PARLIO_RX_CLK_PAD_OUT_IDX);

    print_config_summary(soft_eof_bytes);
    print_buffer_summary();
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

    board_power_init();
    printf("boot ok\n");
    parlio_test_init();

    while (true) {
        vTaskDelay(portMAX_DELAY);
    }
}
