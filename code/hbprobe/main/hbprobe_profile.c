#include "hbprobe_profile.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "DAP_config.h"
#include "driver/uart.h"
#include "esp_cpu.h"
#include "esp_err.h"

#define PROFILE_UART UART_NUM_0
#define PROFILE_UART_BAUD 3000000
#define PROFILE_TX_BUF_SIZE 4096
#define PROFILE_LINE_COUNT 16
#define PROFILE_LINE_SIZE 160

typedef struct {
    uint16_t len;
    char text[PROFILE_LINE_SIZE];
} profile_line_t;

static profile_line_t s_lines[PROFILE_LINE_COUNT];
static uint32_t s_line_wr;
static uint32_t s_line_rd;
static uint32_t s_drop_count;
static uint32_t s_packet_seq;
static uint32_t s_current_seq;
static uint32_t s_sample_div = 64;
static bool s_enabled;
static bool s_current_sampled;
static bool s_uart_ready;

static uint32_t cycles_to_us(uint32_t cycles)
{
    return cycles / (CPU_CLOCK / 1000000U);
}

uint32_t IRAM_ATTR hbprobe_profile_stamp(void)
{
    return esp_cpu_get_cycle_count();
}

static void profile_enqueue(const char *fmt, ...)
{
    if (!s_enabled || !s_current_sampled) {
        return;
    }

    uint32_t next = (s_line_wr + 1U) % PROFILE_LINE_COUNT;
    if (next == s_line_rd) {
        s_drop_count++;
        return;
    }

    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(s_lines[s_line_wr].text, PROFILE_LINE_SIZE, fmt, ap);
    va_end(ap);

    if (len <= 0) {
        return;
    }
    if (len >= PROFILE_LINE_SIZE) {
        len = PROFILE_LINE_SIZE - 1;
        s_lines[s_line_wr].text[len - 1] = '\n';
        s_lines[s_line_wr].text[len] = '\0';
    }
    s_lines[s_line_wr].len = (uint16_t)len;
    s_line_wr = next;
}

static void profile_flush(void)
{
    if (!s_uart_ready) {
        return;
    }

    while (s_line_rd != s_line_wr) {
        size_t free_size = 0;
        if (uart_get_tx_buffer_free_size(PROFILE_UART, &free_size) != ESP_OK ||
            free_size < s_lines[s_line_rd].len) {
            break;
        }
        uart_write_bytes(PROFILE_UART, s_lines[s_line_rd].text, s_lines[s_line_rd].len);
        s_line_rd = (s_line_rd + 1U) % PROFILE_LINE_COUNT;
    }
}

void hbprobe_profile_uart_init(void)
{
    const uart_config_t uart_config = {
        .baud_rate = PROFILE_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t err = uart_driver_install(PROFILE_UART, 256, PROFILE_TX_BUF_SIZE, 0, NULL, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return;
    }
    if (uart_param_config(PROFILE_UART, &uart_config) != ESP_OK) {
        return;
    }
    (void)uart_set_baudrate(PROFILE_UART, PROFILE_UART_BAUD);
    s_uart_ready = true;
}

void hbprobe_profile_set(bool enabled, uint32_t sample_div)
{
    s_enabled = enabled;
    s_current_sampled = false;
    s_packet_seq = 0;
    s_current_seq = 0;
    s_line_wr = 0;
    s_line_rd = 0;
    s_drop_count = 0;
    s_sample_div = sample_div == 0 ? 64 : sample_div;

    if (s_uart_ready) {
        char line[96];
        int len = snprintf(line, sizeof(line), "P profile %s div=%lu baud=%u\n",
                           s_enabled ? "on" : "off",
                           (unsigned long)s_sample_div,
                           PROFILE_UART_BAUD);
        if (len > 0) {
            uart_write_bytes(PROFILE_UART, line, len);
        }
    }
}

bool hbprobe_profile_packet_begin(uint8_t cmd)
{
    (void)cmd;
    if (!s_enabled) {
        s_current_sampled = false;
        return false;
    }

    s_packet_seq++;
    s_current_seq = s_packet_seq;
    s_current_sampled = (s_sample_div <= 1U) || ((s_packet_seq % s_sample_div) == 0U);
    return s_current_sampled;
}

void hbprobe_profile_dap_cmd(uint8_t cmd, uint32_t count, uint32_t status,
                             uint32_t start_cycle, uint32_t end_cycle)
{
    if (!s_enabled || !s_current_sampled) {
        return;
    }

    uint32_t cycles = end_cycle - start_cycle;
    profile_enqueue("P%lu dap cmd=%02x cnt=%lu stat=%02lx cyc=%lu us=%lu\n",
                    (unsigned long)s_current_seq,
                    (unsigned)cmd,
                    (unsigned long)count,
                    (unsigned long)status,
                    (unsigned long)cycles,
                    (unsigned long)cycles_to_us(cycles));
}

void hbprobe_profile_packet_end(uint8_t cmd, uint16_t req_len, uint16_t resp_len,
                                uint32_t msync_cycles, uint32_t exec_cycles,
                                uint32_t submit_cycles, uint32_t total_cycles,
                                uint32_t free_count, uint32_t send_count)
{
    if (!s_enabled || !s_current_sampled) {
        return;
    }

    profile_enqueue("P%lu pkt cmd=%02x req=%u resp=%u msync_us=%lu exec_us=%lu submit_us=%lu total_us=%lu free=%lu send=%lu drop=%lu\n",
                    (unsigned long)s_current_seq,
                    (unsigned)cmd,
                    (unsigned)req_len,
                    (unsigned)resp_len,
                    (unsigned long)cycles_to_us(msync_cycles),
                    (unsigned long)cycles_to_us(exec_cycles),
                    (unsigned long)cycles_to_us(submit_cycles),
                    (unsigned long)cycles_to_us(total_cycles),
                    (unsigned long)free_count,
                    (unsigned long)send_count,
                    (unsigned long)s_drop_count);
    s_current_sampled = false;
    profile_flush();
}
