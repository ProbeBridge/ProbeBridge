#include "hbprobe_usb.h"

#include "tusb.h"

enum {
    ITF_NUM_CDC = 0,
    ITF_NUM_CDC_DATA,
    ITF_NUM_DAP,
    ITF_NUM_BRIDGE,
    ITF_NUM_LA,
    ITF_NUM_TOTAL,
};

enum {
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_CDC,
    STRID_DAP,
    STRID_BRIDGE,
    STRID_LA,
};

#define HBPROBE_DAP_DESC_LEN (9 + 2 * 7)
#define HBPROBE_BRIDGE_DESC_LEN (9 + 4 * 7)
#define HBPROBE_LA_DESC_LEN (9 + 3 * 7)
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + \
                          HBPROBE_DAP_DESC_LEN + HBPROBE_BRIDGE_DESC_LEN + HBPROBE_LA_DESC_LEN)
#define BOS_TOTAL_LEN (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)
#define MS_OS_20_REG_PROPERTY_LEN 0x0084
#define MS_OS_20_FUNCTION_SUBSET_LEN (0x0008 + 0x0014 + MS_OS_20_REG_PROPERTY_LEN)
#define MS_OS_20_DESC_LEN (0x000A + 0x0008 + 3 * MS_OS_20_FUNCTION_SUBSET_LEN)

static const tusb_desc_device_t s_device_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = HBPROBE_USB_VID,
    .idProduct = HBPROBE_USB_PID,
    .bcdDevice = 0x0107,
    .iManufacturer = STRID_MANUFACTURER,
    .iProduct = STRID_PRODUCT,
    .iSerialNumber = STRID_SERIAL,
    .bNumConfigurations = 1,
};

static const tusb_desc_device_qualifier_t s_device_qualifier = {
    .bLength = sizeof(tusb_desc_device_qualifier_t),
    .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .bNumConfigurations = 1,
    .bReserved = 0,
};

static const char *s_string_desc[] = {
    [STRID_LANGID] = (const char[]){0x09, 0x04},
    [STRID_MANUFACTURER] = "Arm",
    [STRID_PRODUCT] = "DAPLink CMSIS-DAP",
    [STRID_SERIAL] = "0001A0000000",
    [STRID_CDC] = "mbed Serial Port",
    [STRID_DAP] = "CMSIS-DAP v2",
    [STRID_BRIDGE] = "HBProbe Bridge",
    [STRID_LA] = "HBProbe Logic Analyzer",
};

static const uint8_t s_hs_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0, 250),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, STRID_CDC, HBPROBE_CDC_EP_NOTIF, 8,
                       HBPROBE_CDC_EP_OUT, HBPROBE_CDC_EP_IN, 512),
    9, TUSB_DESC_INTERFACE, ITF_NUM_DAP, 0, 2, TUSB_CLASS_VENDOR_SPECIFIC, 0, 0, STRID_DAP,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BULK_EP_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BULK_EP_IN, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    9, TUSB_DESC_INTERFACE, ITF_NUM_BRIDGE, 0, 4, TUSB_CLASS_VENDOR_SPECIFIC, 0, 0, STRID_BRIDGE,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_IN, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_OUT1, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_IN1, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    9, TUSB_DESC_INTERFACE, ITF_NUM_LA, 0, 3, TUSB_CLASS_VENDOR_SPECIFIC, 0, 0, STRID_LA,
    7, TUSB_DESC_ENDPOINT, HBPROBE_LA_EP_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_LA_EP_IN0, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_LA_EP_IN1, TUSB_XFER_BULK, U16_TO_U8S_LE(512), 0,
};

static const uint8_t s_fs_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0, 250),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, STRID_CDC, HBPROBE_CDC_EP_NOTIF, 8,
                       HBPROBE_CDC_EP_OUT, HBPROBE_CDC_EP_IN, 64),
    9, TUSB_DESC_INTERFACE, ITF_NUM_DAP, 0, 2, TUSB_CLASS_VENDOR_SPECIFIC, 0, 0, STRID_DAP,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BULK_EP_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BULK_EP_IN, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    9, TUSB_DESC_INTERFACE, ITF_NUM_BRIDGE, 0, 4, TUSB_CLASS_VENDOR_SPECIFIC, 0, 0, STRID_BRIDGE,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_IN, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_OUT1, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_BRIDGE_EP_IN1, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    9, TUSB_DESC_INTERFACE, ITF_NUM_LA, 0, 3, TUSB_CLASS_VENDOR_SPECIFIC, 0, 0, STRID_LA,
    7, TUSB_DESC_ENDPOINT, HBPROBE_LA_EP_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_LA_EP_IN0, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
    7, TUSB_DESC_ENDPOINT, HBPROBE_LA_EP_IN1, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,
};

static const uint8_t s_bos_desc[] = {
    TUD_BOS_DESCRIPTOR(BOS_TOTAL_LEN, 1),
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_DESC_LEN, HBPROBE_REQ_MS_OS_20),
};

static const uint8_t s_ms_os_20_desc[] = {
    U16_TO_U8S_LE(0x000A), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
    U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_DESC_LEN),

    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION),
    0, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x000A),

    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    ITF_NUM_DAP, 0, U16_TO_U8S_LE(MS_OS_20_FUNCTION_SUBSET_LEN),
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    U16_TO_U8S_LE(MS_OS_20_REG_PROPERTY_LEN),
    U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002A),
    'D', 0x00, 'e', 0x00, 'v', 0x00, 'i', 0x00, 'c', 0x00,
    'e', 0x00, 'I', 0x00, 'n', 0x00, 't', 0x00, 'e', 0x00,
    'r', 0x00, 'f', 0x00, 'a', 0x00, 'c', 0x00, 'e', 0x00,
    'G', 0x00, 'U', 0x00, 'I', 0x00, 'D', 0x00, 's', 0x00,
    0x00, 0x00,
    U16_TO_U8S_LE(0x0050),
    '{', 0x00, 'C', 0x00, 'D', 0x00, 'B', 0x00, '3', 0x00,
    'B', 0x00, '5', 0x00, 'A', 0x00, 'D', 0x00, '-', 0x00,
    '2', 0x00, '9', 0x00, '3', 0x00, 'B', 0x00, '-', 0x00,
    '4', 0x00, '6', 0x00, '6', 0x00, '3', 0x00, '-', 0x00,
    'A', 0x00, 'A', 0x00, '3', 0x00, '6', 0x00, '-', 0x00,
    '1', 0x00, 'A', 0x00, 'A', 0x00, 'E', 0x00, '4', 0x00,
    '6', 0x00, '4', 0x00, '6', 0x00, '3', 0x00, '7', 0x00,
    '7', 0x00, '6', 0x00, '}', 0x00, 0x00, 0x00, 0x00, 0x00,

    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    ITF_NUM_BRIDGE, 0, U16_TO_U8S_LE(MS_OS_20_FUNCTION_SUBSET_LEN),
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    U16_TO_U8S_LE(MS_OS_20_REG_PROPERTY_LEN),
    U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002A),
    'D', 0x00, 'e', 0x00, 'v', 0x00, 'i', 0x00, 'c', 0x00,
    'e', 0x00, 'I', 0x00, 'n', 0x00, 't', 0x00, 'e', 0x00,
    'r', 0x00, 'f', 0x00, 'a', 0x00, 'c', 0x00, 'e', 0x00,
    'G', 0x00, 'U', 0x00, 'I', 0x00, 'D', 0x00, 's', 0x00,
    0x00, 0x00,
    U16_TO_U8S_LE(0x0050),
    '{', 0x00, 'B', 0x00, '9', 0x00, 'E', 0x00, '3', 0x00,
    '9', 0x00, '9', 0x00, '5', 0x00, 'D', 0x00, '-', 0x00,
    '8', 0x00, '4', 0x00, 'A', 0x00, '2', 0x00, '-', 0x00,
    '4', 0x00, 'A', 0x00, '5', 0x00, 'C', 0x00, '-', 0x00,
    '8', 0x00, 'C', 0x00, '4', 0x00, 'D', 0x00, '-', 0x00,
    '1', 0x00, 'D', 0x00, '4', 0x00, 'B', 0x00, '8', 0x00,
    'F', 0x00, '5', 0x00, 'F', 0x00, '0', 0x00, 'A', 0x00,
    '3', 0x00, '1', 0x00, '}', 0x00, 0x00, 0x00, 0x00, 0x00,

    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    ITF_NUM_LA, 0, U16_TO_U8S_LE(MS_OS_20_FUNCTION_SUBSET_LEN),
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    U16_TO_U8S_LE(MS_OS_20_REG_PROPERTY_LEN),
    U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002A),
    'D', 0x00, 'e', 0x00, 'v', 0x00, 'i', 0x00, 'c', 0x00,
    'e', 0x00, 'I', 0x00, 'n', 0x00, 't', 0x00, 'e', 0x00,
    'r', 0x00, 'f', 0x00, 'a', 0x00, 'c', 0x00, 'e', 0x00,
    'G', 0x00, 'U', 0x00, 'I', 0x00, 'D', 0x00, 's', 0x00,
    0x00, 0x00,
    U16_TO_U8S_LE(0x0050),
    '{', 0x00, '6', 0x00, 'A', 0x00, '3', 0x00, 'F', 0x00,
    '0', 0x00, 'F', 0x00, '4', 0x00, 'D', 0x00, '-', 0x00,
    '5', 0x00, 'B', 0x00, '7', 0x00, '2', 0x00, '-', 0x00,
    '4', 0x00, '5', 0x00, 'E', 0x00, '1', 0x00, '-', 0x00,
    '9', 0x00, 'D', 0x00, '5', 0x00, 'A', 0x00, '-', 0x00,
    '7', 0x00, 'B', 0x00, '8', 0x00, '6', 0x00, 'E', 0x00,
    '2', 0x00, 'D', 0x00, '0', 0x00, 'C', 0x00, '4', 0x00,
    '5', 0x00, '1', 0x00, '}', 0x00, 0x00, 0x00, 0x00, 0x00,
};

TU_VERIFY_STATIC(sizeof(s_ms_os_20_desc) == MS_OS_20_DESC_LEN, "bad MS OS 2.0 descriptor size");

const uint8_t *tud_descriptor_bos_cb(void)
{
    return s_bos_desc;
}

const tusb_desc_device_t *hbprobe_usb_device_descriptor(void)
{
    return &s_device_desc;
}

const tusb_desc_device_qualifier_t *hbprobe_usb_qualifier_descriptor(void)
{
    return &s_device_qualifier;
}

const char **hbprobe_usb_string_descriptor(void)
{
    return s_string_desc;
}

int hbprobe_usb_string_descriptor_count(void)
{
    return sizeof(s_string_desc) / sizeof(s_string_desc[0]);
}

const uint8_t *hbprobe_usb_fs_config_descriptor(void)
{
    return s_fs_config_desc;
}

const uint8_t *hbprobe_usb_hs_config_descriptor(void)
{
    return s_hs_config_desc;
}

const uint8_t *hbprobe_usb_ms_os_20_descriptor(void)
{
    return s_ms_os_20_desc;
}

uint16_t hbprobe_usb_ms_os_20_descriptor_len(void)
{
    return sizeof(s_ms_os_20_desc);
}
