#include "usb_hid_boot.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "tusb.h"

#define USB_HID_BOOT_REPORT_SIZE 64u
#define USB_HID_BOOT_CMD_RESET_USB_BOOT 0x01u
#define USB_HID_BOOT_CMD_RESET_FLASH 0x02u

static volatile uint8_t app_command;
static volatile uint16_t app_report_size;
static uint8_t app_report[USB_HID_BOOT_REPORT_SIZE];

static uint16_t get_payload(uint8_t const *buffer,
                            uint16_t size,
                            uint8_t const **payload) {
    static const uint8_t magic_upper[8] = {'P', 'I', 'C', 'O', 'B', 'O', 'O', 'T'};
    static const uint8_t magic_mixed[8] = {'P', 'I', 'C', 'O', 'B', 'o', 'o', 't'};

    if (size >= 9 &&
        (memcmp(buffer, magic_upper, sizeof(magic_upper)) == 0 ||
         memcmp(buffer, magic_mixed, sizeof(magic_mixed)) == 0)) {
        *payload = buffer + 8;
        return (uint16_t)(size - 8);
    }

    if (size >= 10 &&
        buffer[0] == 0 &&
        (memcmp(buffer + 1, magic_upper, sizeof(magic_upper)) == 0 ||
         memcmp(buffer + 1, magic_mixed, sizeof(magic_mixed)) == 0)) {
        *payload = buffer + 9;
        return (uint16_t)(size - 9);
    }

    return 0;
}

bool usb_hid_boot_requested(void) {
    return false;
}

void usb_hid_boot_task(void) {
}

uint8_t usb_hid_boot_take_app_command(void) {
    uint8_t command = app_command;
    app_command = 0;
    app_report_size = 0;
    return command;
}

uint16_t usb_hid_boot_take_app_report(uint8_t *buffer, uint16_t max_size) {
    uint16_t size = app_report_size;

    if (!size) {
        return 0;
    }
    if (size > max_size) {
        size = max_size;
    }
    memcpy(buffer, app_report, size);
    app_command = 0;
    app_report_size = 0;
    return size;
}

bool usb_hid_boot_send_app_report(const uint8_t *buffer, uint16_t size) {
    if (size > USB_HID_BOOT_REPORT_SIZE) {
        size = USB_HID_BOOT_REPORT_SIZE;
    }
    if (!tud_hid_ready()) {
        return false;
    }
    return tud_hid_report(0, buffer, size);
}

uint16_t tud_hid_get_report_cb(uint8_t instance,
                               uint8_t report_id,
                               hid_report_type_t report_type,
                               uint8_t *buffer,
                               uint16_t reqlen) {
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance,
                           uint8_t report_id,
                           hid_report_type_t report_type,
                           uint8_t const *buffer,
                           uint16_t size) {
    (void)instance;
    (void)report_id;
    uint8_t const *payload = NULL;
    uint16_t payload_size;

    if (report_type != HID_REPORT_TYPE_OUTPUT && report_type != HID_REPORT_TYPE_FEATURE) {
        return;
    }

    payload_size = get_payload(buffer, size, &payload);
    if (!payload_size) {
        return;
    }

    uint8_t command = payload[0];
    if (command == USB_HID_BOOT_CMD_RESET_USB_BOOT) {
        reset_usb_boot(0, 0);
    } else if (command == USB_HID_BOOT_CMD_RESET_FLASH) {
        watchdog_reboot(0, 0, 0);
        while (true) {
            tight_loop_contents();
        }
    } else if (command != 0) {
        if (payload_size > USB_HID_BOOT_REPORT_SIZE) {
            payload_size = USB_HID_BOOT_REPORT_SIZE;
        }
        memcpy(app_report, payload, payload_size);
        app_report_size = payload_size;
        app_command = command;
    }
}
