#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_cpu.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_ldo_regulator.h"
#include "esp_private/gdma.h"
#include "esp_private/gdma_link.h"
#include "esp_rom_sys.h"
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/axi_dma_ll.h"
#include "hal/spi_ll.h"
#include "soc/gpio_pins.h"
#include "soc/axi_dma_struct.h"
#include "soc/spi_reg.h"
#include "soc/spi_struct.h"
#include "soc/spi_periph.h"

#if SOC_SPI_SCT_SUPPORTED
#include "esp_private/spi_master_internal.h"
#endif

#define QSPI_HOST               SPI2_HOST
#define QSPI_CLOCK_HZ           (80 * 1000 * 1000)
#define QSPI_HW_MAX_BYTES       ((SPI_MS_DATA_BITLEN / 8U) & ~0x3U)
#define QSPI_SEGMENT_BYTES      QSPI_HW_MAX_BYTES
#define QSPI_SCT_SEGMENTS       128U
#define QSPI_BUFFER_256K        (256U * 1024U)
#define QSPI_BUFFER_128K        (128U * 1024U)
#define QSPI_BUFFER_64K         (64U * 1024U)
#define RAW_SCT_SEGMENT_BYTES   32764U
#define RAW_SCT_SEGMENTS        2U
#define RAW_SCT_CONF_WORDS      15U
#define RAW_SCT_CONF_BYTES      (RAW_SCT_CONF_WORDS * sizeof(uint32_t))
#define RAW_SCT_CONF_RING_BYTES (RAW_SCT_SEGMENTS * RAW_SCT_CONF_BYTES)
#define RAW_SCT_CONF_RING_SYNC_BYTES (((RAW_SCT_CONF_RING_BYTES + 63U) / 64U) * 64U)
#define RAW_SCT_CONF_BITLEN     0U
#define RAW_SCT_MAGIC           0x2U
#define RAW_SCT_BITMAP_REGS     0x3FFFU
#define RAW_SCT_RX_DESC_PER_SEG ((RAW_SCT_SEGMENT_BYTES + 4091U) / 4092U)

#define QSPI_CS_GPIO            GPIO_NUM_28
#define QSPI_CLK_GPIO           GPIO_NUM_32
#define QSPI_IO0_GPIO           GPIO_NUM_30
#define QSPI_IO1_GPIO           GPIO_NUM_31
#define QSPI_IO2_GPIO           GPIO_NUM_29
#define QSPI_IO3_GPIO           GPIO_NUM_33
#define MARKER_GPIO             GPIO_NUM_48

static spi_device_handle_t s_spi_dev;
static uint8_t *s_rx_buffer;
static size_t s_rx_buffer_size;
static esp_ldo_channel_handle_t s_ldo_vo4;
static gdma_channel_handle_t s_raw_tx_dma;
static gdma_channel_handle_t s_raw_rx_dma;
static gdma_link_list_handle_t s_raw_tx_link;
static gdma_link_list_handle_t s_raw_rx_link;
static uint32_t *s_raw_conf_ring;
static uint8_t *s_raw_rx_ring_buffer;
static uint32_t s_raw_clock_reg_val;
static int s_raw_actual_clock_khz;
static int s_raw_tx_dma_group = -1;
static int s_raw_tx_dma_channel = -1;
static int s_raw_rx_dma_group = -1;
static int s_raw_rx_dma_channel = -1;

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

static void marker_init(void)
{
    ESP_ERROR_CHECK(gpio_reset_pin(MARKER_GPIO));
    ESP_ERROR_CHECK(gpio_set_direction(MARKER_GPIO, GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_drive_capability(MARKER_GPIO, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_level(MARKER_GPIO, 0));
}

static void qspi_data_pull_init(void)
{
    const gpio_num_t data_pins[] = {
        QSPI_IO0_GPIO,
        QSPI_IO1_GPIO,
        QSPI_IO2_GPIO,
        QSPI_IO3_GPIO,
    };

    for (size_t i = 0; i < sizeof(data_pins) / sizeof(data_pins[0]); i++) {
        ESP_ERROR_CHECK(gpio_reset_pin(data_pins[i]));
        ESP_ERROR_CHECK(gpio_set_pull_mode(data_pins[i], GPIO_PULLDOWN_ONLY));
    }
}

static void allocate_rx_buffer(void)
{
    const size_t candidates[] = {
        QSPI_BUFFER_256K,
        QSPI_BUFFER_128K,
        QSPI_BUFFER_64K,
    };

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        size_t alloc_size = candidates[i];
        if (alloc_size > QSPI_HW_MAX_BYTES) {
            alloc_size = QSPI_HW_MAX_BYTES;
        }
        uint8_t *buf = heap_caps_malloc(alloc_size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (buf) {
            s_rx_buffer = buf;
            s_rx_buffer_size = alloc_size;
            memset(s_rx_buffer, 0, s_rx_buffer_size);
            return;
        }
    }

    printf("error: no DMA internal RX buffer available\n");
    abort();
}

static void init_qspi_bus(void)
{
    spi_bus_config_t bus_cfg = {
        .data0_io_num = QSPI_IO0_GPIO,
        .data1_io_num = QSPI_IO1_GPIO,
        .sclk_io_num = QSPI_CLK_GPIO,
        .data2_io_num = QSPI_IO2_GPIO,
        .data3_io_num = QSPI_IO3_GPIO,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .data_io_default_level = false,
        .max_transfer_sz = (int)s_rx_buffer_size,
        .flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD,
        .isr_cpu_id = ESP_INTR_CPU_AFFINITY_AUTO,
        .intr_flags = 0,
    };

    spi_device_interface_config_t dev_cfg = {
        .command_bits = 0,
        .address_bits = 0,
        .dummy_bits = 0,
        .mode = 0,
        .clock_source = SPI_CLK_SRC_DEFAULT,
        .clock_speed_hz = QSPI_CLOCK_HZ,
        .input_delay_ns = 0,
        .sample_point = SPI_SAMPLING_POINT_PHASE_0,
        .spics_io_num = QSPI_CS_GPIO,
        .flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY,
        .queue_size = 2,
        .pre_cb = NULL,
        .post_cb = NULL,
    };

    ESP_ERROR_CHECK(spi_bus_initialize(QSPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO));
    ESP_ERROR_CHECK(spi_bus_add_device(QSPI_HOST, &dev_cfg, &s_spi_dev));
}

static void dump_pin_configuration(void)
{
    uint64_t mask = 0;

    mask |= BIT64(QSPI_CS_GPIO);
    mask |= BIT64(QSPI_CLK_GPIO);
    mask |= BIT64(QSPI_IO0_GPIO);
    mask |= BIT64(QSPI_IO1_GPIO);
    mask |= BIT64(QSPI_IO2_GPIO);
    mask |= BIT64(QSPI_IO3_GPIO);
    mask |= BIT64(MARKER_GPIO);

    ESP_ERROR_CHECK(gpio_dump_io_configuration(stdout, mask));
}

static int get_actual_clock_khz(void)
{
    int actual_freq_khz = 0;
    if (spi_device_get_actual_freq(s_spi_dev, &actual_freq_khz) != ESP_OK) {
        actual_freq_khz = 0;
    }
    return actual_freq_khz;
}

static void run_single_80mhz(void)
{
    spi_transaction_t trans = {
        .flags = SPI_TRANS_MODE_QIO,
        .cmd = 0,
        .addr = 0,
        .length = 0,
        .rxlength = s_rx_buffer_size * 8U,
        .tx_buffer = NULL,
        .rx_buffer = s_rx_buffer,
    };

    printf("mode=single_80mhz actual_clock_khz=%d segment_bytes=%u total_bytes=%u start\n",
           get_actual_clock_khz(),
           (unsigned)s_rx_buffer_size,
           (unsigned)s_rx_buffer_size);

    memset(s_rx_buffer, 0, s_rx_buffer_size);
    uint32_t start_ccount = esp_cpu_get_cycle_count();
    esp_err_t ret = spi_device_polling_transmit(s_spi_dev, &trans);
    uint32_t end_ccount = esp_cpu_get_cycle_count();

    uint32_t duration_us = (end_ccount - start_ccount) / esp_rom_get_cpu_ticks_per_us();
    printf("mode=single_80mhz result=%s duration_us=%" PRIu32 " bytes=%u actual_clock_khz=%d\n",
           esp_err_to_name(ret),
           duration_us,
           (unsigned)s_rx_buffer_size,
           get_actual_clock_khz());
}

static void run_sct128_80mhz(void)
{
#if SOC_SPI_SCT_SUPPORTED
    spi_multi_transaction_t *segments = heap_caps_calloc(QSPI_SCT_SEGMENTS,
                                                         sizeof(spi_multi_transaction_t),
                                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!segments) {
        printf("mode=sct128_80mhz result=ESP_ERR_NO_MEM allocating segment descriptors\n");
        return;
    }

    for (uint32_t i = 0; i < QSPI_SCT_SEGMENTS; i++) {
        segments[i].base.flags = SPI_TRANS_MODE_QIO;
        segments[i].base.rxlength = QSPI_SEGMENT_BYTES * 8U;
        segments[i].base.rx_buffer = s_rx_buffer;
        segments[i].sct_gap_len = 0;
    }

    esp_err_t ret = spi_bus_multi_trans_mode_enable(s_spi_dev, true);
    if (ret != ESP_OK) {
        printf("mode=sct128_80mhz result=%s at=multi_trans_enable actual_clock_khz=%d\n",
               esp_err_to_name(ret), get_actual_clock_khz());
        free(segments);
        return;
    }

    printf("mode=sct128_80mhz actual_clock_khz=%d segment_bytes=%u total_bytes=%u start\n",
           get_actual_clock_khz(),
           (unsigned)QSPI_SEGMENT_BYTES,
           (unsigned)(QSPI_SEGMENT_BYTES * QSPI_SCT_SEGMENTS));

    spi_multi_transaction_t *ret_segments = NULL;
    gpio_set_level(MARKER_GPIO, 1);
    uint32_t start_ccount = esp_cpu_get_cycle_count();
    ret = spi_device_queue_multi_trans(s_spi_dev, segments, QSPI_SCT_SEGMENTS, portMAX_DELAY);
    if (ret == ESP_OK) {
        ret = spi_device_get_multi_trans_result(s_spi_dev, &ret_segments, portMAX_DELAY);
    }
    uint32_t end_ccount = esp_cpu_get_cycle_count();
    gpio_set_level(MARKER_GPIO, 0);

    uint32_t duration_us = (end_ccount - start_ccount) / esp_rom_get_cpu_ticks_per_us();
    printf("mode=sct128_80mhz result=%s duration_us=%" PRIu32
           " segment_bytes=%u total_bytes=%u ret_match=%u actual_clock_khz=%d\n",
           esp_err_to_name(ret),
           duration_us,
           (unsigned)QSPI_SEGMENT_BYTES,
           (unsigned)(QSPI_SEGMENT_BYTES * QSPI_SCT_SEGMENTS),
           (unsigned)(ret_segments == segments),
           get_actual_clock_khz());

    esp_err_t dis_ret = spi_bus_multi_trans_mode_enable(s_spi_dev, false);
    printf("mode=sct128_80mhz disable_result=%s\n", esp_err_to_name(dis_ret));
    free(segments);
#else
    printf("mode=sct128_80mhz result=ESP_ERR_NOT_SUPPORTED reason=SOC_SPI_SCT_SUPPORTED_is_0\n");
#endif
}

static void raw_qspi_gpio_init(void)
{
    const spi_signal_conn_t *sig = &spi_periph_signal[QSPI_HOST];
    const struct {
        gpio_num_t gpio;
        int out_sig;
        int in_sig;
        bool output_en;
        bool input_en;
    } pins[] = {
        {QSPI_CS_GPIO,  sig->spics_out[0], sig->spics_in,  true,  true},
        {QSPI_CLK_GPIO, sig->spiclk_out,   sig->spiclk_in, true,  false},
        {QSPI_IO0_GPIO, sig->spid_out,     sig->spid_in,   true,  true},
        {QSPI_IO1_GPIO, sig->spiq_out,     sig->spiq_in,   true,  true},
        {QSPI_IO2_GPIO, sig->spiwp_out,    sig->spiwp_in,  true,  true},
        {QSPI_IO3_GPIO, sig->spihd_out,    sig->spihd_in,  true,  true},
    };

    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        ESP_ERROR_CHECK(gpio_reset_pin(pins[i].gpio));
        ESP_ERROR_CHECK(gpio_set_pull_mode(pins[i].gpio, GPIO_PULLDOWN_ONLY));
        ESP_ERROR_CHECK(gpio_set_drive_capability(pins[i].gpio, GPIO_DRIVE_CAP_3));
        if (pins[i].output_en) {
            esp_rom_gpio_connect_out_signal(pins[i].gpio, pins[i].out_sig, false, false);
        }
        if (pins[i].input_en) {
            esp_rom_gpio_connect_in_signal(pins[i].gpio, pins[i].in_sig, false);
        }
    }

    esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT, sig->spics_in, false);
}

static void raw_conf_init_one(uint32_t *conf, bool continue_next)
{
    spi_dev_t *hw = &GPSPI2;

    conf[0] = (RAW_SCT_MAGIC << 28) | RAW_SCT_BITMAP_REGS;
    conf[1] = hw->addr.usr_addr_value;
    conf[2] = hw->ctrl.val;
    conf[3] = hw->clock.val;
    conf[4] = hw->user.val;
    conf[5] = hw->user1.val;
    conf[6] = hw->user2.val;
    conf[7] = hw->ms_dlen.val;
    conf[8] = hw->misc.val;
    conf[9] = hw->din_mode.val;
    conf[10] = hw->din_num.val;
    conf[11] = hw->dout_mode.val;
    conf[12] = hw->dma_conf.val;
    conf[13] = hw->dma_int_ena.val;
    conf[14] = hw->dma_int_clr.val;

    spi_ctrl_reg_t ctrl = {.val = conf[2]};
    ctrl.fread_dual = 0;
    ctrl.fread_quad = 1;
    ctrl.fread_oct = 0;
    ctrl.fcmd_dual = 0;
    ctrl.fcmd_quad = 0;
    ctrl.fcmd_oct = 0;
    ctrl.faddr_dual = 0;
    ctrl.faddr_quad = 0;
    ctrl.faddr_oct = 0;
    conf[2] = ctrl.val;

    spi_user_reg_t user = {.val = conf[4]};
    user.cs_hold = 0;
    user.cs_setup = 0;
    user.fwrite_dual = 0;
    user.fwrite_quad = 1;
    user.fwrite_oct = 0;
    user.usr_conf_nxt = continue_next ? 1 : 0;
    user.sio = 0;
    user.usr_mosi = 0;
    user.usr_miso = 1;
    user.usr_dummy = 0;
    user.usr_addr = 0;
    user.usr_command = 0;
    conf[4] = user.val;

    spi_user1_reg_t user1 = {.val = conf[5]};
    user1.cs_setup_time = 0;
    user1.cs_hold_time = 0;
    user1.mst_wfull_err_end_en = 0;
    user1.usr_addr_bitlen = 0;
    conf[5] = user1.val;

    spi_user2_reg_t user2 = {.val = conf[6]};
    user2.usr_command_value = 0;
    user2.usr_command_bitlen = 0;
    conf[6] = user2.val;

    spi_ms_dlen_reg_t ms_dlen = {.val = conf[7]};
    ms_dlen.ms_data_bitlen = RAW_SCT_SEGMENT_BYTES * 8U - 1U;
    conf[7] = ms_dlen.val;

    spi_misc_reg_t misc = {.val = conf[8]};
    misc.cs0_dis = 0;
    misc.cs1_dis = 1;
    misc.cs2_dis = 1;
    misc.cs3_dis = 1;
    misc.cs4_dis = 1;
    misc.cs5_dis = 1;
    misc.ck_dis = 0;
    misc.master_cs_pol = 0;
    misc.cs_keep_active = 0;
    conf[8] = misc.val;

    spi_dma_conf_reg_t dma_conf = {.val = conf[12]};
    dma_conf.dma_rx_ena = 1;
    // TRM 43.5.9.5: TX data after each CONF buffer is optional. Match the
    // IDF SCT formatter for RX-only segments: keep MOSI disabled and clear
    // the per-segment data-phase TX DMA enable.
    dma_conf.dma_tx_ena = 0;
    dma_conf.rx_eof_en = 0;
    conf[12] = dma_conf.val;

    spi_dma_int_reg_t dma_int_ena = {.val = conf[13]};
    dma_int_ena.dma_seg_trans_done_int = 1;
    conf[13] = dma_int_ena.val;

    spi_dma_int_reg_t dma_int_clr = {.val = conf[14]};
    dma_int_clr.val = UINT32_MAX;
    conf[14] = dma_int_clr.val;
}

static esp_err_t raw_conf_ring_alloc(void)
{
    s_raw_conf_ring = heap_caps_aligned_calloc(64, 1, RAW_SCT_CONF_RING_SYNC_BYTES,
                                               MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_raw_conf_ring) {
        return ESP_ERR_NO_MEM;
    }

    for (uint32_t i = 0; i < RAW_SCT_SEGMENTS; i++) {
        raw_conf_init_one(&s_raw_conf_ring[i * RAW_SCT_CONF_WORDS], i != (RAW_SCT_SEGMENTS - 1U));
    }
    return esp_cache_msync(s_raw_conf_ring, RAW_SCT_CONF_RING_SYNC_BYTES,
                           ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

static esp_err_t raw_gdma_init(void)
{
    gdma_channel_alloc_config_t alloc_config = {};
    gdma_transfer_config_t trans_cfg = {
        .max_data_burst_size = 32,
        .access_ext_mem = false,
    };
    ESP_RETURN_ON_ERROR(gdma_new_axi_channel(&alloc_config, &s_raw_tx_dma, NULL), "raw_qspi", "alloc tx gdma");
    ESP_RETURN_ON_ERROR(gdma_new_axi_channel(&alloc_config, NULL, &s_raw_rx_dma), "raw_qspi", "alloc rx gdma");
    ESP_RETURN_ON_ERROR(gdma_connect(s_raw_tx_dma, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_SPI, 2)), "raw_qspi", "connect tx");
    ESP_RETURN_ON_ERROR(gdma_connect(s_raw_rx_dma, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_SPI, 2)), "raw_qspi", "connect rx");
    gdma_strategy_config_t tx_strategy = {
        .owner_check = false,
        .auto_update_desc = false,
        .eof_till_data_popped = true,
    };
    gdma_strategy_config_t rx_strategy = {
        .owner_check = false,
        .auto_update_desc = true,
    };
    ESP_RETURN_ON_ERROR(gdma_apply_strategy(s_raw_tx_dma, &tx_strategy), "raw_qspi", "tx strategy");
    ESP_RETURN_ON_ERROR(gdma_apply_strategy(s_raw_rx_dma, &rx_strategy), "raw_qspi", "rx strategy");
    ESP_RETURN_ON_ERROR(gdma_config_transfer(s_raw_tx_dma, &trans_cfg), "raw_qspi", "tx transfer cfg");
    ESP_RETURN_ON_ERROR(gdma_config_transfer(s_raw_rx_dma, &trans_cfg), "raw_qspi", "rx transfer cfg");
    ESP_RETURN_ON_ERROR(gdma_get_group_channel_id(s_raw_tx_dma, &s_raw_tx_dma_group, &s_raw_tx_dma_channel),
                        "raw_qspi", "tx channel id");
    ESP_RETURN_ON_ERROR(gdma_get_group_channel_id(s_raw_rx_dma, &s_raw_rx_dma_group, &s_raw_rx_dma_channel),
                        "raw_qspi", "rx channel id");

    s_raw_rx_ring_buffer = heap_caps_aligned_calloc(4, RAW_SCT_SEGMENTS, RAW_SCT_SEGMENT_BYTES,
                                                    MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(s_raw_rx_ring_buffer, ESP_ERR_NO_MEM, "raw_qspi", "alloc rx ring buffer");

    gdma_link_list_config_t tx_link_cfg = {
        .num_items = RAW_SCT_SEGMENTS,
        .item_alignment = 16,
    };
    gdma_link_list_config_t rx_link_cfg = {
        .num_items = RAW_SCT_SEGMENTS * RAW_SCT_RX_DESC_PER_SEG,
        .item_alignment = 16,
    };
    ESP_RETURN_ON_ERROR(gdma_new_link_list(&tx_link_cfg, &s_raw_tx_link), "raw_qspi", "new tx link");
    ESP_RETURN_ON_ERROR(gdma_new_link_list(&rx_link_cfg, &s_raw_rx_link), "raw_qspi", "new rx link");

    gdma_buffer_mount_config_t tx_mounts[RAW_SCT_SEGMENTS] = {};
    gdma_buffer_mount_config_t rx_mounts[RAW_SCT_SEGMENTS] = {};
    for (uint32_t i = 0; i < RAW_SCT_SEGMENTS; i++) {
        tx_mounts[i].buffer = &s_raw_conf_ring[i * RAW_SCT_CONF_WORDS];
        tx_mounts[i].buffer_alignment = 4;
        tx_mounts[i].length = RAW_SCT_CONF_BYTES;
        tx_mounts[i].flags.mark_eof = 1;
        tx_mounts[i].flags.mark_final = (i == RAW_SCT_SEGMENTS - 1U) ? GDMA_FINAL_LINK_TO_NULL : GDMA_FINAL_LINK_TO_DEFAULT;

        rx_mounts[i].buffer = &s_raw_rx_ring_buffer[i * RAW_SCT_SEGMENT_BYTES];
        rx_mounts[i].buffer_alignment = 4;
        rx_mounts[i].length = RAW_SCT_SEGMENT_BYTES;
        rx_mounts[i].flags.mark_eof = 1;
        rx_mounts[i].flags.mark_final = (i == RAW_SCT_SEGMENTS - 1U) ? GDMA_FINAL_LINK_TO_NULL : GDMA_FINAL_LINK_TO_DEFAULT;
    }

    int end_idx = 0;
    ESP_RETURN_ON_ERROR(gdma_link_mount_buffers(s_raw_tx_link, 0, tx_mounts, RAW_SCT_SEGMENTS, &end_idx),
                        "raw_qspi", "mount tx");
    ESP_RETURN_ON_ERROR(gdma_link_mount_buffers(s_raw_rx_link, 0, rx_mounts, RAW_SCT_SEGMENTS, &end_idx),
                        "raw_qspi", "mount rx");
    return ESP_OK;
}

static void raw_spi_prepare_registers(uint32_t clock_reg_val)
{
    spi_dev_t *hw = &GPSPI2;

    _spi_ll_enable_bus_clock(QSPI_HOST, true);
    _spi_ll_enable_clock(QSPI_HOST, true);

    hw->slave.slave_mode = 0;
    hw->slave.dma_seg_magic_value = RAW_SCT_MAGIC;
    hw->slave.usr_conf = 0;
    // TRM 43.5.9.5: SPI_CONF_BITLEN controls CONF-state CS high time.
    // Start with a nonzero conservative value; reduce after SCT starts reliably.
    hw->cmd.conf_bitlen = RAW_SCT_CONF_BITLEN;
    hw->clock.val = clock_reg_val;

    hw->user.usr_command = 0;
    hw->user.usr_addr = 0;
    hw->user.usr_dummy = 0;
    hw->user.usr_mosi = 0;
    hw->user.usr_miso = 1;
    hw->user.usr_conf_nxt = 1;
    hw->user.fwrite_dual = 0;
    hw->user.fwrite_quad = 1;
    hw->user.fwrite_oct = 0;
    hw->user1.mst_wfull_err_end_en = 0;
    hw->ctrl.fread_dual = 0;
    hw->ctrl.fread_quad = 1;
    hw->ctrl.fread_oct = 0;
    hw->ms_dlen.ms_data_bitlen = RAW_SCT_SEGMENT_BYTES * 8U - 1U;
    hw->dma_conf.rx_eof_en = 0;
    hw->dma_conf.dma_rx_ena = 1;
    hw->dma_conf.dma_tx_ena = 0;
    hw->dma_int_clr.val = UINT32_MAX;
    hw->dma_int_ena.val = 0;
    hw->dma_int_ena.dma_seg_trans_done_int = 1;

    hw->cmd.update = 1;
    while (hw->cmd.update) {
    }
}

static void raw_spi_reset_afifo_before_start(spi_dev_t *hw)
{
    // TRM 43.5.9.5 step 15: reset DMA TX AFIFO, BUF TX AFIFO, and RX AFIFO
    // after DMA links are started and before SPI_USR starts the transfer.
    hw->dma_conf.dma_afifo_rst = 1;
    hw->dma_conf.buf_afifo_rst = 1;
    hw->dma_conf.rx_afifo_rst = 1;
    hw->dma_conf.dma_afifo_rst = 0;
    hw->dma_conf.buf_afifo_rst = 0;
    hw->dma_conf.rx_afifo_rst = 0;
}

static uint32_t raw_count_dma_owned(gdma_link_list_handle_t link, uint32_t count)
{
    uint32_t dma_owned = 0;

    for (uint32_t i = 0; i < count; i++) {
        gdma_lli_owner_t owner = GDMA_LLI_OWNER_CPU;
        if (gdma_link_get_owner(link, (int)i, &owner) == ESP_OK && owner == GDMA_LLI_OWNER_DMA) {
            dma_owned++;
        }
    }

    return dma_owned;
}

static void raw_dump_axi_dma_state(void)
{
    if (s_raw_tx_dma_channel < 0 || s_raw_rx_dma_channel < 0) {
        return;
    }

    volatile axi_dma_out_reg_t *tx = &AXI_DMA.out[s_raw_tx_dma_channel];
    volatile axi_dma_in_reg_t *rx = &AXI_DMA.in[s_raw_rx_dma_channel];

    printf("axi_dma tx_ch=%d rx_ch=%d tx_raw=0x%08" PRIx32 " tx_conf0=0x%08" PRIx32
           " tx_conf1=0x%08" PRIx32 " tx_fifo=0x%08" PRIx32
           " tx_link1=0x%08" PRIx32 " tx_link2=0x%08" PRIx32
           " tx_state=0x%08" PRIx32 " tx_eof_desc=0x%08" PRIx32
           " tx_dscr=0x%08" PRIx32 " tx_bf0=0x%08" PRIx32 " tx_bf1=0x%08" PRIx32
           " rx_raw=0x%08" PRIx32 " rx_conf0=0x%08" PRIx32 " rx_conf1=0x%08" PRIx32
           " rx_fifo=0x%08" PRIx32 " rx_link1=0x%08" PRIx32 " rx_link2=0x%08" PRIx32
           " rx_state=0x%08" PRIx32 " rx_eof_desc=0x%08" PRIx32
           " rx_dscr=0x%08" PRIx32 " rx_bf0=0x%08" PRIx32 " rx_bf1=0x%08" PRIx32 "\n",
           s_raw_tx_dma_channel,
           s_raw_rx_dma_channel,
           tx->intr.raw.val,
           tx->conf.out_conf0.val,
           tx->conf.out_conf1.val,
           tx->conf.outfifo_status.val,
           tx->conf.out_link1.val,
           tx->conf.out_link2.val,
           tx->conf.out_state.val,
           tx->conf.out_eof_des_addr.val,
           tx->conf.out_dscr.val,
           tx->conf.out_dscr_bf0.val,
           tx->conf.out_dscr_bf1.val,
           rx->intr.raw.val,
           rx->conf.in_conf0.val,
           rx->conf.in_conf1.val,
           rx->conf.infifo_status.val,
           rx->conf.in_link1.val,
           rx->conf.in_link2.val,
           rx->conf.in_state.val,
           rx->conf.in_suc_eof_des_addr.val,
           rx->conf.in_dscr.val,
           rx->conf.in_dscr_bf0.val,
           rx->conf.in_dscr_bf1.val);
}

static void run_raw_ring_80mhz(void)
{
    s_raw_clock_reg_val = GPSPI2.clock.val;
    s_raw_actual_clock_khz = get_actual_clock_khz();
    printf("mode=raw_ring_80mhz phase=release_spi_driver driver_actual_clock_khz=%d driver_clock_reg=0x%08" PRIx32 "\n",
           s_raw_actual_clock_khz,
           s_raw_clock_reg_val);
    ESP_ERROR_CHECK(spi_bus_remove_device(s_spi_dev));
    s_spi_dev = NULL;
    ESP_ERROR_CHECK(spi_bus_free(QSPI_HOST));

    raw_qspi_gpio_init();
    raw_spi_prepare_registers(s_raw_clock_reg_val);
    ESP_ERROR_CHECK(raw_conf_ring_alloc());
    ESP_ERROR_CHECK(raw_gdma_init());

    spi_dev_t *hw = &GPSPI2;
    ESP_ERROR_CHECK(gdma_reset(s_raw_tx_dma));
    ESP_ERROR_CHECK(gdma_reset(s_raw_rx_dma));
    spi_ll_infifo_full_clr(hw);
    spi_ll_dma_rx_enable(hw, true);
    ESP_ERROR_CHECK(gdma_start(s_raw_rx_dma, gdma_link_get_head_addr(s_raw_rx_link)));
    spi_ll_outfifo_empty_clr(hw);
    spi_ll_dma_tx_enable(hw, true);
    ESP_ERROR_CHECK(gdma_start(s_raw_tx_dma, gdma_link_get_head_addr(s_raw_tx_link)));
    // TRM 43.5.9.5 step 12: enable CONF state after TX/RX DMA links are active.
    hw->slave.usr_conf = 1;
    raw_spi_reset_afifo_before_start(hw);

    printf("mode=raw_ring_80mhz actual_clock_khz=%d segment_bytes=%u ring_segments=%u"
           " tx_desc=%u rx_desc=%u conf_bytes=%u magic=%u conf0=0x%08" PRIx32
           " conf3=0x%08" PRIx32 " conf4=0x%08" PRIx32 " conf12=0x%08" PRIx32
           " conf13=0x%08" PRIx32 " conf14=0x%08" PRIx32
           " slave=0x%08" PRIx32 " cmd=0x%08" PRIx32 " dma_conf=0x%08" PRIx32
           " tx_head=0x%08" PRIxPTR " rx_head=0x%08" PRIxPTR
           " tx_dma_g=%d tx_dma_ch=%d rx_dma_g=%d rx_dma_ch=%d start_infinite\n",
           s_raw_actual_clock_khz,
           (unsigned)RAW_SCT_SEGMENT_BYTES,
           (unsigned)RAW_SCT_SEGMENTS,
           (unsigned)RAW_SCT_SEGMENTS,
           (unsigned)(RAW_SCT_SEGMENTS * RAW_SCT_RX_DESC_PER_SEG),
           (unsigned)RAW_SCT_CONF_BYTES,
           (unsigned)RAW_SCT_MAGIC,
           s_raw_conf_ring[0],
           s_raw_conf_ring[3],
           s_raw_conf_ring[4],
           s_raw_conf_ring[12],
           s_raw_conf_ring[13],
           s_raw_conf_ring[14],
           hw->slave.val,
           hw->cmd.val,
           hw->dma_conf.val,
           gdma_link_get_head_addr(s_raw_tx_link),
           gdma_link_get_head_addr(s_raw_rx_link),
           s_raw_tx_dma_group,
           s_raw_tx_dma_channel,
           s_raw_rx_dma_group,
           s_raw_rx_dma_channel);

    hw->cmd.usr = 1;
    raw_dump_axi_dma_state();

    for (uint32_t sec = 1; sec <= 10; sec++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        printf("mode=raw_ring_80mhz t=%u cmd_usr=%u seg_done=%u magic_err=%u"
               " in_full=%u out_empty=%u rx_wfull=%u trans_done=%u"
               " tx_dma_owned=%u rx_dma_owned=%u marker=disabled\n",
               (unsigned)sec,
               (unsigned)hw->cmd.usr,
               (unsigned)hw->dma_int_raw.dma_seg_trans_done_int,
               (unsigned)hw->dma_int_raw.seg_magic_err_int_raw,
               (unsigned)hw->dma_int_raw.dma_infifo_full_err_int,
               (unsigned)hw->dma_int_raw.dma_outfifo_empty_err_int,
               (unsigned)hw->dma_int_raw.mst_rx_afifo_wfull_err_int,
               (unsigned)hw->dma_int_raw.trans_done_int,
               (unsigned)raw_count_dma_owned(s_raw_tx_link, RAW_SCT_SEGMENTS),
               (unsigned)raw_count_dma_owned(s_raw_rx_link, RAW_SCT_SEGMENTS * RAW_SCT_RX_DESC_PER_SEG));
        raw_dump_axi_dma_state();
    }
}

void app_main(void)
{
    board_power_init();
    printf("boot ok\n");

    marker_init();
    qspi_data_pull_init();
    allocate_rx_buffer();
    init_qspi_bus();
    dump_pin_configuration();

    printf("qspi summary: host=%d req_clock_hz=%u buffer_bytes=%u segment_bytes=%u"
           " sct_segments=%u total_sct_bytes=%u route=GPIO_matrix\n",
           QSPI_HOST,
           (unsigned)QSPI_CLOCK_HZ,
           (unsigned)s_rx_buffer_size,
           (unsigned)QSPI_SEGMENT_BYTES,
           (unsigned)QSPI_SCT_SEGMENTS,
           (unsigned)(QSPI_SEGMENT_BYTES * QSPI_SCT_SEGMENTS));

    vTaskDelay(pdMS_TO_TICKS(1000));
    run_raw_ring_80mhz();

    while (true) {
        vTaskDelay(portMAX_DELAY);
    }
}
