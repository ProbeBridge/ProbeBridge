#include "hbprobe_dap.h"

#include <string.h>

#include "DAP_config.h"
#include "DAP.h"
#include "driver/gpio.h"
#include "driver/rmt_common.h"
#include "driver/rmt_rx.h"
#include "driver/uart.h"
#include "driver/uhci.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define HBPROBE_SWO_UART UART_NUM_2
#define HBPROBE_SWO_RX_GPIO GPIO_NUM_53
#define HBPROBE_SWO_RX_BUFFER_SIZE (64 * 1024)
#define HBPROBE_SWO_UART_EVENT_QUEUE_SIZE 32
#define HBPROBE_SWO_DMA_BUFFER_SIZE 8192U
#define HBPROBE_SWO_DMA_RING_SIZE (64 * 1024U)
#define HBPROBE_SWO_RMT_RESOLUTION_HZ 20000000U
#define HBPROBE_SWO_RMT_SYMBOLS 256U
#define HBPROBE_SWO_RX_INVERT 0
#define HBPROBE_SWO_EXT_STATUS_DEBUG 0x80U

typedef enum {
    HBPROBE_SWO_RX_BACKEND_UART = 0,
    HBPROBE_SWO_RX_BACKEND_UHCI_DMA = 1,
} hbprobe_swo_rx_backend_t;

static uint8_t s_swo_transport;
static uint8_t s_swo_mode;
static uint8_t s_swo_status;
static uint32_t s_swo_baudrate = 5000000U;
static uint32_t s_swo_actual_baudrate;
static hbprobe_swo_rx_backend_t s_swo_rx_backend = HBPROBE_SWO_RX_BACKEND_UART;
static hbprobe_swo_rx_backend_t s_swo_active_rx_backend = HBPROBE_SWO_RX_BACKEND_UART;
static bool s_swo_synthetic;
static bool s_swo_uart_installed;
static bool s_swo_gpio_isr_installed;
static QueueHandle_t s_swo_uart_queue;
static uhci_controller_handle_t s_swo_uhci_ctrl;
static bool s_swo_uhci_started;
static uint8_t *s_swo_uhci_dma_buf;
static uint8_t *s_swo_uhci_ring;
static volatile uint32_t s_swo_uhci_ring_head;
static volatile uint32_t s_swo_uhci_ring_tail;
static portMUX_TYPE s_swo_uhci_ring_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_swo_gpio_edges;
static uint32_t s_swo_synthetic_seed;
static uint32_t s_swo_uart_data_events;
static uint32_t s_swo_uart_break_events;
static uint32_t s_swo_uart_buffer_full_events;
static uint32_t s_swo_uart_fifo_ovf_events;
static uint32_t s_swo_uart_frame_err_events;
static uint32_t s_swo_uart_parity_err_events;
static esp_err_t s_swo_uhci_init_err;
static esp_err_t s_swo_uhci_receive_err;
static volatile uint32_t s_swo_uhci_partial_events;
static volatile uint32_t s_swo_uhci_eof_events;
static volatile uint32_t s_swo_uhci_rx_bytes;
static volatile uint32_t s_swo_uhci_ring_dropped;
static volatile uint32_t s_swo_uhci_ring_high_water;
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

static uint32_t IRAM_ATTR swo_uhci_ring_count_unsafe(void)
{
    uint32_t head = s_swo_uhci_ring_head;
    uint32_t tail = s_swo_uhci_ring_tail;
    return (head >= tail) ? (head - tail) : (HBPROBE_SWO_DMA_RING_SIZE - tail + head);
}

static void IRAM_ATTR swo_uhci_ring_write_isr(const uint8_t *data, uint32_t len)
{
    if (s_swo_uhci_ring == NULL || data == NULL) {
        return;
    }

    portENTER_CRITICAL_ISR(&s_swo_uhci_ring_mux);
    uint32_t head = s_swo_uhci_ring_head;
    uint32_t tail = s_swo_uhci_ring_tail;
    for (uint32_t i = 0; i < len; ++i) {
        uint32_t next = head + 1U;
        if (next >= HBPROBE_SWO_DMA_RING_SIZE) {
            next = 0U;
        }
        if (next == tail) {
            s_swo_uhci_ring_dropped++;
            continue;
        }
        s_swo_uhci_ring[head] = data[i];
        head = next;
        s_swo_uhci_rx_bytes++;
    }
    s_swo_uhci_ring_head = head;
    uint32_t count = swo_uhci_ring_count_unsafe();
    if (count > s_swo_uhci_ring_high_water) {
        s_swo_uhci_ring_high_water = count;
    }
    portEXIT_CRITICAL_ISR(&s_swo_uhci_ring_mux);
}

static uint32_t swo_uhci_ring_count(void)
{
    uint32_t count;
    portENTER_CRITICAL(&s_swo_uhci_ring_mux);
    count = swo_uhci_ring_count_unsafe();
    portEXIT_CRITICAL(&s_swo_uhci_ring_mux);
    return count;
}

static uint32_t swo_uhci_ring_read(uint8_t *out, uint32_t max_len)
{
    if (s_swo_uhci_ring == NULL || out == NULL || max_len == 0U) {
        return 0;
    }

    portENTER_CRITICAL(&s_swo_uhci_ring_mux);
    uint32_t head = s_swo_uhci_ring_head;
    uint32_t tail = s_swo_uhci_ring_tail;
    uint32_t count = (head >= tail) ? (head - tail) : (HBPROBE_SWO_DMA_RING_SIZE - tail + head);
    if (count > max_len) {
        count = max_len;
    }
    for (uint32_t i = 0; i < count; ++i) {
        out[i] = s_swo_uhci_ring[tail];
        tail++;
        if (tail >= HBPROBE_SWO_DMA_RING_SIZE) {
            tail = 0U;
        }
    }
    s_swo_uhci_ring_tail = tail;
    portEXIT_CRITICAL(&s_swo_uhci_ring_mux);
    return count;
}

static bool IRAM_ATTR swo_uhci_rx_cb(uhci_controller_handle_t uhci_ctrl,
                                     const uhci_rx_event_data_t *edata,
                                     void *user_data)
{
    (void)uhci_ctrl;
    (void)user_data;
    if (edata == NULL) {
        return false;
    }
    if (edata->flags.totally_received) {
        s_swo_uhci_eof_events++;
    } else {
        s_swo_uhci_partial_events++;
    }
    swo_uhci_ring_write_isr(edata->data, (uint32_t)edata->recv_size);
    return false;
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

static bool swo_configure_uart_pins_and_baud(void)
{
    const uart_config_t uart_config = {
        .baud_rate = (int)s_swo_baudrate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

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
    s_swo_actual_baudrate = 0;
    (void)uart_get_baudrate(HBPROBE_SWO_UART, &s_swo_actual_baudrate);
    return true;
}

static bool swo_configure_debug_gpio(void)
{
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
    return true;
}

static void swo_reset_rx_counters(void)
{
    s_swo_uart_data_events = 0;
    s_swo_uart_break_events = 0;
    s_swo_uart_buffer_full_events = 0;
    s_swo_uart_fifo_ovf_events = 0;
    s_swo_uart_frame_err_events = 0;
    s_swo_uart_parity_err_events = 0;
    s_swo_uhci_init_err = ESP_OK;
    s_swo_uhci_receive_err = ESP_OK;
    s_swo_uhci_partial_events = 0;
    s_swo_uhci_eof_events = 0;
    s_swo_uhci_rx_bytes = 0;
    s_swo_uhci_ring_dropped = 0;
    s_swo_uhci_ring_high_water = 0;
}

static void swo_uhci_stop(void)
{
    if (s_swo_uhci_ctrl != NULL) {
        vTaskDelay(pdMS_TO_TICKS(5));
        esp_err_t del_err = uhci_del_controller(s_swo_uhci_ctrl);
        if (del_err == ESP_OK) {
            s_swo_uhci_ctrl = NULL;
            s_swo_uhci_started = false;
        } else {
            return;
        }
    }
    if (s_swo_uhci_dma_buf != NULL) {
        heap_caps_free(s_swo_uhci_dma_buf);
        s_swo_uhci_dma_buf = NULL;
    }
    if (s_swo_uhci_ring != NULL) {
        heap_caps_free(s_swo_uhci_ring);
        s_swo_uhci_ring = NULL;
    }
    s_swo_uhci_ring_head = 0;
    s_swo_uhci_ring_tail = 0;
}

static bool swo_uhci_start(void)
{
    swo_reset_rx_counters();
    if (!swo_configure_debug_gpio()) {
        return false;
    }
    if (!swo_configure_uart_pins_and_baud()) {
        return false;
    }

    if (s_swo_uhci_ctrl != NULL) {
        portENTER_CRITICAL(&s_swo_uhci_ring_mux);
        s_swo_uhci_ring_head = 0;
        s_swo_uhci_ring_tail = 0;
        portEXIT_CRITICAL(&s_swo_uhci_ring_mux);
        s_swo_uhci_started = true;
        return true;
    }

    s_swo_uhci_dma_buf = heap_caps_aligned_alloc(64, HBPROBE_SWO_DMA_BUFFER_SIZE,
                                                 MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_swo_uhci_ring = heap_caps_malloc(HBPROBE_SWO_DMA_RING_SIZE,
                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (s_swo_uhci_dma_buf == NULL || s_swo_uhci_ring == NULL) {
        s_swo_uhci_init_err = ESP_ERR_NO_MEM;
        swo_uhci_stop();
        return false;
    }

    portENTER_CRITICAL(&s_swo_uhci_ring_mux);
    s_swo_uhci_ring_head = 0;
    s_swo_uhci_ring_tail = 0;
    portEXIT_CRITICAL(&s_swo_uhci_ring_mux);

    uhci_controller_config_t uhci_cfg = {
        .uart_port = HBPROBE_SWO_UART,
        .tx_trans_queue_depth = 1,
        .max_transmit_size = 1024,
        .max_receive_internal_mem = HBPROBE_SWO_DMA_BUFFER_SIZE,
        .dma_burst_size = 32,
        .max_packet_receive = 0,
        .rx_eof_flags = {
            .rx_brk_eof = 0,
            .idle_eof = 0,
            .length_eof = 0,
        },
    };
    s_swo_uhci_init_err = uhci_new_controller(&uhci_cfg, &s_swo_uhci_ctrl);
    if (s_swo_uhci_init_err != ESP_OK) {
        swo_uhci_stop();
        return false;
    }

    const uhci_event_callbacks_t cbs = {
        .on_rx_trans_event = swo_uhci_rx_cb,
    };
    s_swo_uhci_init_err = uhci_register_event_callbacks(s_swo_uhci_ctrl, &cbs, NULL);
    if (s_swo_uhci_init_err != ESP_OK) {
        swo_uhci_stop();
        return false;
    }

    s_swo_uhci_receive_err = uhci_receive(s_swo_uhci_ctrl, s_swo_uhci_dma_buf,
                                          HBPROBE_SWO_DMA_BUFFER_SIZE);
    if (s_swo_uhci_receive_err != ESP_OK) {
        swo_uhci_stop();
        return false;
    }
    s_swo_uhci_started = true;
    return true;
}

static bool swo_uart_start(void)
{
    if (!s_swo_uart_installed) {
        if (uart_driver_install(HBPROBE_SWO_UART, HBPROBE_SWO_RX_BUFFER_SIZE, 0,
                                HBPROBE_SWO_UART_EVENT_QUEUE_SIZE,
                                &s_swo_uart_queue, 0) != ESP_OK) {
            return false;
        }
        s_swo_uart_installed = true;
    }

    swo_reset_rx_counters();
    if (!swo_configure_debug_gpio()) {
        return false;
    }
    if (!swo_configure_uart_pins_and_baud()) {
        return false;
    }
    (void)uart_set_rx_full_threshold(HBPROBE_SWO_UART, 32);
    (void)uart_set_rx_timeout(HBPROBE_SWO_UART, 1);
    uart_flush_input(HBPROBE_SWO_UART);
    uart_enable_rx_intr(HBPROBE_SWO_UART);
    swo_rmt_start();
    return true;
}

static void swo_uart_stop(void)
{
    swo_uhci_stop();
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

void hbprobe_swo_set_rx_backend(uint8_t backend)
{
    hbprobe_swo_rx_backend_t next = (backend == HBPROBE_SWO_RX_BACKEND_UHCI_DMA)
                                  ? HBPROBE_SWO_RX_BACKEND_UHCI_DMA
                                  : HBPROBE_SWO_RX_BACKEND_UART;
    if (s_swo_rx_backend == next) {
        return;
    }
    if ((s_swo_status & DAP_SWO_CAPTURE_ACTIVE) != 0U && !s_swo_synthetic) {
        s_swo_status = 0;
        swo_uart_stop();
    }
    s_swo_rx_backend = next;
}

static uint32_t swo_buffered_count(void)
{
    if (s_swo_active_rx_backend == HBPROBE_SWO_RX_BACKEND_UHCI_DMA) {
        return swo_uhci_ring_count();
    }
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
    if ((request[1] & 0x80U) != 0U) {
        s_swo_rx_backend = ((request[1] & 0x01U) != 0U)
                         ? HBPROBE_SWO_RX_BACKEND_UHCI_DMA
                         : HBPROBE_SWO_RX_BACKEND_UART;
    }
    if (s_swo_mode != DAP_SWO_UART) {
        response[0] = DAP_ERROR;
        return (1U << 16) | 1U;
    }

    if (active) {
        if (!s_swo_synthetic) {
            s_swo_active_rx_backend = s_swo_rx_backend;
            bool started = (s_swo_active_rx_backend == HBPROBE_SWO_RX_BACKEND_UHCI_DMA)
                         ? swo_uhci_start()
                         : swo_uart_start();
            if (!started) {
                response[0] = DAP_ERROR;
                return (1U << 16) | 1U;
            }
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
        put_u32(&response, (uint32_t)s_swo_rx_backend);
        put_u32(&response, (uint32_t)s_swo_active_rx_backend);
        put_u32(&response, (uint32_t)s_swo_uhci_started);
        put_u32(&response, (uint32_t)s_swo_uhci_init_err);
        put_u32(&response, (uint32_t)s_swo_uhci_receive_err);
        put_u32(&response, s_swo_uhci_partial_events);
        put_u32(&response, s_swo_uhci_eof_events);
        put_u32(&response, s_swo_uhci_rx_bytes);
        put_u32(&response, s_swo_uhci_ring_dropped);
        put_u32(&response, s_swo_uhci_ring_high_water);
        num += 97U;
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
    } else if (count != 0U && s_swo_active_rx_backend == HBPROBE_SWO_RX_BACKEND_UHCI_DMA) {
        count = swo_uhci_ring_read(response + 3, count);
        response[1] = (uint8_t)(count >> 0);
        response[2] = (uint8_t)(count >> 8);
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
