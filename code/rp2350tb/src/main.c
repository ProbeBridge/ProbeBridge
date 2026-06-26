#include <stdio.h>
#include <string.h>

#include "hardware/gpio.h"
#include "parallel_tx.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "usb_hid_boot.h"

#define HID_CMD_CONFIG 0x20u
#define HID_CMD_START  0x21u
#define HID_CMD_STOP   0x22u
#define HID_CMD_STATUS 0x23u
#define HID_CMD_SEED   0x24u
#define HID_CMD_GPIO_DRIVE 0x25u
#define HID_CMD_WAVE_WRITE 0x26u
#define HID_CMD_WAVE_CLEAR 0x27u

#define HID_RESP_STATUS 0xa3u
#define HID_RESP_ACK    0xacu
#define CONSOLE_LINE_MAX 96u
#define GPIO_DRIVE_DEFAULT_US 1000u
#define GPIO_DRIVE_MAX_US 1000000u

static parallel_tx_t tx;
static char console_line[CONSOLE_LINE_MAX];
static uint32_t console_line_len;

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8u);
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
}

static void write_le16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8u);
}

static void write_le32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8u);
    p[2] = (uint8_t)(value >> 16u);
    p[3] = (uint8_t)(value >> 24u);
}

static void send_ack(uint8_t command, uint8_t status) {
    uint8_t response[64] = {0};
    response[0] = HID_RESP_ACK;
    response[1] = command;
    response[2] = status;
    usb_hid_boot_send_app_report(response, sizeof(response));
}

static void send_status(void) {
    parallel_tx_status_t status;
    uint8_t response[64] = {0};

    parallel_tx_get_status(&tx, &status);
    response[0] = HID_RESP_STATUS;
    response[1] = status.running ? 1u : 0u;
    response[2] = (uint8_t)status.config.mode;
    response[3] = (uint8_t)status.config.edge;
    write_le32(&response[4], status.config.clk_hz);
    write_le32(&response[8], status.config.seed);
    write_le16(&response[12], status.config.counter_start);
    write_le32(&response[14], status.rng_state);
    write_le16(&response[18], status.counter_value);
    write_le32(&response[20], status.samples_loaded);
    write_le32(&response[24], status.dma_blocks);
    response[28] = status.dma_busy ? 1u : 0u;
    response[29] = status.pio_fifo_empty ? 1u : 0u;
    write_le32(&response[30], status.config.burst_words);
    write_le32(&response[34], status.samples_sent);
    write_le32(&response[38], status.samples_remaining);
    write_le32(&response[42], status.sys_clk_hz);
    write_le32(&response[46], status.actual_clk_hz);
    write_le16(&response[50], status.pio_clkdiv);
    usb_hid_boot_send_app_report(response, sizeof(response));
}

static void handle_config(const uint8_t *report, uint16_t size) {
    if (size < 13u) {
        send_ack(HID_CMD_CONFIG, 1u);
        return;
    }

    parallel_tx_config_t config = {
        .mode = (parallel_tx_mode_t)report[1],
        .edge = (parallel_tx_edge_t)report[2],
        .clk_hz = read_le32(&report[3]),
        .seed = read_le32(&report[7]),
        .counter_start = read_le16(&report[11]),
        .burst_words = size >= 17u ? read_le32(&report[13]) : PARALLEL_TX_BUFFER_WORDS,
    };
    parallel_tx_set_config(&tx, &config);
    parallel_tx_status_t status;
    parallel_tx_get_status(&tx, &status);
    printf("config mode=%u edge=%u requested_clk=%lu actual_clk=%lu sys_clk=%lu pio_clkdiv=%u seed=0x%08lx counter_start=0x%04x burst_words=%lu\r\n",
           (unsigned)status.config.mode,
           (unsigned)status.config.edge,
           status.config.clk_hz,
           status.actual_clk_hz,
           status.sys_clk_hz,
           status.pio_clkdiv,
           status.config.seed,
           status.config.counter_start,
           status.config.burst_words);
    send_ack(HID_CMD_CONFIG, 0u);
}

static void handle_seed(const uint8_t *report, uint16_t size) {
    if (size < 5u) {
        send_ack(HID_CMD_SEED, 1u);
        return;
    }

    parallel_tx_status_t status;
    parallel_tx_get_status(&tx, &status);
    status.config.seed = read_le32(&report[1]);
    parallel_tx_set_config(&tx, &status.config);
    printf("seed=0x%08lx\r\n", status.config.seed);
    send_ack(HID_CMD_SEED, 0u);
}

static bool drive_gpio_temporarily(uint gpio, uint level, uint32_t hold_us) {
    if (gpio >= NUM_BANK0_GPIOS || level > 1u) {
        parallel_tx_stop(&tx);
        parallel_tx_all_gpio_outputs_low();
        return false;
    }
    const bool previous_level = gpio_get(gpio);
    parallel_tx_stop(&tx);
    parallel_tx_all_gpio_outputs_low();
    if (hold_us == 0u) {
        hold_us = GPIO_DRIVE_DEFAULT_US;
    }
    if (hold_us > GPIO_DRIVE_MAX_US) {
        hold_us = GPIO_DRIVE_MAX_US;
    }

    gpio_init(gpio);
    gpio_set_drive_strength(gpio, GPIO_DRIVE_STRENGTH_2MA);
    gpio_set_slew_rate(gpio, GPIO_SLEW_RATE_SLOW);
    gpio_put(gpio, level ? 1 : 0);
    gpio_set_dir(gpio, GPIO_OUT);
    sleep_us(hold_us);
    gpio_put(gpio, previous_level ? 1 : 0);
    return true;
}

static void handle_gpio_drive(const uint8_t *report, uint16_t size) {
    if (size < 3u) {
        send_ack(HID_CMD_GPIO_DRIVE, 1u);
        return;
    }

    const uint gpio = report[1];
    const uint level = report[2];
    const uint32_t hold_us = size >= 7u ? read_le32(&report[3]) : GPIO_DRIVE_DEFAULT_US;
    const bool ok = drive_gpio_temporarily(gpio, level, hold_us);
    printf("gpio_drive gpio=%u level=%u hold_us=%lu ok=%u\r\n",
           gpio,
           level,
           hold_us,
           ok ? 1u : 0u);
    send_ack(HID_CMD_GPIO_DRIVE, ok ? 0u : 1u);
}

static void handle_wave_write(const uint8_t *report, uint16_t size) {
    if (size < 6u) {
        send_ack(HID_CMD_WAVE_WRITE, 1u);
        return;
    }

    parallel_tx_status_t status;
    parallel_tx_get_status(&tx, &status);
    if (status.running) {
        send_ack(HID_CMD_WAVE_WRITE, 3u);
        return;
    }

    const uint32_t offset = read_le32(&report[1]);
    const uint count = report[5];
    if (count == 0u || size < 6u + count * 2u || count > 24u) {
        send_ack(HID_CMD_WAVE_WRITE, 1u);
        return;
    }

    uint16_t samples[24];
    for (uint i = 0; i < count; ++i) {
        samples[i] = read_le16(&report[6u + i * 2u]);
    }
    const bool ok = parallel_tx_write_buffer(&tx, offset, samples, count);
    if (ok) {
        printf("wave_write offset=%lu count=%u\r\n", offset, count);
    }
    send_ack(HID_CMD_WAVE_WRITE, ok ? 0u : 1u);
}

static void handle_wave_clear(const uint8_t *report, uint16_t size) {
    parallel_tx_status_t status;
    parallel_tx_get_status(&tx, &status);
    if (status.running) {
        send_ack(HID_CMD_WAVE_CLEAR, 3u);
        return;
    }

    const uint16_t value = size >= 3u ? read_le16(&report[1]) : 0u;
    parallel_tx_clear_buffer(&tx, value);
    printf("wave_clear value=0x%04x\r\n", value);
    send_ack(HID_CMD_WAVE_CLEAR, 0u);
}

static void process_hid_report(const uint8_t *report, uint16_t size) {
    if (size == 0) {
        return;
    }

    switch (report[0]) {
    case HID_CMD_CONFIG:
        handle_config(report, size);
        break;
    case HID_CMD_START:
        parallel_tx_start(&tx);
        printf("start\r\n");
        send_ack(HID_CMD_START, 0u);
        break;
    case HID_CMD_STOP:
        parallel_tx_stop(&tx);
        printf("stop\r\n");
        send_ack(HID_CMD_STOP, 0u);
        break;
    case HID_CMD_STATUS:
        send_status();
        break;
    case HID_CMD_SEED:
        handle_seed(report, size);
        break;
    case HID_CMD_GPIO_DRIVE:
        handle_gpio_drive(report, size);
        break;
    case HID_CMD_WAVE_WRITE:
        handle_wave_write(report, size);
        break;
    case HID_CMD_WAVE_CLEAR:
        handle_wave_clear(report, size);
        break;
    default:
        send_ack(report[0], 2u);
        break;
    }
}

static void print_status(void) {
    parallel_tx_status_t status;
    parallel_tx_get_status(&tx, &status);
    printf("running=%u mode=%u edge=%u requested_clk=%lu actual_clk=%lu sys_clk=%lu pio_clkdiv=%u seed=0x%08lx rng=0x%08lx counter=0x%04x burst=%lu loaded=%lu sent=%lu remaining=%lu blocks=%lu dma=%u fifo_empty=%u\r\n",
           status.running,
           (unsigned)status.config.mode,
           (unsigned)status.config.edge,
           status.config.clk_hz,
           status.actual_clk_hz,
           status.sys_clk_hz,
           status.pio_clkdiv,
           status.config.seed,
           status.rng_state,
           status.counter_value,
           status.config.burst_words,
           status.samples_loaded,
           status.samples_sent,
           status.samples_remaining,
           status.dma_blocks,
           status.dma_busy,
           status.pio_fifo_empty);
}

static void handle_console_line(const char *line) {
    unsigned mode;
    unsigned edge;
    unsigned long clk_hz;
    unsigned long seed;
    unsigned counter_start;
    unsigned long burst_words = PARALLEL_TX_BUFFER_WORDS;
    unsigned gpio;
    unsigned level;
    unsigned long hold_us = GPIO_DRIVE_DEFAULT_US;

    if (strcmp(line, "start") == 0 || strcmp(line, "1") == 0) {
        parallel_tx_start(&tx);
        printf("start\r\n");
        return;
    }
    if (strcmp(line, "stop") == 0 || strcmp(line, "0") == 0) {
        parallel_tx_stop(&tx);
        printf("stop\r\n");
        return;
    }
    if (strcmp(line, "status") == 0 || strcmp(line, "s") == 0) {
        print_status();
        return;
    }
    if (strcmp(line, "boot") == 0 ||
        strcmp(line, "bootrom") == 0 ||
        strcmp(line, "usb_boot") == 0 ||
        strcmp(line, "reset_usb_boot") == 0) {
        printf("bootrom\r\n");
        reset_usb_boot(0, 0);
        return;
    }
    int gpio_fields = sscanf(line, "gpio %u %u %lu", &gpio, &level, &hold_us);
    if (gpio_fields == 2 || gpio_fields == 3) {
        bool ok = drive_gpio_temporarily(gpio, level, (uint32_t)hold_us);
        printf("gpio_drive gpio=%u level=%u hold_us=%lu ok=%u\r\n",
               gpio,
               level,
               hold_us,
               ok ? 1u : 0u);
        return;
    }
    int cfg_fields = sscanf(line, "cfg %u %u %lu %lx %x %lu",
                            &mode, &edge, &clk_hz, &seed, &counter_start, &burst_words);
    if (cfg_fields == 5 || cfg_fields == 6) {
        parallel_tx_config_t config = {
            .mode = (parallel_tx_mode_t)mode,
            .edge = (parallel_tx_edge_t)edge,
            .clk_hz = (uint32_t)clk_hz,
            .seed = (uint32_t)seed,
            .counter_start = (uint16_t)counter_start,
            .burst_words = (uint32_t)burst_words,
        };
        parallel_tx_set_config(&tx, &config);
        print_status();
        return;
    }
    if (line[0] != '\0') {
        printf("unknown command: %s\r\n", line);
    }
}

static void poll_console(void) {
    int ch;
    while ((ch = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
        if (ch == '\r' || ch == '\n') {
            console_line[console_line_len] = '\0';
            handle_console_line(console_line);
            console_line_len = 0;
        } else if (ch == '\b' || ch == 0x7f) {
            if (console_line_len > 0) {
                console_line_len--;
            }
        } else if (console_line_len + 1u < CONSOLE_LINE_MAX) {
            console_line[console_line_len++] = (char)ch;
        } else {
            console_line_len = 0;
            printf("console line too long\r\n");
        }
    }
}

int main(void) {
    stdio_init_all();
    sleep_ms(1200);

    parallel_tx_init(&tx, pio0, 0);

    printf("parallel_tx_hid\r\n");
    printf("target: pico2/rp2350-arm-s\r\n");
    printf("pins: DATA=GP%u..GP%u TX_CLK=GP%u\r\n",
           PARALLEL_TX_DATA_BASE_PIN,
           PARALLEL_TX_DATA_BASE_PIN + PARALLEL_TX_DATA_PIN_COUNT - 1u,
           PARALLEL_TX_CLK_PIN);
    printf("marker: GP%u high during finite burst\r\n", PARALLEL_TX_MARKER_PIN);
    printf("HID commands: 0x20 config, 0x21 start, 0x22 stop, 0x23 status, 0x24 seed, 0x25 gpio_drive, 0x26 wave_write, 0x27 wave_clear\r\n");
    printf("CDC commands: cfg <mode> <edge> <clk_hz> <seed_hex> <counter_start_hex> [burst_words], start, stop, status, boot, gpio <pin> <level> [hold_us]\r\n");

    while (true) {
        uint8_t report[64];
        uint16_t size = usb_hid_boot_take_app_report(report, sizeof(report));
        if (size) {
            process_hid_report(report, size);
        }

        poll_console();
        parallel_tx_task(&tx);

        usb_hid_boot_task();
        tight_loop_contents();
    }
}
