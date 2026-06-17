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
#define PROFILE_LINE_COUNT 24
#define PROFILE_LINE_SIZE 192
#define PROFILE_STATUS_MAGIC 0x50524f46U
#define PROFILE_STATUS_VERSION 1U
#define PROFILE_TEXT_FLAG 0x80000000U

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
static uint32_t s_current_packet_start;
static uint32_t s_current_packet_inter_cycles;
static uint32_t s_last_packet_done;
static uint32_t s_sample_div = 64;
static bool s_enabled;
static bool s_current_sampled;
static bool s_uart_ready;
static bool s_text_enabled;

typedef struct {
    uint32_t count;
    uint32_t total_cycles;
    uint32_t min_cycles;
    uint32_t max_cycles;
} profile_accum_t;

typedef struct {
    profile_accum_t packet_inter;
    profile_accum_t packet_exec;
    profile_accum_t dap_cmd;
    profile_accum_t swd_xfer;
    profile_accum_t swd_gap;
    profile_accum_t execute_commands_subcmd;
    profile_accum_t dap_transfer_req;
    profile_accum_t dap_transfer_block_req;
    uint32_t sampled_packet_count;
} profile_summary_t;

typedef struct {
    uint32_t count;
    uint32_t total_cycles;
    uint32_t min_cycles;
    uint32_t max_cycles;
    uint32_t gap_count;
    uint32_t total_gap_cycles;
    uint32_t min_gap_cycles;
    uint32_t max_gap_cycles;
    uint32_t last_end_cycle;
} profile_swd_stats_t;

static profile_swd_stats_t s_swd_stats;
static profile_summary_t s_summary;

static uint32_t cycles_to_us(uint32_t cycles)
{
    return cycles / (CPU_CLOCK / 1000000U);
}

static void profile_accum_add(profile_accum_t *accum, uint32_t cycles)
{
    if (accum->count == 0U || cycles < accum->min_cycles) {
        accum->min_cycles = cycles;
    }
    if (cycles > accum->max_cycles) {
        accum->max_cycles = cycles;
    }
    accum->total_cycles += cycles;
    accum->count++;
}

static uint32_t profile_accum_avg(const profile_accum_t *accum)
{
    return accum->count == 0U ? 0U : (accum->total_cycles / accum->count);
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
    if (!s_text_enabled) {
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
    s_text_enabled = (sample_div & PROFILE_TEXT_FLAG) != 0U;
    sample_div &= ~PROFILE_TEXT_FLAG;
    s_current_sampled = false;
    s_packet_seq = 0;
    s_current_seq = 0;
    s_line_wr = 0;
    s_line_rd = 0;
    s_drop_count = 0;
    s_current_packet_start = 0;
    s_current_packet_inter_cycles = 0;
    s_last_packet_done = 0;
    memset(&s_swd_stats, 0, sizeof(s_swd_stats));
    memset(&s_summary, 0, sizeof(s_summary));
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
    uint32_t now = hbprobe_profile_stamp();
    if (!s_enabled) {
        s_current_sampled = false;
        s_current_packet_start = now;
        return false;
    }

    s_packet_seq++;
    s_current_seq = s_packet_seq;
    s_current_sampled = (s_sample_div <= 1U) || ((s_packet_seq % s_sample_div) == 0U);
    if (s_current_sampled) {
        s_summary.sampled_packet_count++;
    }
    s_current_packet_start = now;
    s_current_packet_inter_cycles = s_last_packet_done == 0U ? 0U : now - s_last_packet_done;
    return s_current_sampled;
}

bool hbprobe_profile_current_sampled(void)
{
    return s_enabled && s_current_sampled;
}

void hbprobe_profile_swd_stats_reset(void)
{
    if (!hbprobe_profile_current_sampled()) {
        return;
    }
    memset(&s_swd_stats, 0, sizeof(s_swd_stats));
}

void hbprobe_profile_swd_transfer(uint32_t start_cycle, uint32_t end_cycle)
{
    if (!hbprobe_profile_current_sampled()) {
        return;
    }

    uint32_t cycles = end_cycle - start_cycle;
    if (s_swd_stats.count == 0U || cycles < s_swd_stats.min_cycles) {
        s_swd_stats.min_cycles = cycles;
    }
    if (cycles > s_swd_stats.max_cycles) {
        s_swd_stats.max_cycles = cycles;
    }
    s_swd_stats.total_cycles += cycles;
    s_swd_stats.count++;
    profile_accum_add(&s_summary.swd_xfer, cycles);

    if (s_swd_stats.last_end_cycle != 0U) {
        uint32_t gap = start_cycle - s_swd_stats.last_end_cycle;
        if (s_swd_stats.gap_count == 0U || gap < s_swd_stats.min_gap_cycles) {
            s_swd_stats.min_gap_cycles = gap;
        }
        if (gap > s_swd_stats.max_gap_cycles) {
            s_swd_stats.max_gap_cycles = gap;
        }
        s_swd_stats.total_gap_cycles += gap;
        s_swd_stats.gap_count++;
        profile_accum_add(&s_summary.swd_gap, gap);
    }
    s_swd_stats.last_end_cycle = end_cycle;
}

void hbprobe_profile_execute_commands(uint32_t count)
{
    if (!s_enabled || !s_current_sampled) {
        return;
    }
    profile_accum_add(&s_summary.execute_commands_subcmd, count);
}

void hbprobe_profile_dap_cmd(uint8_t cmd, uint32_t count, uint32_t status,
                             uint32_t start_cycle, uint32_t end_cycle)
{
    if (!s_enabled || !s_current_sampled) {
        return;
    }

    uint32_t cycles = end_cycle - start_cycle;
    profile_accum_add(&s_summary.dap_cmd, cycles);
    if (cmd == 0x05U) {
        profile_accum_add(&s_summary.dap_transfer_req, count);
    } else if (cmd == 0x06U) {
        profile_accum_add(&s_summary.dap_transfer_block_req, count);
    }
    profile_enqueue("P%lu dap cmd=%02x cnt=%lu stat=%02lx cyc=%lu us=%lu\n",
                    (unsigned long)s_current_seq,
                    (unsigned)cmd,
                    (unsigned long)count,
                    (unsigned long)status,
                    (unsigned long)cycles,
                    (unsigned long)cycles_to_us(cycles));
    if (s_swd_stats.count != 0U) {
        uint32_t avg_cycles = s_swd_stats.total_cycles / s_swd_stats.count;
        uint32_t avg_gap_cycles = s_swd_stats.gap_count == 0U ? 0U :
                                  s_swd_stats.total_gap_cycles / s_swd_stats.gap_count;
        profile_enqueue("P%lu swd n=%lu xfer_us=%lu/%lu/%lu gap_n=%lu gap_us=%lu/%lu/%lu\n",
                        (unsigned long)s_current_seq,
                        (unsigned long)s_swd_stats.count,
                        (unsigned long)cycles_to_us(s_swd_stats.min_cycles),
                        (unsigned long)cycles_to_us(avg_cycles),
                        (unsigned long)cycles_to_us(s_swd_stats.max_cycles),
                        (unsigned long)s_swd_stats.gap_count,
                        (unsigned long)cycles_to_us(s_swd_stats.min_gap_cycles),
                        (unsigned long)cycles_to_us(avg_gap_cycles),
                        (unsigned long)cycles_to_us(s_swd_stats.max_gap_cycles));
    }
}

void hbprobe_profile_packet_end(uint8_t cmd, uint16_t req_len, uint16_t resp_len,
                                uint32_t msync_cycles, uint32_t exec_cycles,
                                uint32_t submit_cycles, uint32_t total_cycles,
                                uint32_t free_count, uint32_t send_count)
{
    if (s_current_packet_start != 0U) {
        s_last_packet_done = s_current_packet_start + total_cycles;
    }
    if (s_enabled) {
        if (s_current_packet_inter_cycles != 0U) {
            profile_accum_add(&s_summary.packet_inter, s_current_packet_inter_cycles);
        }
        profile_accum_add(&s_summary.packet_exec, exec_cycles);
    }
    if (!s_enabled || !s_current_sampled) {
        return;
    }

    profile_enqueue("P%lu pkt cmd=%02x req=%u resp=%u inter_us=%lu msync_us=%lu exec_us=%lu submit_us=%lu total_us=%lu free=%lu send=%lu drop=%lu\n",
                    (unsigned long)s_current_seq,
                    (unsigned)cmd,
                    (unsigned)req_len,
                    (unsigned)resp_len,
                    (unsigned long)cycles_to_us(s_current_packet_inter_cycles),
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

void hbprobe_profile_get_status(hbprobe_profile_status_t *status)
{
    if (status == NULL) {
        return;
    }
    memset(status, 0, sizeof(*status));
    status->magic = PROFILE_STATUS_MAGIC;
    status->version = PROFILE_STATUS_VERSION;
    status->enabled = s_enabled ? 1U : 0U;
    status->sample_div = s_sample_div;
    status->packet_count = s_packet_seq;
    status->sampled_packet_count = s_summary.sampled_packet_count;
    status->packet_inter_count = s_summary.packet_inter.count;
    status->packet_inter_min_cycles = s_summary.packet_inter.min_cycles;
    status->packet_inter_avg_cycles = profile_accum_avg(&s_summary.packet_inter);
    status->packet_inter_max_cycles = s_summary.packet_inter.max_cycles;
    status->packet_exec_count = s_summary.packet_exec.count;
    status->packet_exec_min_cycles = s_summary.packet_exec.min_cycles;
    status->packet_exec_avg_cycles = profile_accum_avg(&s_summary.packet_exec);
    status->packet_exec_max_cycles = s_summary.packet_exec.max_cycles;
    status->dap_cmd_count = s_summary.dap_cmd.count;
    status->dap_cmd_min_cycles = s_summary.dap_cmd.min_cycles;
    status->dap_cmd_avg_cycles = profile_accum_avg(&s_summary.dap_cmd);
    status->dap_cmd_max_cycles = s_summary.dap_cmd.max_cycles;
    status->swd_xfer_count = s_summary.swd_xfer.count;
    status->swd_xfer_min_cycles = s_summary.swd_xfer.min_cycles;
    status->swd_xfer_avg_cycles = profile_accum_avg(&s_summary.swd_xfer);
    status->swd_xfer_max_cycles = s_summary.swd_xfer.max_cycles;
    status->swd_gap_count = s_summary.swd_gap.count;
    status->swd_gap_min_cycles = s_summary.swd_gap.min_cycles;
    status->swd_gap_avg_cycles = profile_accum_avg(&s_summary.swd_gap);
    status->swd_gap_max_cycles = s_summary.swd_gap.max_cycles;
    status->drop_count = s_drop_count;
    status->text_enabled = s_text_enabled ? 1U : 0U;
    status->execute_commands_count = s_summary.execute_commands_subcmd.count;
    status->execute_commands_min_subcmd = s_summary.execute_commands_subcmd.min_cycles;
    status->execute_commands_avg_subcmd = profile_accum_avg(&s_summary.execute_commands_subcmd);
    status->execute_commands_max_subcmd = s_summary.execute_commands_subcmd.max_cycles;
    status->dap_transfer_count = s_summary.dap_transfer_req.count;
    status->dap_transfer_min_req = s_summary.dap_transfer_req.min_cycles;
    status->dap_transfer_avg_req = profile_accum_avg(&s_summary.dap_transfer_req);
    status->dap_transfer_max_req = s_summary.dap_transfer_req.max_cycles;
    status->dap_transfer_block_count = s_summary.dap_transfer_block_req.count;
    status->dap_transfer_block_min_req = s_summary.dap_transfer_block_req.min_cycles;
    status->dap_transfer_block_avg_req = profile_accum_avg(&s_summary.dap_transfer_block_req);
    status->dap_transfer_block_max_req = s_summary.dap_transfer_block_req.max_cycles;
}
