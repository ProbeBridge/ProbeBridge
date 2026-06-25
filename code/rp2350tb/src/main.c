#include <stdio.h>
#include <string.h>

#include "parallel_tx.h"
#include "pico/stdlib.h"
#include "usb_hid_boot.h"

#define HID_CMD_CONFIG 0x20u
#define HID_CMD_START  0x21u
#define HID_CMD_STOP   0x22u
#define HID_CMD_STATUS 0x23u
#define HID_CMD_SEED   0x24u

#define HID_RESP_STATUS 0xa3u
#define HID_RESP_ACK    0xacu

static parallel_tx_t tx;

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
    };
    parallel_tx_set_config(&tx, &config);
    printf("config mode=%u edge=%u clk=%lu seed=0x%08lx counter_start=0x%04x\r\n",
           (unsigned)config.mode,
           (unsigned)config.edge,
           config.clk_hz,
           config.seed,
           config.counter_start);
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
    default:
        send_ack(report[0], 2u);
        break;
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
    printf("HID commands: 0x20 config, 0x21 start, 0x22 stop, 0x23 status, 0x24 seed\r\n");

    while (true) {
        uint8_t report[64];
        uint16_t size = usb_hid_boot_take_app_report(report, sizeof(report));
        if (size) {
            process_hid_report(report, size);
        }

        int ch = getchar_timeout_us(0);
        if (ch == 's') {
            send_status();
            parallel_tx_status_t status;
            parallel_tx_get_status(&tx, &status);
            printf("running=%u mode=%u edge=%u clk=%lu seed=0x%08lx rng=0x%08lx counter=0x%04x loaded=%lu blocks=%lu dma=%u fifo_empty=%u\r\n",
                   status.running,
                   (unsigned)status.config.mode,
                   (unsigned)status.config.edge,
                   status.config.clk_hz,
                   status.config.seed,
                   status.rng_state,
                   status.counter_value,
                   status.samples_loaded,
                   status.dma_blocks,
                   status.dma_busy,
                   status.pio_fifo_empty);
        } else if (ch == '1') {
            parallel_tx_start(&tx);
            printf("start\r\n");
        } else if (ch == '0') {
            parallel_tx_stop(&tx);
            printf("stop\r\n");
        }

        usb_hid_boot_task();
        tight_loop_contents();
    }
}
