#include "hbprobe_fpga_spi.h"

#include <inttypes.h>
#include <stddef.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define HBPROBE_FPGA_SPI_HOST SPI3_HOST
#define HBPROBE_FPGA_SPI_CS_GPIO GPIO_NUM_6
#define HBPROBE_FPGA_SPI_SCK_GPIO GPIO_NUM_8
#define HBPROBE_FPGA_SPI_MOSI_GPIO GPIO_NUM_5
#define HBPROBE_FPGA_SPI_MISO_GPIO GPIO_NUM_4
#define HBPROBE_FPGA_SPI_IRQ_GPIO GPIO_NUM_7
#define HBPROBE_FPGA_SPI_DEFAULT_CLOCK_HZ 1000000U
#define HBPROBE_FPGA_SPI_MAX_CLOCK_HZ 40000000U

static const char *TAG = "hbprobe_fpga_spi";

static spi_device_handle_t s_fpga_spi;
static SemaphoreHandle_t s_fpga_spi_lock;
static bool s_fpga_spi_bus_ready;
static bool s_fpga_spi_irq_ready;
static uint32_t s_fpga_spi_clock_hz = HBPROBE_FPGA_SPI_DEFAULT_CLOCK_HZ;
static uint32_t s_fpga_spi_mode;
static int32_t s_fpga_spi_last_error;
static uint32_t s_fpga_spi_transfer_count;
static uint32_t s_fpga_spi_tx_bytes;
static uint32_t s_fpga_spi_rx_bytes;
static uint32_t s_fpga_spi_last_tx_len;
static uint32_t s_fpga_spi_last_rx_len;
static uint32_t s_fpga_spi_last_pre_levels;
static uint32_t s_fpga_spi_last_post_levels;
static uint32_t s_fpga_spi_gpio_test_count;
static uint32_t s_fpga_spi_gpio_test_cycles;
static uint32_t s_fpga_spi_gpio_test_last_levels;
static hbprobe_fpga_spi_xfer_request_t s_xfer_req;
static hbprobe_fpga_spi_xfer_result_t s_last_result;

static uint32_t hbprobe_fpga_spi_pin_levels(void)
{
    uint32_t levels = 0;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_CS_GPIO) ? (1U << 0) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_SCK_GPIO) ? (1U << 1) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_MOSI_GPIO) ? (1U << 2) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_MISO_GPIO) ? (1U << 3) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_IRQ_GPIO) ? (1U << 4) : 0U;
    return levels;
}

static void hbprobe_fpga_spi_log_levels(const char *label, uint32_t levels)
{
    ESP_LOGI(TAG, "%s levels=0x%02" PRIx32 " cs=%" PRIu32 " sck=%" PRIu32
             " mosi=%" PRIu32 " miso=%" PRIu32 " irq=%" PRIu32,
             label, levels, (levels >> 0) & 1U, (levels >> 1) & 1U,
             (levels >> 2) & 1U, (levels >> 3) & 1U, (levels >> 4) & 1U);
}

static void hbprobe_fpga_spi_release_pin(gpio_num_t gpio)
{
    (void)gpio_hold_dis(gpio);
    (void)gpio_reset_pin(gpio);
    (void)gpio_set_intr_type(gpio, GPIO_INTR_DISABLE);
    (void)gpio_set_pull_mode(gpio, GPIO_FLOATING);
}

static void hbprobe_fpga_spi_take_pins(void)
{
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_CS_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_SCK_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_MOSI_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_MISO_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_IRQ_GPIO);

    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, 0);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_MOSI_GPIO, 0);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_CS_GPIO, GPIO_MODE_INPUT_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_SCK_GPIO, GPIO_MODE_INPUT_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_MOSI_GPIO, GPIO_MODE_INPUT_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_MISO_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_IRQ_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_CS_GPIO, GPIO_DRIVE_CAP_3);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_SCK_GPIO, GPIO_DRIVE_CAP_3);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_MOSI_GPIO, GPIO_DRIVE_CAP_3);
    s_fpga_spi_irq_ready = false;
    hbprobe_fpga_spi_log_levels("take pins", hbprobe_fpga_spi_pin_levels());
}

static void hbprobe_fpga_spi_irq_pin_init(void)
{
    if (s_fpga_spi_irq_ready) {
        return;
    }
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << HBPROBE_FPGA_SPI_IRQ_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&cfg) == ESP_OK) {
        s_fpga_spi_irq_ready = true;
    }
}

static uint32_t hbprobe_fpga_spi_irq_level(void)
{
    hbprobe_fpga_spi_irq_pin_init();
    return gpio_get_level(HBPROBE_FPGA_SPI_IRQ_GPIO) ? 1U : 0U;
}

static void hbprobe_fpga_spi_record_error(esp_err_t err)
{
    s_fpga_spi_last_error = (int32_t)err;
}

static esp_err_t hbprobe_fpga_spi_lock_take(void)
{
    if (s_fpga_spi_lock == NULL) {
        s_fpga_spi_lock = xSemaphoreCreateMutex();
        if (s_fpga_spi_lock == NULL) {
            hbprobe_fpga_spi_record_error(ESP_ERR_NO_MEM);
            return ESP_ERR_NO_MEM;
        }
    }
    if (xSemaphoreTake(s_fpga_spi_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        hbprobe_fpga_spi_record_error(ESP_ERR_TIMEOUT);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

static void hbprobe_fpga_spi_lock_give(void)
{
    if (s_fpga_spi_lock != NULL) {
        xSemaphoreGive(s_fpga_spi_lock);
    }
}

static void hbprobe_fpga_spi_deinit_locked(void)
{
    if (s_fpga_spi != NULL) {
        (void)spi_bus_remove_device(s_fpga_spi);
        s_fpga_spi = NULL;
    }
    if (s_fpga_spi_bus_ready) {
        (void)spi_bus_free(HBPROBE_FPGA_SPI_HOST);
        s_fpga_spi_bus_ready = false;
    }
}

static esp_err_t hbprobe_fpga_spi_init_locked(uint32_t clock_hz, uint32_t mode)
{
    if (clock_hz == 0U) {
        clock_hz = HBPROBE_FPGA_SPI_DEFAULT_CLOCK_HZ;
    }
    if (clock_hz > HBPROBE_FPGA_SPI_MAX_CLOCK_HZ || mode > 3U) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }
    if (s_fpga_spi != NULL &&
        s_fpga_spi_clock_hz == clock_hz &&
        s_fpga_spi_mode == mode) {
        return ESP_OK;
    }

    hbprobe_fpga_spi_deinit_locked();
    hbprobe_fpga_spi_take_pins();
    hbprobe_fpga_spi_irq_pin_init();

    spi_bus_config_t buscfg;
    memset(&buscfg, 0, sizeof(buscfg));
    for (size_t i = 0; i < sizeof(buscfg.iocfg) / sizeof(buscfg.iocfg[0]); i++) {
        buscfg.iocfg[i] = -1;
    }
    buscfg.data0_io_num = HBPROBE_FPGA_SPI_MOSI_GPIO;
    buscfg.data1_io_num = HBPROBE_FPGA_SPI_MISO_GPIO;
    buscfg.sclk_io_num = HBPROBE_FPGA_SPI_SCK_GPIO;
    buscfg.max_transfer_sz = HBPROBE_FPGA_SPI_MAX_XFER_BYTES;
    buscfg.flags = SPICOMMON_BUSFLAG_MASTER;

    esp_err_t ret = spi_bus_initialize(HBPROBE_FPGA_SPI_HOST, &buscfg,
                                       SPI_DMA_DISABLED);
    if (ret != ESP_OK) {
        hbprobe_fpga_spi_record_error(ret);
        ESP_LOGE(TAG, "SPI3 bus init failed: %s", esp_err_to_name(ret));
        return ret;
    }
    s_fpga_spi_bus_ready = true;

    spi_device_interface_config_t devcfg = {
        .mode = (uint8_t)mode,
        .clock_speed_hz = (int)clock_hz,
        .spics_io_num = HBPROBE_FPGA_SPI_CS_GPIO,
        .queue_size = 1,
        .flags = SPI_DEVICE_NO_DUMMY,
    };
    ret = spi_bus_add_device(HBPROBE_FPGA_SPI_HOST, &devcfg, &s_fpga_spi);
    if (ret != ESP_OK) {
        hbprobe_fpga_spi_deinit_locked();
        hbprobe_fpga_spi_record_error(ret);
        ESP_LOGE(TAG, "SPI3 add device failed: %s", esp_err_to_name(ret));
        return ret;
    }

    s_fpga_spi_clock_hz = clock_hz;
    s_fpga_spi_mode = mode;
    hbprobe_fpga_spi_record_error(ESP_OK);
    ESP_LOGI(TAG, "FPGA SPI3 ready: cs=%d sck=%d mosi=%d miso=%d irq=%d clk=%" PRIu32 " mode=%" PRIu32,
             HBPROBE_FPGA_SPI_CS_GPIO, HBPROBE_FPGA_SPI_SCK_GPIO,
             HBPROBE_FPGA_SPI_MOSI_GPIO, HBPROBE_FPGA_SPI_MISO_GPIO,
             HBPROBE_FPGA_SPI_IRQ_GPIO, s_fpga_spi_clock_hz, s_fpga_spi_mode);
    return ESP_OK;
}

static esp_err_t hbprobe_fpga_spi_ensure_locked(void)
{
    return hbprobe_fpga_spi_init_locked(s_fpga_spi_clock_hz, s_fpga_spi_mode);
}

esp_err_t hbprobe_fpga_spi_config(uint32_t clock_hz, uint32_t mode)
{
    esp_err_t ret = hbprobe_fpga_spi_lock_take();
    if (ret != ESP_OK) {
        return ret;
    }
    ret = hbprobe_fpga_spi_init_locked(clock_hz, mode);
    hbprobe_fpga_spi_lock_give();
    return ret;
}

esp_err_t hbprobe_fpga_spi_gpio_test(uint32_t cycles, uint32_t delay_us)
{
    if (cycles == 0U) {
        cycles = 16U;
    }
    if (cycles > 4096U) {
        cycles = 4096U;
    }
    if (delay_us == 0U) {
        delay_us = 5U;
    }
    if (delay_us > 100000U) {
        delay_us = 100000U;
    }

    esp_err_t ret = hbprobe_fpga_spi_lock_take();
    if (ret != ESP_OK) {
        return ret;
    }

    hbprobe_fpga_spi_deinit_locked();
    hbprobe_fpga_spi_take_pins();
    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, 0);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_MOSI_GPIO, 0);
    esp_rom_delay_us(delay_us);

    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 0);
    esp_rom_delay_us(delay_us);
    for (uint32_t i = 0; i < cycles; i++) {
        (void)gpio_set_level(HBPROBE_FPGA_SPI_MOSI_GPIO, (i & 1U) ? 1 : 0);
        esp_rom_delay_us(delay_us);
        (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, 1);
        esp_rom_delay_us(delay_us);
        (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, 0);
        esp_rom_delay_us(delay_us);
    }
    (void)gpio_set_level(HBPROBE_FPGA_SPI_MOSI_GPIO, 0);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
    esp_rom_delay_us(delay_us);

    s_fpga_spi_gpio_test_count++;
    s_fpga_spi_gpio_test_cycles = cycles;
    s_fpga_spi_gpio_test_last_levels = hbprobe_fpga_spi_pin_levels();
    hbprobe_fpga_spi_record_error(ESP_OK);
    ESP_LOGI(TAG, "gpio-test cycles=%" PRIu32 " delay_us=%" PRIu32,
             cycles, delay_us);
    hbprobe_fpga_spi_log_levels("gpio-test done",
                                s_fpga_spi_gpio_test_last_levels);

    hbprobe_fpga_spi_lock_give();
    return ESP_OK;
}

esp_err_t hbprobe_fpga_spi_gpio_set(uint32_t levels)
{
    esp_err_t ret = hbprobe_fpga_spi_lock_take();
    if (ret != ESP_OK) {
        return ret;
    }

    hbprobe_fpga_spi_deinit_locked();
    hbprobe_fpga_spi_take_pins();
    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, (levels >> 0) & 1U);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, (levels >> 1) & 1U);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_MOSI_GPIO, (levels >> 2) & 1U);
    s_fpga_spi_gpio_test_last_levels = hbprobe_fpga_spi_pin_levels();
    hbprobe_fpga_spi_record_error(ESP_OK);
    ESP_LOGI(TAG, "gpio-set levels=0x%02" PRIx32, levels & 0x7U);
    hbprobe_fpga_spi_log_levels("gpio-set done",
                                s_fpga_spi_gpio_test_last_levels);

    hbprobe_fpga_spi_lock_give();
    return ESP_OK;
}

esp_err_t hbprobe_fpga_spi_transfer(const uint8_t *tx, size_t tx_len,
                                    uint8_t *rx, size_t rx_len)
{
    if (tx_len > HBPROBE_FPGA_SPI_MAX_XFER_BYTES ||
        rx_len > HBPROBE_FPGA_SPI_MAX_XFER_BYTES ||
        (tx == NULL && tx_len != 0U) ||
        (rx == NULL && rx_len != 0U)) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }

    size_t transfer_len = tx_len > rx_len ? tx_len : rx_len;
    if (transfer_len == 0U) {
        hbprobe_fpga_spi_record_error(ESP_OK);
        return ESP_OK;
    }

    esp_err_t ret = hbprobe_fpga_spi_lock_take();
    if (ret != ESP_OK) {
        return ret;
    }
    ret = hbprobe_fpga_spi_ensure_locked();
    if (ret == ESP_OK) {
        uint8_t tx_buf[HBPROBE_FPGA_SPI_MAX_XFER_BYTES] = {0};
        uint8_t rx_buf[HBPROBE_FPGA_SPI_MAX_XFER_BYTES] = {0};
        if (tx_len != 0U) {
            memcpy(tx_buf, tx, tx_len);
        }
        s_fpga_spi_last_pre_levels = hbprobe_fpga_spi_pin_levels();
        ESP_LOGI(TAG, "xfer start tx_len=%u rx_len=%u first=%02x %02x %02x %02x levels=0x%02" PRIx32,
                 (unsigned)tx_len, (unsigned)rx_len, tx_buf[0], tx_buf[1],
                 tx_buf[2], tx_buf[3], s_fpga_spi_last_pre_levels);

        spi_transaction_t trans;
        memset(&trans, 0, sizeof(trans));
        trans.length = transfer_len * 8U;
        trans.tx_buffer = tx_buf;
        trans.rx_buffer = rx_buf;

        ret = spi_device_polling_transmit(s_fpga_spi, &trans);
        s_fpga_spi_last_post_levels = hbprobe_fpga_spi_pin_levels();
        if (ret == ESP_OK) {
            if (rx_len != 0U) {
                memcpy(rx, rx_buf, rx_len);
            }
            s_fpga_spi_transfer_count++;
            s_fpga_spi_tx_bytes += (uint32_t)tx_len;
            s_fpga_spi_rx_bytes += (uint32_t)rx_len;
            s_fpga_spi_last_tx_len = (uint32_t)tx_len;
            s_fpga_spi_last_rx_len = (uint32_t)rx_len;
        }
        ESP_LOGI(TAG, "xfer done ret=%s rx0=%02x %02x %02x %02x levels=0x%02" PRIx32 " count=%" PRIu32,
                 esp_err_to_name(ret), rx_buf[0], rx_buf[1], rx_buf[2],
                 rx_buf[3], s_fpga_spi_last_post_levels,
                 s_fpga_spi_transfer_count);
    }
    hbprobe_fpga_spi_record_error(ret);
    hbprobe_fpga_spi_lock_give();
    return ret;
}

void hbprobe_fpga_spi_get_status(hbprobe_fpga_spi_status_t *status)
{
    if (status == NULL) {
        return;
    }
    memset(status, 0, sizeof(*status));
    status->magic = HBPROBE_FPGA_SPI_STATUS_MAGIC;
    status->version = 1;
    status->initialized = s_fpga_spi != NULL ? 1U : 0U;
    status->last_error = s_fpga_spi_last_error;
    status->clock_hz = s_fpga_spi_clock_hz;
    status->mode = s_fpga_spi_mode;
    status->transfer_count = s_fpga_spi_transfer_count;
    status->tx_bytes = s_fpga_spi_tx_bytes;
    status->rx_bytes = s_fpga_spi_rx_bytes;
    status->irq_level = hbprobe_fpga_spi_irq_level();
    status->max_transfer_bytes = HBPROBE_FPGA_SPI_MAX_XFER_BYTES;
    status->last_tx_len = s_fpga_spi_last_tx_len;
    status->last_rx_len = s_fpga_spi_last_rx_len;
    status->host_id = (uint32_t)HBPROBE_FPGA_SPI_HOST;
    status->cs_gpio = HBPROBE_FPGA_SPI_CS_GPIO;
    status->sck_gpio = HBPROBE_FPGA_SPI_SCK_GPIO;
    status->mosi_gpio = HBPROBE_FPGA_SPI_MOSI_GPIO;
    status->miso_gpio = HBPROBE_FPGA_SPI_MISO_GPIO;
    status->irq_gpio = HBPROBE_FPGA_SPI_IRQ_GPIO;
    status->bus_ready = s_fpga_spi_bus_ready ? 1U : 0U;
    status->pin_levels = hbprobe_fpga_spi_pin_levels();
    status->last_pre_levels = s_fpga_spi_last_pre_levels;
    status->last_post_levels = s_fpga_spi_last_post_levels;
    status->gpio_test_count = s_fpga_spi_gpio_test_count;
    status->gpio_test_cycles = s_fpga_spi_gpio_test_cycles;
    status->gpio_test_last_levels = s_fpga_spi_gpio_test_last_levels;
    status->reserved2 = 0;
}

static void hbprobe_fpga_spi_fill_result(uint32_t tx_len, uint32_t rx_len,
                                         const uint8_t *rx_data,
                                         esp_err_t err)
{
    memset(&s_last_result, 0, sizeof(s_last_result));
    s_last_result.magic = HBPROBE_FPGA_SPI_RESULT_MAGIC;
    s_last_result.version = 1;
    s_last_result.tx_len = tx_len;
    s_last_result.rx_len = rx_len;
    s_last_result.error = (int32_t)err;
    s_last_result.irq_level = hbprobe_fpga_spi_irq_level();
    s_last_result.transfer_count = s_fpga_spi_transfer_count;
    if (rx_data != NULL && rx_len <= HBPROBE_FPGA_SPI_MAX_XFER_BYTES) {
        memcpy(s_last_result.data, rx_data, rx_len);
    }
}

bool hbprobe_fpga_spi_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                      tusb_control_request_t const *request)
{
    if (request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) {
        return false;
    }

    switch (request->bRequest) {
    case HBPROBE_REQ_FPGA_SPI_CONFIG: {
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        uint32_t clock_hz = (uint32_t)request->wValue * 1000U;
        uint32_t mode = request->wIndex & 0x3U;
        esp_err_t ret = hbprobe_fpga_spi_config(clock_hz, mode);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_FPGA_SPI_STATUS: {
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        static hbprobe_fpga_spi_status_t status;
        hbprobe_fpga_spi_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_FPGA_SPI_XFER:
        if (stage == CONTROL_STAGE_SETUP) {
            if (request->wLength != sizeof(s_xfer_req)) {
                hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_SIZE);
                hbprobe_fpga_spi_fill_result(0, 0, NULL, ESP_ERR_INVALID_SIZE);
                return false;
            }
            memset(&s_xfer_req, 0, sizeof(s_xfer_req));
            return tud_control_xfer(rhport, request, &s_xfer_req,
                                    sizeof(s_xfer_req));
        }
        if (stage == CONTROL_STAGE_DATA) {
            uint32_t tx_len = s_xfer_req.tx_len;
            uint32_t rx_len = s_xfer_req.rx_len;
            uint8_t rx_buf[HBPROBE_FPGA_SPI_MAX_XFER_BYTES] = {0};
            esp_err_t ret = hbprobe_fpga_spi_transfer(
                s_xfer_req.data, tx_len, rx_buf, rx_len);
            hbprobe_fpga_spi_fill_result(tx_len, rx_len, rx_buf, ret);
            return true;
        }
        return true;

    case HBPROBE_REQ_FPGA_SPI_RESULT:
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        if (s_last_result.magic != HBPROBE_FPGA_SPI_RESULT_MAGIC) {
            hbprobe_fpga_spi_fill_result(0, 0, NULL,
                                         (esp_err_t)s_fpga_spi_last_error);
        }
        return tud_control_xfer(rhport, request, &s_last_result,
                                sizeof(s_last_result));

    case HBPROBE_REQ_FPGA_SPI_GPIO_TEST: {
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        uint32_t cycles = request->wValue;
        uint32_t delay_us = request->wIndex;
        esp_err_t ret = hbprobe_fpga_spi_gpio_test(cycles, delay_us);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_FPGA_SPI_GPIO_SET: {
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        uint32_t levels = request->wValue & 0x7U;
        esp_err_t ret = hbprobe_fpga_spi_gpio_set(levels);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    default:
        return false;
    }
}
