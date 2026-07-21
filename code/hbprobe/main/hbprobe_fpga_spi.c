#include "hbprobe_fpga_spi.h"

#include <inttypes.h>
#include <stddef.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/spi_ll.h"

#define HBPROBE_FPGA_SPI_HOST SPI3_HOST
#define HBPROBE_FPGA_SPI_DEFAULT_CLOCK_HZ 1000000U
#define HBPROBE_FPGA_SPI_MAX_CLOCK_HZ 40000000U
#define HBPROBE_FPGA_SPI_LOCK_TIMEOUT_MS 100U
#define HBPROBE_FPGA_SPI_POLL_TIMEOUT_MS 100U
#define HBPROBE_FPGA_SPI_USB_XFER_TIMEOUT_MS 500U
#define HBPROBE_FPGA_SPI_WORKER_STACK_WORDS 4096
#define HBPROBE_FPGA_SPI_WORKER_PRIORITY 14
#define HBPROBE_FPGA_SPI_WORKER_CORE 1

static const char *TAG = "hbprobe_fpga_spi";

static spi_device_handle_t s_fpga_spi;
static spi_device_handle_t s_fpga_qspi;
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
static SemaphoreHandle_t s_fpga_spi_worker_req_sem;
static SemaphoreHandle_t s_fpga_spi_worker_done_sem;
static TaskHandle_t s_fpga_spi_worker_task;
static portMUX_TYPE s_fpga_spi_worker_state_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_fpga_spi_worker_busy;
static hbprobe_fpga_spi_xfer_request_t s_fpga_spi_worker_req;
static uint8_t s_fpga_spi_worker_rx[HBPROBE_FPGA_SPI_MAX_XFER_BYTES];
static esp_err_t s_fpga_spi_worker_ret = ESP_OK;
static uint32_t s_fpga_spi_worker_timeout_count;
static uint32_t s_fpga_spi_worker_busy_reject_count;
static uint32_t s_fpga_spi_worker_recovery_count;
static uint32_t s_fpga_spi_worker_recovery_fail_count;
static uint32_t s_fpga_spi_worker_stage;
static uint32_t s_fpga_spi_worker_recovery_request_generation;
static uint32_t s_fpga_spi_worker_recovery_done_generation;

static void hbprobe_fpga_spi_worker_set_stage(uint32_t stage)
{
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    s_fpga_spi_worker_stage = stage;
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
}

static void hbprobe_fpga_spi_worker_snapshot(bool *busy,
                                             bool *recovery_pending)
{
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    if (busy != NULL) {
        *busy = s_fpga_spi_worker_busy;
    }
    if (recovery_pending != NULL) {
        *recovery_pending =
            s_fpga_spi_worker_recovery_request_generation !=
            s_fpga_spi_worker_recovery_done_generation;
    }
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
}

static bool hbprobe_fpga_spi_worker_claim(void)
{
    bool claimed = false;
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    if (!s_fpga_spi_worker_busy) {
        s_fpga_spi_worker_busy = true;
        s_fpga_spi_worker_stage = 1U;
        claimed = true;
    } else {
        s_fpga_spi_worker_busy_reject_count++;
        s_fpga_spi_worker_stage = 5U;
    }
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
    return claimed;
}

static void hbprobe_fpga_spi_worker_signal_failed(void)
{
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    s_fpga_spi_worker_busy = false;
    s_fpga_spi_worker_stage = 6U;
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
}

static bool hbprobe_fpga_spi_recovery_target(uint32_t *target_generation)
{
    bool pending;
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    pending = s_fpga_spi_worker_recovery_request_generation !=
              s_fpga_spi_worker_recovery_done_generation;
    if (pending && target_generation != NULL) {
        *target_generation =
            s_fpga_spi_worker_recovery_request_generation;
    }
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
    return pending;
}

static void hbprobe_fpga_spi_recovery_complete(uint32_t target_generation)
{
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    s_fpga_spi_worker_recovery_done_generation = target_generation;
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
}

static void hbprobe_fpga_spi_worker_note_timeout(bool request_recovery,
                                                 bool usb_timeout)
{
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    s_fpga_spi_worker_timeout_count++;
    if (request_recovery) {
        s_fpga_spi_worker_recovery_request_generation++;
    }
    if (usb_timeout) {
        s_fpga_spi_worker_stage = 4U;
    }
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
}

static void hbprobe_fpga_spi_worker_finish(bool recovered,
                                           bool recovery_failed)
{
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    s_fpga_spi_worker_busy = false;
    if (recovery_failed) {
        s_fpga_spi_worker_stage = 9U;
    } else if (s_fpga_spi_worker_recovery_request_generation !=
               s_fpga_spi_worker_recovery_done_generation) {
        s_fpga_spi_worker_stage = 7U;
    } else if (recovered) {
        s_fpga_spi_worker_stage = 8U;
    } else {
        s_fpga_spi_worker_stage = 3U;
    }
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
}

static uint32_t hbprobe_fpga_spi_pin_levels(void)
{
    uint32_t levels = 0;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_CS_GPIO) ? (1U << 0) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_SCK_GPIO) ? (1U << 1) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_MOSI_GPIO) ? (1U << 2) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_MISO_GPIO) ? (1U << 3) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_IRQ_GPIO) ? (1U << 4) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_DQ2_GPIO) ? (1U << 5) : 0U;
    levels |= gpio_get_level(HBPROBE_FPGA_SPI_DQ3_GPIO) ? (1U << 6) : 0U;
    return levels;
}

static void hbprobe_fpga_spi_log_levels(const char *label, uint32_t levels)
{
    ESP_LOGI(TAG, "%s levels=0x%02" PRIx32 " cs=%" PRIu32 " sck=%" PRIu32
             " dq0=%" PRIu32 " dq1=%" PRIu32 " irq=%" PRIu32
             " dq2=%" PRIu32 " dq3=%" PRIu32,
             label, levels, (levels >> 0) & 1U, (levels >> 1) & 1U,
             (levels >> 2) & 1U, (levels >> 3) & 1U, (levels >> 4) & 1U,
             (levels >> 5) & 1U, (levels >> 6) & 1U);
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
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_DQ2_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_DQ3_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_IRQ_GPIO);

    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, 0);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_MOSI_GPIO, 0);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_DQ2_GPIO, 0);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_DQ3_GPIO, 0);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_CS_GPIO, GPIO_MODE_INPUT_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_SCK_GPIO, GPIO_MODE_INPUT_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_MOSI_GPIO, GPIO_MODE_INPUT_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_MISO_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_DQ2_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_DQ3_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_IRQ_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_CS_GPIO, GPIO_DRIVE_CAP_3);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_SCK_GPIO, GPIO_DRIVE_CAP_3);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_MOSI_GPIO, GPIO_DRIVE_CAP_3);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_DQ2_GPIO, GPIO_DRIVE_CAP_3);
    (void)gpio_set_drive_capability(HBPROBE_FPGA_SPI_DQ3_GPIO, GPIO_DRIVE_CAP_3);
    s_fpga_spi_irq_ready = false;
    hbprobe_fpga_spi_log_levels("take pins", hbprobe_fpga_spi_pin_levels());
}

static void hbprobe_fpga_spi_idle_pins(void)
{
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_CS_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_SCK_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_MOSI_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_MISO_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_DQ2_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_DQ3_GPIO);
    hbprobe_fpga_spi_release_pin(HBPROBE_FPGA_SPI_IRQ_GPIO);

    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, 0);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_CS_GPIO, GPIO_MODE_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_SCK_GPIO, GPIO_MODE_OUTPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_MOSI_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_MISO_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_DQ2_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_DQ3_GPIO, GPIO_MODE_INPUT);
    (void)gpio_set_direction(HBPROBE_FPGA_SPI_IRQ_GPIO, GPIO_MODE_INPUT);
    s_fpga_spi_irq_ready = false;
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
    TickType_t wait_ticks = pdMS_TO_TICKS(HBPROBE_FPGA_SPI_LOCK_TIMEOUT_MS);
    if (wait_ticks == 0) {
        wait_ticks = 1;
    }
    if (xSemaphoreTake(s_fpga_spi_lock, wait_ticks) != pdTRUE) {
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

static esp_err_t hbprobe_fpga_spi_deinit_locked(void)
{
    if (s_fpga_qspi != NULL) {
        esp_err_t ret = spi_bus_remove_device(s_fpga_qspi);
        if (ret != ESP_OK) {
            return ret;
        }
        s_fpga_qspi = NULL;
    }
    if (s_fpga_spi != NULL) {
        esp_err_t ret = spi_bus_remove_device(s_fpga_spi);
        if (ret != ESP_OK) {
            return ret;
        }
        s_fpga_spi = NULL;
    }
    if (s_fpga_spi_bus_ready) {
        esp_err_t ret = spi_bus_free(HBPROBE_FPGA_SPI_HOST);
        if (ret != ESP_OK) {
            return ret;
        }
        s_fpga_spi_bus_ready = false;
    }
    return ESP_OK;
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
        s_fpga_qspi != NULL &&
        s_fpga_spi_clock_hz == clock_hz &&
        s_fpga_spi_mode == mode) {
        return ESP_OK;
    }

    esp_err_t ret = hbprobe_fpga_spi_deinit_locked();
    if (ret != ESP_OK) {
        hbprobe_fpga_spi_record_error(ret);
        ESP_LOGE(TAG, "SPI3 deinit failed before init: %s", esp_err_to_name(ret));
        return ret;
    }
    hbprobe_fpga_spi_take_pins();
    hbprobe_fpga_spi_irq_pin_init();

    spi_bus_config_t buscfg;
    memset(&buscfg, 0, sizeof(buscfg));
    for (size_t i = 0; i < sizeof(buscfg.iocfg) / sizeof(buscfg.iocfg[0]); i++) {
        buscfg.iocfg[i] = -1;
    }
    buscfg.data0_io_num = HBPROBE_FPGA_SPI_MOSI_GPIO;
    buscfg.data1_io_num = HBPROBE_FPGA_SPI_MISO_GPIO;
    buscfg.data2_io_num = HBPROBE_FPGA_SPI_DQ2_GPIO;
    buscfg.data3_io_num = HBPROBE_FPGA_SPI_DQ3_GPIO;
    buscfg.sclk_io_num = HBPROBE_FPGA_SPI_SCK_GPIO;
    buscfg.max_transfer_sz = HBPROBE_FPGA_SPI_MAX_XFER_BYTES;
    buscfg.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD;

    ret = spi_bus_initialize(HBPROBE_FPGA_SPI_HOST, &buscfg,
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
        .spics_io_num = -1,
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

    spi_device_interface_config_t qdevcfg = {
        .mode = (uint8_t)mode,
        .clock_speed_hz = (int)clock_hz,
        .spics_io_num = -1,
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX,
    };
    ret = spi_bus_add_device(HBPROBE_FPGA_SPI_HOST, &qdevcfg, &s_fpga_qspi);
    if (ret != ESP_OK) {
        hbprobe_fpga_spi_deinit_locked();
        hbprobe_fpga_spi_record_error(ret);
        ESP_LOGE(TAG, "SPI3 add QSPI device failed: %s", esp_err_to_name(ret));
        return ret;
    }

    s_fpga_spi_clock_hz = clock_hz;
    s_fpga_spi_mode = mode;
    hbprobe_fpga_spi_record_error(ESP_OK);
    ESP_LOGI(TAG, "FPGA SPI3/QSPI ready: cs=%d sck=%d dq0=%d dq1=%d dq2=%d dq3=%d irq=%d clk=%" PRIu32 " mode=%" PRIu32,
             HBPROBE_FPGA_SPI_CS_GPIO, HBPROBE_FPGA_SPI_SCK_GPIO,
             HBPROBE_FPGA_SPI_MOSI_GPIO, HBPROBE_FPGA_SPI_MISO_GPIO,
             HBPROBE_FPGA_SPI_DQ2_GPIO, HBPROBE_FPGA_SPI_DQ3_GPIO,
             HBPROBE_FPGA_SPI_IRQ_GPIO, s_fpga_spi_clock_hz, s_fpga_spi_mode);
    return ESP_OK;
}

static esp_err_t hbprobe_fpga_spi_ensure_locked(void)
{
    return hbprobe_fpga_spi_init_locked(s_fpga_spi_clock_hz, s_fpga_spi_mode);
}

static void hbprobe_fpga_spi_reset_controller(void)
{
    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
    PERIPH_RCC_ATOMIC() {
        spi_ll_reset_register(HBPROBE_FPGA_SPI_HOST);
        spi_ll_set_int_stat(SPI_LL_GET_HW(HBPROBE_FPGA_SPI_HOST));
    }
}

static esp_err_t hbprobe_fpga_spi_polling_transmit_locked(
    spi_device_handle_t device,
    spi_transaction_t *trans)
{
    esp_err_t ret = spi_device_polling_start(device, trans, portMAX_DELAY);
    if (ret != ESP_OK) {
        return ret;
    }

    TickType_t wait_ticks = pdMS_TO_TICKS(HBPROBE_FPGA_SPI_POLL_TIMEOUT_MS);
    if (wait_ticks == 0) {
        wait_ticks = 1;
    }
    ret = spi_device_polling_end(device, wait_ticks);
    if (ret != ESP_ERR_TIMEOUT) {
        return ret;
    }

    ESP_LOGE(TAG, "SPI3 polling transaction timed out; resetting controller");
    hbprobe_fpga_spi_reset_controller();

    esp_err_t cleanup_ret = spi_device_polling_end(device, portMAX_DELAY);
    if (cleanup_ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI3 polling abort cleanup failed: %s",
                 esp_err_to_name(cleanup_ret));
    }
    return ESP_ERR_TIMEOUT;
}

static esp_err_t hbprobe_fpga_spi_recover(void)
{
    esp_err_t ret = hbprobe_fpga_spi_lock_take();
    if (ret != ESP_OK) {
        portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
        s_fpga_spi_worker_recovery_fail_count++;
        portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
        return ret;
    }

    const uint32_t clock_hz = s_fpga_spi_clock_hz;
    const uint32_t mode = s_fpga_spi_mode;
    ret = hbprobe_fpga_spi_deinit_locked();
    if (ret == ESP_OK) {
        ret = hbprobe_fpga_spi_init_locked(clock_hz, mode);
    }
    hbprobe_fpga_spi_lock_give();

    if (ret == ESP_OK) {
        uint32_t recovery_count;
        portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
        recovery_count = ++s_fpga_spi_worker_recovery_count;
        portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
        ESP_LOGW(TAG, "SPI3 worker recovered; count=%" PRIu32,
                 recovery_count);
    } else {
        uint32_t failure_count;
        portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
        failure_count = ++s_fpga_spi_worker_recovery_fail_count;
        portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);
        ESP_LOGE(TAG, "SPI3 worker recovery failed: %s failures=%" PRIu32,
                 esp_err_to_name(ret), failure_count);
    }
    return ret;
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

esp_err_t hbprobe_fpga_spi_release(void)
{
    esp_err_t ret = hbprobe_fpga_spi_lock_take();
    if (ret != ESP_OK) {
        return ret;
    }
    ret = hbprobe_fpga_spi_deinit_locked();
    if (ret == ESP_OK) {
        hbprobe_fpga_spi_idle_pins();
    }
    hbprobe_fpga_spi_record_error(ret);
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

    ret = hbprobe_fpga_spi_deinit_locked();
    if (ret != ESP_OK) {
        hbprobe_fpga_spi_record_error(ret);
        hbprobe_fpga_spi_lock_give();
        return ret;
    }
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

    ret = hbprobe_fpga_spi_deinit_locked();
    if (ret != ESP_OK) {
        hbprobe_fpga_spi_record_error(ret);
        hbprobe_fpga_spi_lock_give();
        return ret;
    }
    hbprobe_fpga_spi_take_pins();
    (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, (levels >> 0) & 1U);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_SCK_GPIO, (levels >> 1) & 1U);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_MOSI_GPIO, (levels >> 2) & 1U);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_DQ2_GPIO, (levels >> 5) & 1U);
    (void)gpio_set_level(HBPROBE_FPGA_SPI_DQ3_GPIO, (levels >> 6) & 1U);
    s_fpga_spi_gpio_test_last_levels = hbprobe_fpga_spi_pin_levels();
    hbprobe_fpga_spi_record_error(ESP_OK);
    ESP_LOGI(TAG, "gpio-set levels=0x%02" PRIx32, levels & 0x67U);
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
        ESP_LOGD(TAG, "xfer start tx_len=%u rx_len=%u first=%02x %02x %02x %02x levels=0x%02" PRIx32,
                 (unsigned)tx_len, (unsigned)rx_len, tx_buf[0], tx_buf[1],
                 tx_buf[2], tx_buf[3], s_fpga_spi_last_pre_levels);

        spi_transaction_t trans;
        memset(&trans, 0, sizeof(trans));
        trans.length = transfer_len * 8U;
        trans.tx_buffer = tx_buf;
        trans.rx_buffer = rx_buf;

        (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 0);
        esp_rom_delay_us(1);
        ret = hbprobe_fpga_spi_polling_transmit_locked(s_fpga_spi, &trans);
        esp_rom_delay_us(1);
        (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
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
        ESP_LOGD(TAG, "xfer done ret=%s rx0=%02x %02x %02x %02x levels=0x%02" PRIx32 " count=%" PRIu32,
                 esp_err_to_name(ret), rx_buf[0], rx_buf[1], rx_buf[2],
                 rx_buf[3], s_fpga_spi_last_post_levels,
                 s_fpga_spi_transfer_count);
    }
    hbprobe_fpga_spi_record_error(ret);
    hbprobe_fpga_spi_lock_give();
    return ret;
}

static uint32_t hbprobe_fpga_qspi_addr_from_header(const uint8_t *tx)
{
    return ((uint32_t)tx[1] << 24) |
           ((uint32_t)tx[2] << 16) |
           ((uint32_t)tx[3] << 8) |
           (uint32_t)tx[4];
}

static esp_err_t hbprobe_fpga_qspi_transfer(const uint8_t *tx, size_t tx_len,
                                            uint8_t *rx, size_t rx_len,
                                            uint32_t flags)
{
    if (tx == NULL || tx_len < 5U ||
        tx_len > HBPROBE_FPGA_SPI_MAX_XFER_BYTES ||
        rx_len > HBPROBE_FPGA_SPI_MAX_XFER_BYTES ||
        (rx == NULL && rx_len != 0U)) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t kind = flags & HBPROBE_FPGA_SPI_XFER_F_KIND_MASK;
    const bool is_quad_write = kind == HBPROBE_FPGA_SPI_XFER_F_QSPI_QUAD_WRITE;
    const bool is_quad_read = kind == HBPROBE_FPGA_SPI_XFER_F_QSPI_QUAD_READ;
    const bool is_spi_write = kind == HBPROBE_FPGA_SPI_XFER_F_SPI_WRITE;
    const bool is_spi_read = kind == HBPROBE_FPGA_SPI_XFER_F_SPI_READ;
    const bool is_write = is_quad_write || is_spi_write;
    const bool is_read = is_quad_read || is_spi_read;
    if (!is_write && !is_read) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }
    if (is_write && rx_len != 0U) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }
    if (is_read && (tx_len != 5U || rx_len == 0U)) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }

    const uint8_t opcode = tx[0];
    const uint32_t addr = hbprobe_fpga_qspi_addr_from_header(tx);
    const size_t data_len = is_write ? tx_len - 5U : rx_len;
    if (data_len > HBPROBE_FPGA_SPI_MAX_XFER_BYTES) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t ret = hbprobe_fpga_spi_lock_take();
    if (ret != ESP_OK) {
        return ret;
    }
    ret = hbprobe_fpga_spi_ensure_locked();
    if (ret == ESP_OK) {
        uint8_t data_buf[HBPROBE_FPGA_SPI_MAX_XFER_BYTES] = {0};
        if (is_write && data_len != 0U) {
            memcpy(data_buf, tx + 5, data_len);
        }

        s_fpga_spi_last_pre_levels = hbprobe_fpga_spi_pin_levels();
        ESP_LOGD(TAG, "%s %s start op=0x%02x addr=0x%08" PRIx32
                 " data_len=%u levels=0x%02" PRIx32,
                 (is_quad_write || is_quad_read) ? "qspi" : "spi",
                 is_write ? "write" : "read", opcode, addr,
                 (unsigned)data_len, s_fpga_spi_last_pre_levels);

        spi_transaction_ext_t trans;
        memset(&trans, 0, sizeof(trans));
        trans.base.flags = SPI_TRANS_VARIABLE_CMD |
                           SPI_TRANS_VARIABLE_ADDR |
                           SPI_TRANS_VARIABLE_DUMMY;
        if (is_quad_write || is_quad_read) {
            trans.base.flags |= SPI_TRANS_MODE_QIO;
        }
        trans.base.cmd = opcode;
        trans.base.addr = addr;
        trans.command_bits = 8;
        trans.address_bits = 32;
        if (is_write) {
            trans.base.length = data_len * 8U;
            trans.base.tx_buffer = data_len != 0U ? data_buf : NULL;
            trans.dummy_bits = 0;
        } else {
            trans.base.rxlength = data_len * 8U;
            trans.base.rx_buffer = data_buf;
            trans.dummy_bits = is_quad_read ? 8 : 0;
        }

        (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 0);
        esp_rom_delay_us(1);
        ret = hbprobe_fpga_spi_polling_transmit_locked(
            s_fpga_qspi, (spi_transaction_t *)&trans);
        esp_rom_delay_us(1);
        (void)gpio_set_level(HBPROBE_FPGA_SPI_CS_GPIO, 1);
        s_fpga_spi_last_post_levels = hbprobe_fpga_spi_pin_levels();
        if (ret == ESP_OK) {
            if (is_read) {
                memcpy(rx, data_buf, rx_len);
            }
            s_fpga_spi_transfer_count++;
            s_fpga_spi_tx_bytes += (uint32_t)tx_len;
            s_fpga_spi_rx_bytes += (uint32_t)rx_len;
            s_fpga_spi_last_tx_len = (uint32_t)tx_len;
            s_fpga_spi_last_rx_len = (uint32_t)rx_len;
        }
        ESP_LOGD(TAG, "%s %s done ret=%s data0=%02x %02x %02x %02x"
                 " levels=0x%02" PRIx32 " count=%" PRIu32,
                 (is_quad_write || is_quad_read) ? "qspi" : "spi",
                 is_write ? "write" : "read", esp_err_to_name(ret),
                 data_buf[0], data_buf[1], data_buf[2], data_buf[3],
                 s_fpga_spi_last_post_levels, s_fpga_spi_transfer_count);
    }
    hbprobe_fpga_spi_record_error(ret);
    hbprobe_fpga_spi_lock_give();
    return ret;
}

esp_err_t hbprobe_fpga_spi_transfer_flags(const uint8_t *tx, size_t tx_len,
                                          uint8_t *rx, size_t rx_len,
                                          uint32_t flags)
{
    const uint32_t kind = flags & HBPROBE_FPGA_SPI_XFER_F_KIND_MASK;
    if (kind == HBPROBE_FPGA_SPI_XFER_F_RAW) {
        return hbprobe_fpga_spi_transfer(tx, tx_len, rx, rx_len);
    }
    return hbprobe_fpga_qspi_transfer(tx, tx_len, rx, rx_len, flags);
}

esp_err_t hbprobe_fpga_spi_reg_read8(uint8_t addr, uint8_t *value)
{
    if (value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t header[5] = {0x03, 0x00, 0x00, 0x00, addr};
    return hbprobe_fpga_spi_transfer_flags(header, sizeof(header), value, 1,
                                           HBPROBE_FPGA_SPI_XFER_F_SPI_READ);
}

esp_err_t hbprobe_fpga_spi_reg_write8(uint8_t addr, uint8_t value)
{
    const uint8_t request[6] = {0x02, 0x00, 0x00, 0x00, addr, value};
    return hbprobe_fpga_spi_transfer_flags(request, sizeof(request), NULL, 0,
                                           HBPROBE_FPGA_SPI_XFER_F_SPI_WRITE);
}

static void hbprobe_fpga_spi_worker_main(void *arg)
{
    (void)arg;
    for (;;) {
        if (xSemaphoreTake(s_fpga_spi_worker_req_sem, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        bool recovered = false;
        bool recovery_failed = false;
        esp_err_t ret = ESP_OK;
        uint32_t recovery_target;
        if (hbprobe_fpga_spi_recovery_target(&recovery_target)) {
            hbprobe_fpga_spi_worker_set_stage(7U);
            ret = hbprobe_fpga_spi_recover();
            if (ret == ESP_OK) {
                hbprobe_fpga_spi_recovery_complete(recovery_target);
                recovered = true;
            } else {
                recovery_failed = true;
            }
        }

        uint8_t rx_buf[HBPROBE_FPGA_SPI_MAX_XFER_BYTES] = {0};
        if (ret == ESP_OK) {
            hbprobe_fpga_spi_worker_set_stage(2U);
            ret = hbprobe_fpga_spi_transfer_flags(
                s_fpga_spi_worker_req.data,
                s_fpga_spi_worker_req.tx_len,
                rx_buf,
                s_fpga_spi_worker_req.rx_len,
                s_fpga_spi_worker_req.flags);
        }

        if (ret == ESP_ERR_TIMEOUT) {
            hbprobe_fpga_spi_worker_note_timeout(true, false);
        }
        if (!recovery_failed &&
            hbprobe_fpga_spi_recovery_target(&recovery_target)) {
            hbprobe_fpga_spi_worker_set_stage(7U);
            esp_err_t recovery_ret = hbprobe_fpga_spi_recover();
            if (recovery_ret == ESP_OK) {
                hbprobe_fpga_spi_recovery_complete(recovery_target);
                recovered = true;
            } else {
                ret = recovery_ret;
                recovery_failed = true;
            }
        }

        memset(s_fpga_spi_worker_rx, 0, sizeof(s_fpga_spi_worker_rx));
        if (s_fpga_spi_worker_req.rx_len <= HBPROBE_FPGA_SPI_MAX_XFER_BYTES) {
            memcpy(s_fpga_spi_worker_rx, rx_buf, s_fpga_spi_worker_req.rx_len);
        }
        s_fpga_spi_worker_ret = ret;
        hbprobe_fpga_spi_record_error(ret);
        hbprobe_fpga_spi_worker_finish(recovered, recovery_failed);
        (void)xSemaphoreGive(s_fpga_spi_worker_done_sem);
    }
}

static esp_err_t hbprobe_fpga_spi_worker_ensure(void)
{
    if (s_fpga_spi_worker_req_sem == NULL) {
        s_fpga_spi_worker_req_sem = xSemaphoreCreateBinary();
        if (s_fpga_spi_worker_req_sem == NULL) {
            hbprobe_fpga_spi_record_error(ESP_ERR_NO_MEM);
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_fpga_spi_worker_done_sem == NULL) {
        s_fpga_spi_worker_done_sem = xSemaphoreCreateBinary();
        if (s_fpga_spi_worker_done_sem == NULL) {
            hbprobe_fpga_spi_record_error(ESP_ERR_NO_MEM);
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_fpga_spi_worker_task == NULL) {
        BaseType_t ok = xTaskCreatePinnedToCore(
            hbprobe_fpga_spi_worker_main,
            "fpga_spi",
            HBPROBE_FPGA_SPI_WORKER_STACK_WORDS,
            NULL,
            HBPROBE_FPGA_SPI_WORKER_PRIORITY,
            &s_fpga_spi_worker_task,
            HBPROBE_FPGA_SPI_WORKER_CORE);
        if (ok != pdPASS) {
            s_fpga_spi_worker_task = NULL;
            hbprobe_fpga_spi_record_error(ESP_ERR_NO_MEM);
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

static esp_err_t hbprobe_fpga_spi_transfer_via_worker(
    const hbprobe_fpga_spi_xfer_request_t *req,
    uint8_t *rx,
    size_t rx_len)
{
    if (req == NULL || rx_len > HBPROBE_FPGA_SPI_MAX_XFER_BYTES ||
        (rx == NULL && rx_len != 0U)) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }

    TickType_t timeout_ticks =
        pdMS_TO_TICKS(HBPROBE_FPGA_SPI_USB_XFER_TIMEOUT_MS);
    if (timeout_ticks == 0) {
        timeout_ticks = 1;
    }
    const TickType_t start_ticks = xTaskGetTickCount();

    esp_err_t ret = hbprobe_fpga_spi_worker_ensure();
    if (ret != ESP_OK) {
        return ret;
    }

    bool worker_busy;
    bool recovery_pending;
    hbprobe_fpga_spi_worker_snapshot(&worker_busy, &recovery_pending);
    if (worker_busy && recovery_pending) {
        TickType_t elapsed = xTaskGetTickCount() - start_ticks;
        TickType_t remaining = elapsed < timeout_ticks
                                   ? timeout_ticks - elapsed
                                   : 0;
        if (remaining != 0) {
            (void)xSemaphoreTake(s_fpga_spi_worker_done_sem, remaining);
        }
        hbprobe_fpga_spi_worker_snapshot(&worker_busy, &recovery_pending);
    }

    TickType_t elapsed = xTaskGetTickCount() - start_ticks;
    if (worker_busy && elapsed >= timeout_ticks) {
        hbprobe_fpga_spi_worker_note_timeout(true, true);
        hbprobe_fpga_spi_record_error(ESP_ERR_TIMEOUT);
        hbprobe_fpga_spi_reset_controller();
        return ESP_ERR_TIMEOUT;
    }
    if (worker_busy) {
        (void)hbprobe_fpga_spi_worker_claim();
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_STATE);
        return ESP_ERR_INVALID_STATE;
    }
    if (elapsed >= timeout_ticks) {
        hbprobe_fpga_spi_worker_note_timeout(false, true);
        hbprobe_fpga_spi_record_error(ESP_ERR_TIMEOUT);
        return ESP_ERR_TIMEOUT;
    }

    while (xSemaphoreTake(s_fpga_spi_worker_done_sem, 0) == pdTRUE) {
    }

    if (!hbprobe_fpga_spi_worker_claim()) {
        hbprobe_fpga_spi_record_error(ESP_ERR_INVALID_STATE);
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_fpga_spi_worker_req, 0, sizeof(s_fpga_spi_worker_req));
    memcpy(&s_fpga_spi_worker_req, req, sizeof(s_fpga_spi_worker_req));
    memset(s_fpga_spi_worker_rx, 0, sizeof(s_fpga_spi_worker_rx));
    s_fpga_spi_worker_ret = ESP_ERR_INVALID_STATE;

    if (xSemaphoreGive(s_fpga_spi_worker_req_sem) != pdTRUE) {
        hbprobe_fpga_spi_worker_signal_failed();
        hbprobe_fpga_spi_record_error(ESP_FAIL);
        return ESP_FAIL;
    }

    elapsed = xTaskGetTickCount() - start_ticks;
    TickType_t remaining = elapsed < timeout_ticks
                               ? timeout_ticks - elapsed
                               : 0;
    if (xSemaphoreTake(s_fpga_spi_worker_done_sem, remaining) != pdTRUE) {
        hbprobe_fpga_spi_worker_note_timeout(true, true);
        hbprobe_fpga_spi_record_error(ESP_ERR_TIMEOUT);
        hbprobe_fpga_spi_reset_controller();
        return ESP_ERR_TIMEOUT;
    }

    ret = s_fpga_spi_worker_ret;
    if (ret == ESP_OK && rx_len != 0U) {
        memcpy(rx, s_fpga_spi_worker_rx, rx_len);
    }
    return ret;
}

void hbprobe_fpga_spi_get_status(hbprobe_fpga_spi_status_t *status)
{
    if (status == NULL) {
        return;
    }
    memset(status, 0, sizeof(*status));
    bool worker_busy;
    uint32_t worker_stage;
    uint32_t worker_recoveries;
    uint32_t worker_timeouts;
    uint32_t worker_busy_rejects;
    portENTER_CRITICAL(&s_fpga_spi_worker_state_mux);
    worker_busy = s_fpga_spi_worker_busy;
    worker_stage = s_fpga_spi_worker_stage;
    worker_recoveries = s_fpga_spi_worker_recovery_count;
    worker_timeouts = s_fpga_spi_worker_timeout_count;
    worker_busy_rejects = s_fpga_spi_worker_busy_reject_count;
    portEXIT_CRITICAL(&s_fpga_spi_worker_state_mux);

    status->magic = HBPROBE_FPGA_SPI_STATUS_MAGIC;
    status->version = HBPROBE_FPGA_SPI_STATUS_VERSION;
    status->reserved = (uint16_t)((worker_busy ? 1U : 0U) |
                                  (s_fpga_spi_worker_task != NULL ? 2U : 0U) |
                                  ((worker_stage & 0x3FFFU) << 2));
    status->initialized = (s_fpga_spi != NULL && s_fpga_qspi != NULL) ? 1U : 0U;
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
    status->reserved2 = HBPROBE_FPGA_SPI_XFER_F_QSPI_QUAD_WRITE |
                        HBPROBE_FPGA_SPI_XFER_F_QSPI_QUAD_READ |
                        HBPROBE_FPGA_SPI_XFER_F_SPI_WRITE |
                        HBPROBE_FPGA_SPI_XFER_F_SPI_READ |
                        ((worker_recoveries & 0xFFU) <<
                         HBPROBE_FPGA_SPI_STATUS_RECOVERY_SHIFT) |
                        ((worker_timeouts & 0xFFU) <<
                         HBPROBE_FPGA_SPI_STATUS_TIMEOUT_SHIFT) |
                        ((worker_busy_rejects & 0xFFU) <<
                         HBPROBE_FPGA_SPI_STATUS_REJECT_SHIFT);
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
            esp_err_t ret = hbprobe_fpga_spi_transfer_via_worker(
                &s_xfer_req, rx_buf, rx_len);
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
        uint32_t levels = request->wValue & 0x67U;
        esp_err_t ret = hbprobe_fpga_spi_gpio_set(levels);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_FPGA_SPI_RELEASE: {
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        if (request->bmRequestType_bit.direction != TUSB_DIR_OUT ||
            request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_DEVICE ||
            request->wValue != 0U || request->wIndex != 0U ||
            request->wLength != 0U) {
            return false;
        }
        esp_err_t ret = hbprobe_fpga_spi_release();
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    default:
        return false;
    }
}
