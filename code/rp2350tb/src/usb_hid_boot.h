#ifndef USB_HID_BOOT_H
#define USB_HID_BOOT_H

#include <stdbool.h>
#include <stdint.h>

void usb_hid_boot_task(void);
bool usb_hid_boot_requested(void);
uint8_t usb_hid_boot_take_app_command(void);
uint16_t usb_hid_boot_take_app_report(uint8_t *buffer, uint16_t max_size);
bool usb_hid_boot_send_app_report(const uint8_t *buffer, uint16_t size);

#endif
