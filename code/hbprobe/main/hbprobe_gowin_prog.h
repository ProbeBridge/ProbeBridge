#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HBPROBE_GOWIN_PROG_USB_CMD 0x90U
#define HBPROBE_GOWIN_PROG_VERSION 1U
#define HBPROBE_GOWIN_PROG_MAGIC 0x47575047U
#define HBPROBE_GOWIN_PROG_MAX_IMAGE_BYTES (4U * 1024U * 1024U)

typedef enum {
    HBPROBE_GOWIN_PROG_OP_BEGIN = 1,
    HBPROBE_GOWIN_PROG_OP_DATA = 2,
    HBPROBE_GOWIN_PROG_OP_END = 3,
    HBPROBE_GOWIN_PROG_OP_STATUS = 4,
    HBPROBE_GOWIN_PROG_OP_CLEAR = 5,
    HBPROBE_GOWIN_PROG_OP_PROGRAM_SRAM = 6,
    HBPROBE_GOWIN_PROG_OP_PROGRAM_FLASH = 7,
} hbprobe_gowin_prog_op_t;

typedef enum {
    HBPROBE_GOWIN_PROG_TARGET_SRAM = 1,
    HBPROBE_GOWIN_PROG_TARGET_FLASH = 2,
} hbprobe_gowin_prog_target_t;

typedef enum {
    HBPROBE_GOWIN_PROG_STATE_IDLE = 0,
    HBPROBE_GOWIN_PROG_STATE_RECEIVING = 1,
    HBPROBE_GOWIN_PROG_STATE_READY = 2,
    HBPROBE_GOWIN_PROG_STATE_ERROR = 3,
    HBPROBE_GOWIN_PROG_STATE_PROGRAMMING = 4,
    HBPROBE_GOWIN_PROG_STATE_PROGRAMMED = 5,
} hbprobe_gowin_prog_state_t;

enum {
    HBPROBE_GOWIN_PROG_STATUS_OK = 0,
    HBPROBE_GOWIN_PROG_STATUS_BAD_COMMAND = 1U << 0,
    HBPROBE_GOWIN_PROG_STATUS_BAD_VERSION = 1U << 1,
    HBPROBE_GOWIN_PROG_STATUS_BAD_LENGTH = 1U << 2,
    HBPROBE_GOWIN_PROG_STATUS_BAD_TARGET = 1U << 3,
    HBPROBE_GOWIN_PROG_STATUS_ALLOC_FAIL = 1U << 4,
    HBPROBE_GOWIN_PROG_STATUS_BAD_STATE = 1U << 5,
    HBPROBE_GOWIN_PROG_STATUS_SEQUENCE = 1U << 6,
    HBPROBE_GOWIN_PROG_STATUS_OFFSET = 1U << 7,
    HBPROBE_GOWIN_PROG_STATUS_OVERFLOW = 1U << 8,
    HBPROBE_GOWIN_PROG_STATUS_SIZE_MISMATCH = 1U << 9,
    HBPROBE_GOWIN_PROG_STATUS_CRC_MISMATCH = 1U << 10,
    HBPROBE_GOWIN_PROG_STATUS_RESPONSE_TOO_SMALL = 1U << 11,
    HBPROBE_GOWIN_PROG_STATUS_UNSUPPORTED = 1U << 12,
    HBPROBE_GOWIN_PROG_STATUS_JTAG_FAIL = 1U << 13,
    HBPROBE_GOWIN_PROG_STATUS_IMAGE_FORMAT = 1U << 14,
    HBPROBE_GOWIN_PROG_STATUS_ID_MISMATCH = 1U << 15,
    HBPROBE_GOWIN_PROG_STATUS_FPGA_STATUS = 1U << 16,
    HBPROBE_GOWIN_PROG_STATUS_USERCODE_MISMATCH = 1U << 17,
    HBPROBE_GOWIN_PROG_STATUS_BUSY = 1U << 18,
    HBPROBE_GOWIN_PROG_STATUS_TASK_FAIL = 1U << 19,
    HBPROBE_GOWIN_PROG_STATUS_VERIFY_MISMATCH = 1U << 20,
};

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t status;
    uint32_t target;
    uint32_t flags;
    uint32_t expected_size;
    uint32_t received_size;
    uint32_t expected_crc32;
    uint32_t running_crc32;
    uint32_t sequence;
    uint32_t last_error;
    uint32_t elapsed_us;
    uint32_t buffer_capacity;
    uint32_t psram_free_bytes;
    uint32_t psram_largest_free_block;
    uint32_t internal_free_bytes;
    uint32_t internal_largest_free_block;
    uint32_t program_stage;
    uint32_t jtag_clock_hz;
    uint32_t idcode;
    uint32_t fs_idcode;
    uint32_t status_initial;
    uint32_t status_after_preamble;
    uint32_t status_after_erase;
    uint32_t status_final;
    uint32_t usercode_expected;
    uint32_t usercode_read;
    uint32_t bitstream_bytes;
    uint32_t bitstream_bits;
    uint32_t program_elapsed_us;
    uint32_t parse_elapsed_us;
    uint32_t jtag_elapsed_us;
    uint32_t flash_payload_bytes;
    uint32_t flash_pages;
    uint32_t flash_current_page;
    uint32_t flash_current_word;
    uint32_t verify_words;
    uint32_t verify_current_word;
    uint32_t verify_mismatch_index;
    uint32_t verify_expected;
    uint32_t verify_actual;
} hbprobe_gowin_prog_status_t;

void hbprobe_gowin_prog_init(void);
void hbprobe_gowin_prog_clear(void);
bool hbprobe_gowin_prog_bulk_execute(const uint8_t *request, uint32_t request_len,
                                     uint8_t *response, uint32_t response_capacity,
                                     uint32_t *response_len);
const uint8_t *hbprobe_gowin_prog_image_data(uint32_t *size, uint32_t *target,
                                             uint32_t *crc32);

#ifdef __cplusplus
}
#endif
