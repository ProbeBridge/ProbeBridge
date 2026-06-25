#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "pico/unique_id.h"
#include "tusb.h"

#ifndef USB_HID_BOOT_VID
#define USB_HID_BOOT_VID 0xCAFE
#endif

#ifndef USB_HID_BOOT_PID
#define USB_HID_BOOT_PID 0x4010
#endif

#ifndef USB_HID_BOOT_PRODUCT
#define USB_HID_BOOT_PRODUCT "RP2350 Parallel TX"
#endif

#define USB_HID_BOOT_REPORT_SIZE 64

enum {
    ITF_NUM_CDC = 0,
    ITF_NUM_CDC_DATA,
    ITF_NUM_HID,
    ITF_NUM_TOTAL
};

enum {
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_CDC,
    STRID_HID,
};

#define EPNUM_CDC_NOTIF 0x81
#define EPNUM_CDC_OUT   0x02
#define EPNUM_CDC_IN    0x82
#define EPNUM_HID_OUT   0x03
#define EPNUM_HID_IN    0x83

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_INOUT_DESC_LEN)

static const tusb_desc_device_t desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_HID_BOOT_VID,
    .idProduct = USB_HID_BOOT_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = STRID_MANUFACTURER,
    .iProduct = STRID_PRODUCT,
    .iSerialNumber = STRID_SERIAL,
    .bNumConfigurations = 1,
};

static const uint8_t desc_hid_report[] = {
    TUD_HID_REPORT_DESC_GENERIC_INOUT(USB_HID_BOOT_REPORT_SIZE)
};

static const uint8_t desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 250),

    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, STRID_CDC, EPNUM_CDC_NOTIF, 8,
                       EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),

    TUD_HID_INOUT_DESCRIPTOR(ITF_NUM_HID, STRID_HID, HID_ITF_PROTOCOL_NONE,
                             sizeof(desc_hid_report), EPNUM_HID_OUT,
                             EPNUM_HID_IN, USB_HID_BOOT_REPORT_SIZE, 10),
};

static char serial_string[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];

static const char *const string_desc_arr[] = {
    [STRID_MANUFACTURER] = "agent_test_project",
    [STRID_PRODUCT] = USB_HID_BOOT_PRODUCT,
    [STRID_SERIAL] = serial_string,
    [STRID_CDC] = "Parallel TX CDC",
    [STRID_HID] = "Parallel TX HID",
};

uint8_t const *tud_descriptor_device_cb(void) {
    return (uint8_t const *)&desc_device;
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
    (void)instance;
    return desc_hid_report;
}

uint8_t const *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return desc_configuration;
}

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;

    static uint16_t desc_str[32];
    size_t chr_count;

    if (!serial_string[0]) {
        pico_get_unique_board_id_string(serial_string, sizeof(serial_string));
    }

    if (index == STRID_LANGID) {
        desc_str[1] = 0x0409;
        chr_count = 1;
    } else {
        if (index >= (sizeof(string_desc_arr) / sizeof(string_desc_arr[0])) ||
            string_desc_arr[index] == NULL) {
            return NULL;
        }

        const char *str = string_desc_arr[index];
        chr_count = strlen(str);
        if (chr_count > (sizeof(desc_str) / sizeof(desc_str[0]) - 1)) {
            chr_count = sizeof(desc_str) / sizeof(desc_str[0]) - 1;
        }

        for (size_t i = 0; i < chr_count; ++i) {
            desc_str[1 + i] = (uint8_t)str[i];
        }
    }

    desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * chr_count + 2));
    return desc_str;
}
