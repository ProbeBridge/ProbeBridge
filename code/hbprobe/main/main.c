#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_cpu.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_ldo_regulator.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/spi_reg.h"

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
    gpio_set_level(MARKER_GPIO, 1);
    uint32_t start_ccount = esp_cpu_get_cycle_count();
    esp_err_t ret = spi_device_polling_transmit(s_spi_dev, &trans);
    uint32_t end_ccount = esp_cpu_get_cycle_count();
    gpio_set_level(MARKER_GPIO, 0);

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
    run_single_80mhz();
    vTaskDelay(pdMS_TO_TICKS(1000));
    run_sct128_80mhz();

    while (true) {
        vTaskDelay(portMAX_DELAY);
    }
}
