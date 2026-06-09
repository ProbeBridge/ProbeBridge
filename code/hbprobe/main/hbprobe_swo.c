#include "hbprobe_dap.h"

#include <string.h>

#include "DAP_config.h"
#include "DAP.h"
#include "driver/gpio.h"
#include "driver/rmt_common.h"
#include "driver/rmt_rx.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define HBPROBE_SWO_UART UART_NUM_2
#define HBPROBE_SWO_RX_GPIO GPIO_NUM_53
#define HBPROBE_SWO_RX_BUFFER_SIZE (64 * 1024)
#define HBPROBE_SWO_UART_EVENT_QUEUE_SIZE 32
#define HBPROBE_SWO_RMT_RESOLUTION_HZ 20000000U
#define HBPROBE_SWO_RMT_SYMBOLS 256U
#define HBPROBE_SWO_RX_INVERT 0
#define HBPROBE_SWO_EXT_STATUS_DEBUG 0x80U

static uint8_t s_swo_transport;
static uint8_t s_swo_mode;
static uint8_t s_swo_status;
static uint32_t s_swo_baudrate = 5000000U;
static uint32_t s_swo_actual_baudrate;
static bool s_swo_synthetic;
static bool s_swo_uart_installed;
static bool s_swo_gpio_isr_installed;
static QueueHandle_t s_swo_uart_queue;
static volatile uint32_t s_swo_gpio_edges;
static uint32_t s_swo_synthetic_seed;
static uint32_t s_swo_uart_data_events;
static uint32_t s_swo_uart_break_events;
static uint32_t s_swo_uart_buffer_full_events;
static uint32_t s_swo_uart_fifo_ovf_events;
static uint32_t s_swo_uart_frame_err_events;
static uint32_t s_swo_uart_parity_err_events;
static rmt_channel_handle_t s_swo_rmt_chan;
static bool s_swo_rmt_started;
static esp_err_t s_swo_rmt_init_err;
static esp_err_t s_swo_rmt_recv_err;
static volatile uint32_t s_swo_rmt_done_count;
static volatile uint32_t s_swo_rmt_symbol_count;
static volatile uint32_t s_swo_rmt_last_symbol_count;
static volatile uint32_t s_swo_rmt_first_symbol;
static DMA_ATTR rmt_symbol_word_t s_swo_rmt_symbols[HBPROBE_SWO_RMT_SYMBOLS] __attribute__((aligned(4)));

static void IRAM_ATTR swo_gpio_isr(void *arg)
{
    (void)arg;
    s_swo_gpio_edges++;
}

static bool IRAM_ATTR swo_rmt_done_cb(rmt_channel_handle_t channel,
                                      const rmt_rx_done_event_data_t *edata,
                                      void *user_data)
{
    (void)channel;
    (void)user_data;
    s_swo_rmt_done_count++;
    s_swo_rmt_last_symbol_count = (uint32_t)edata->num_symbols;
    s_swo_rmt_symbol_count += (uint32_t)edata->num_symbols;
    if (edata->num_symbols > 0U && edata->received_symbols != NULL) {
        s_swo_rmt_first_symbol = edata->received_symbols[0].val;
    }
    return false;
}

static void put_u32(uint8_t **response, uint32_t value)
{
    *(*response)++ = (uint8_t)(value >> 0);
    *(*response)++ = (uint8_t)(value >> 8);
    *(*response)++ = (uint8_t)(value >> 16);
    *(*response)++ = (uint8_t)(value >> 24);
}

static void swo_uart_drain_events(void)
{
    if (s_swo_uart_queue == NULL) {
        return;
    }
    uart_event_t event;
    while (xQueueReceive(s_swo_uart_queue, &event, 0) == pdTRUE) {
        switch (event.type) {
        case UART_DATA:
            s_swo_uart_data_events++;
            break;
        case UART_BREAK:
        case UART_DATA_BREAK:
            s_swo_uart_break_events++;
            break;
        case UART_BUFFER_FULL:
            s_swo_uart_buffer_full_events++;
            break;
        case UART_FIFO_OVF:
            s_swo_uart_fifo_ovf_events++;
            break;
        case UART_FRAME_ERR:
            s_swo_uart_frame_err_events++;
            break;
        case UART_PARITY_ERR:
            s_swo_uart_parity_err_events++;
            break;
        default:
            break;
        }
    }
}

static void swo_rmt_stop(void)
{
    if (s_swo_rmt_chan != NULL) {
        if (s_swo_rmt_started) {
            (void)rmt_disable(s_swo_rmt_chan);
            s_swo_rmt_started = false;
        }
        (void)rmt_del_channel(s_swo_rmt_chan);
        s_swo_rmt_chan = NULL;
    }
}

static void swo_rmt_start(void)
{
    if (s_swo_rmt_chan != NULL) {
        return;
    }

    s_swo_rmt_init_err = ESP_OK;
    s_swo_rmt_recv_err = ESP_OK;
    s_swo_rmt_done_count = 0;
    s_swo_rmt_symbol_count = 0;
    s_swo_rmt_last_symbol_count = 0;
    s_swo_rmt_first_symbol = 0;

    rmt_rx_channel_config_t rx_cfg = {
        .gpio_num = HBPROBE_SWO_RX_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = HBPROBE_SWO_RMT_RESOLUTION_HZ,
        .mem_block_symbols = HBPROBE_SWO_RMT_SYMBOLS,
        .intr_priority = 0,
        .flags.with_dma = 1,
    };
    s_swo_rmt_init_err = rmt_new_rx_channel(&rx_cfg, &s_swo_rmt_chan);
    if (s_swo_rmt_init_err != ESP_OK) {
        rx_cfg.flags.with_dma = 0;
        s_swo_rmt_init_err = rmt_new_rx_channel(&rx_cfg, &s_swo_rmt_chan);
    }
    if (s_swo_rmt_init_err != ESP_OK) {
        s_swo_rmt_chan = NULL;
        return;
    }

    const rmt_rx_event_callbacks_t cbs = {
        .on_recv_done = swo_rmt_done_cb,
    };
    s_swo_rmt_init_err = rmt_rx_register_event_callbacks(s_swo_rmt_chan, &cbs, NULL);
    if (s_swo_rmt_init_err != ESP_OK) {
        swo_rmt_stop();
        return;
    }
    s_swo_rmt_init_err = rmt_enable(s_swo_rmt_chan);
    if (s_swo_rmt_init_err != ESP_OK) {
        swo_rmt_stop();
        return;
    }
    s_swo_rmt_started = true;

    const rmt_receive_config_t rx_config = {
        .signal_range_min_ns = 40,
        .signal_range_max_ns = 1000000,
        .flags.en_partial_rx = 1,
    };
    s_swo_rmt_recv_err = rmt_receive(s_swo_rmt_chan, s_swo_rmt_symbols,
                                     sizeof(s_swo_rmt_symbols), &rx_config);
}

static bool swo_uart_start(void)
{
    const uart_config_t uart_config = {
        .baud_rate = (int)s_swo_baudrate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    if (!s_swo_uart_installed) {
        if (uart_driver_install(HBPROBE_SWO_UART, HBPROBE_SWO_RX_BUFFER_SIZE, 0,
                                HBPROBE_SWO_UART_EVENT_QUEUE_SIZE,
                                &s_swo_uart_queue, 0) != ESP_OK) {
            return false;
        }
        s_swo_uart_installed = true;
    }

    s_swo_uart_data_events = 0;
    s_swo_uart_break_events = 0;
    s_swo_uart_buffer_full_events = 0;
    s_swo_uart_fifo_ovf_events = 0;
    s_swo_uart_frame_err_events = 0;
    s_swo_uart_parity_err_events = 0;

    const gpio_config_t swo_gpio_config = {
        .pin_bit_mask = BIT64(HBPROBE_SWO_RX_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    (void)gpio_config(&swo_gpio_config);
    esp_err_t isr_err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
        return false;
    }
    if (!s_swo_gpio_isr_installed) {
        s_swo_gpio_edges = 0;
        if (gpio_isr_handler_add(HBPROBE_SWO_RX_GPIO, swo_gpio_isr, NULL) != ESP_OK) {
            return false;
        }
        s_swo_gpio_isr_installed = true;
    }

    if (uart_param_config(HBPROBE_SWO_UART, &uart_config) != ESP_OK ||
        uart_set_pin(HBPROBE_SWO_UART, UART_PIN_NO_CHANGE, HBPROBE_SWO_RX_GPIO,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        return false;
    }
#if HBPROBE_SWO_RX_INVERT
    if (uart_set_line_inverse(HBPROBE_SWO_UART, UART_SIGNAL_RXD_INV) != ESP_OK) {
        return false;
    }
#else
    (void)uart_set_line_inverse(HBPROBE_SWO_UART, 0);
#endif
    (void)uart_set_rx_full_threshold(HBPROBE_SWO_UART, 32);
    (void)uart_set_rx_timeout(HBPROBE_SWO_UART, 1);
    uart_flush_input(HBPROBE_SWO_UART);
    s_swo_actual_baudrate = 0;
    (void)uart_get_baudrate(HBPROBE_SWO_UART, &s_swo_actual_baudrate);
    uart_enable_rx_intr(HBPROBE_SWO_UART);
    swo_rmt_start();
    return true;
}

static void swo_uart_stop(void)
{
    if (s_swo_gpio_isr_installed) {
        gpio_isr_handler_remove(HBPROBE_SWO_RX_GPIO);
        s_swo_gpio_isr_installed = false;
    }
    if (s_swo_uart_installed) {
        uart_disable_rx_intr(HBPROBE_SWO_UART);
        uart_flush_input(HBPROBE_SWO_UART);
        uart_driver_delete(HBPROBE_SWO_UART);
        s_swo_uart_installed = false;
        s_swo_uart_queue = NULL;
    }
    swo_rmt_stop();
}

void hbprobe_swo_uart_init(void)
{
    s_swo_uart_installed = false;
}

void hbprobe_swo_set_synthetic(bool enabled)
{
    s_swo_synthetic = enabled;
    s_swo_synthetic_seed = 0;
    if (enabled) {
        s_swo_transport = 1U;
        s_swo_mode = DAP_SWO_UART;
        s_swo_status = DAP_SWO_CAPTURE_ACTIVE;
    }
}

static uint32_t swo_buffered_count(void)
{
    if (!s_swo_uart_installed) {
        return 0;
    }
    swo_uart_drain_events();
    size_t count = 0;
    uart_get_buffered_data_len(HBPROBE_SWO_UART, &count);
    if (count > 0xFFFFFFFFU) {
        count = 0xFFFFFFFFU;
    }
    return (uint32_t)count;
}

uint32_t SWO_Transport(const uint8_t *request, uint8_t *response)
{
    uint8_t transport = request[0];
    if ((s_swo_status & DAP_SWO_CAPTURE_ACTIVE) == 0U &&
        (transport == 0U || transport == 1U)) {
        s_swo_transport = transport;
        response[0] = DAP_OK;
    } else {
        response[0] = DAP_ERROR;
    }
    return (1U << 16) | 1U;
}

uint32_t SWO_Mode(const uint8_t *request, uint8_t *response)
{
    uint8_t mode = request[0];
    if (mode == DAP_SWO_OFF || mode == DAP_SWO_UART) {
        s_swo_mode = mode;
        s_swo_status = 0;
        if (mode == DAP_SWO_OFF) {
            swo_uart_stop();
        }
        response[0] = DAP_OK;
    } else {
        response[0] = DAP_ERROR;
    }
    return (1U << 16) | 1U;
}

uint32_t SWO_Baudrate(const uint8_t *request, uint8_t *response)
{
    uint32_t baudrate = ((uint32_t)request[0] << 0) |
                        ((uint32_t)request[1] << 8) |
                        ((uint32_t)request[2] << 16) |
                        ((uint32_t)request[3] << 24);
    if (baudrate > SWO_UART_MAX_BAUDRATE) {
        baudrate = SWO_UART_MAX_BAUDRATE;
    }
    if (baudrate == 0 || s_swo_mode != DAP_SWO_UART) {
        baudrate = 0;
    } else if (!s_swo_uart_installed || uart_set_baudrate(HBPROBE_SWO_UART, baudrate) == ESP_OK) {
        s_swo_baudrate = baudrate;
        if (s_swo_uart_installed) {
            s_swo_actual_baudrate = 0;
            (void)uart_get_baudrate(HBPROBE_SWO_UART, &s_swo_actual_baudrate);
        }
    } else {
        baudrate = 0;
    }

    response[0] = (uint8_t)(baudrate >> 0);
    response[1] = (uint8_t)(baudrate >> 8);
    response[2] = (uint8_t)(baudrate >> 16);
    response[3] = (uint8_t)(baudrate >> 24);
    return (4U << 16) | 4U;
}

uint32_t SWO_Control(const uint8_t *request, uint8_t *response)
{
    uint8_t active = request[0] & DAP_SWO_CAPTURE_ACTIVE;
    if (s_swo_mode != DAP_SWO_UART) {
        response[0] = DAP_ERROR;
        return (1U << 16) | 1U;
    }

    if (active) {
        if (!s_swo_synthetic && !swo_uart_start()) {
            response[0] = DAP_ERROR;
            return (1U << 16) | 1U;
        }
        s_swo_status = DAP_SWO_CAPTURE_ACTIVE;
    } else {
        s_swo_status = 0;
        if (!s_swo_synthetic) {
            swo_uart_stop();
        }
    }
    response[0] = DAP_OK;
    return (1U << 16) | 1U;
}

uint32_t SWO_Status(uint8_t *response)
{
    uint32_t count = swo_buffered_count();
    response[0] = s_swo_status;
    response[1] = (uint8_t)(count >> 0);
    response[2] = (uint8_t)(count >> 8);
    response[3] = (uint8_t)(count >> 16);
    response[4] = (uint8_t)(count >> 24);
    return 5U;
}

uint32_t SWO_ExtendedStatus(const uint8_t *request, uint8_t *response)
{
    uint32_t count = swo_buffered_count();
    uint32_t num = 0;
    if (request[0] & 0x01U) {
        *response++ = s_swo_status;
        num += 1U;
    }
    if (request[0] & 0x02U) {
        *response++ = (uint8_t)(count >> 0);
        *response++ = (uint8_t)(count >> 8);
        *response++ = (uint8_t)(count >> 16);
        *response++ = (uint8_t)(count >> 24);
        num += 4U;
    }
    if (request[0] & HBPROBE_SWO_EXT_STATUS_DEBUG) {
        uint32_t edges = s_swo_gpio_edges;
        *response++ = (uint8_t)gpio_get_level(HBPROBE_SWO_RX_GPIO);
        put_u32(&response, edges);
        put_u32(&response, s_swo_actual_baudrate);
        put_u32(&response, s_swo_uart_data_events);
        put_u32(&response, s_swo_uart_break_events);
        put_u32(&response, s_swo_uart_buffer_full_events);
        put_u32(&response, s_swo_uart_fifo_ovf_events);
        put_u32(&response, s_swo_uart_frame_err_events);
        put_u32(&response, s_swo_uart_parity_err_events);
        put_u32(&response, (uint32_t)s_swo_rmt_init_err);
        put_u32(&response, (uint32_t)s_swo_rmt_recv_err);
        put_u32(&response, s_swo_rmt_done_count);
        put_u32(&response, s_swo_rmt_symbol_count);
        put_u32(&response, s_swo_rmt_last_symbol_count);
        put_u32(&response, s_swo_rmt_first_symbol);
        num += 57U;
    }
    return (1U << 16) | num;
}

uint32_t SWO_Data(const uint8_t *request, uint8_t *response)
{
    uint32_t requested = ((uint32_t)request[0] << 0) |
                         ((uint32_t)request[1] << 8);
    if (requested > (DAP_PACKET_SIZE - 4U)) {
        requested = DAP_PACKET_SIZE - 4U;
    }

    uint32_t available = (s_swo_transport == 1U)
                       ? (s_swo_synthetic ? requested : swo_buffered_count())
                       : 0U;
    uint32_t count = available < requested ? available : requested;

    response[0] = s_swo_status;
    response[1] = (uint8_t)(count >> 0);
    response[2] = (uint8_t)(count >> 8);
    if (count != 0U && s_swo_synthetic) {
        for (uint32_t i = 0; i < count; ++i) {
            response[3 + i] = (uint8_t)(s_swo_synthetic_seed++);
        }
    } else if (count != 0U) {
        int got = uart_read_bytes(HBPROBE_SWO_UART, response + 3, count, 0);
        if (got < 0) {
            got = 0;
        }
        count = (uint32_t)got;
        response[1] = (uint8_t)(count >> 0);
        response[2] = (uint8_t)(count >> 8);
    }

    return (2U << 16) | (3U + count);
}

uint32_t SWO_Mode_UART(uint32_t enable)
{
    if (!enable) {
        s_swo_status = 0;
        swo_uart_stop();
    }
    return 1U;
}

uint32_t SWO_Baudrate_UART(uint32_t baudrate)
{
    uint8_t req[4] = {
        (uint8_t)(baudrate >> 0),
        (uint8_t)(baudrate >> 8),
        (uint8_t)(baudrate >> 16),
        (uint8_t)(baudrate >> 24),
    };
    uint8_t resp[4];
    SWO_Baudrate(req, resp);
    return ((uint32_t)resp[0] << 0) |
           ((uint32_t)resp[1] << 8) |
           ((uint32_t)resp[2] << 16) |
           ((uint32_t)resp[3] << 24);
}

uint32_t SWO_Control_UART(uint32_t active)
{
    uint8_t req = active ? DAP_SWO_CAPTURE_ACTIVE : 0U;
    uint8_t resp;
    SWO_Control(&req, &resp);
    return resp == DAP_OK ? 1U : 0U;
}

void SWO_Capture_UART(uint8_t *buf, uint32_t num)
{
    (void)buf;
    (void)num;
}

uint32_t SWO_GetCount_UART(void)
{
    return swo_buffered_count();
}
