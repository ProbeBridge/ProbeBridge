#include "hbprobe_gowin_prog.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "DAP_config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hbprobe_dap.h"
#include "hbprobe_csi_hw_owner.h"
#include "hbprobe_jtag_io.h"

#define HBPROBE_GOWIN_JTAG_CLOCK_HZ 4000000U
#define HBPROBE_GOWIN_PROG_TASK_STACK 12288U
#define HBPROBE_GOWIN_PROG_TASK_PRIORITY 4U
#define HBPROBE_GOWIN_PROG_TASK_CORE 1U
#define HBPROBE_GOWIN_JTAG1149_REGISTER_BITS 56U
#define HBPROBE_GOWIN_GW1N4_ADDRESS_BITS 2296U
#define HBPROBE_GOWIN_GW1N4_ADDRESS_BYTES ((HBPROBE_GOWIN_GW1N4_ADDRESS_BITS + 7U) / 8U)
#define HBPROBE_GOWIN_FS_FRAME_CRC_BYTES 8U
#define HBPROBE_GOWIN_FLASH_PAGE_BYTES 256U
#define HBPROBE_GOWIN_FLASH_PAGE_WORDS (HBPROBE_GOWIN_FLASH_PAGE_BYTES / 4U)
#define HBPROBE_GOWIN_FLASH_ERASE_WAIT_MS 3100U
#define HBPROBE_GOWIN_FLASH_RELOAD_WAIT_MS 10000U
#define HBPROBE_GOWIN_FLASH_PROGRAM_SETTLE_WAIT_MS 12000U
#define HBPROBE_GOWIN_FLASH_ADDRESS_RUNTEST_US 16U
#define HBPROBE_GOWIN_FLASH_Y_PAGE_RUNTEST_US 15U
#define HBPROBE_GOWIN_FLASH_X_PAGE_RUNTEST_US 6U
#define HBPROBE_GOWIN_FLASH_RUNTEST_CYCLE_SCALE 2U
#define HBPROBE_GOWIN_FLASH_VERIFY_CHUNK_WORDS 128U

#define HBPROBE_GOWIN_FLASH_READABLE_PATTERN_T_PROCESS 0xF7F73F4FU
#define HBPROBE_GOWIN_FLASH_AUTOBOOT_PATTERN_GW1N      0x4757314EU

#define GOWIN_NO_OP                       0x02U
#define GOWIN_ERASE_SRAM                  0x05U
#define GOWIN_SRAM_ERASE_DONE             0x09U
#define GOWIN_WRITE_USERCODE              0x0AU
#define GOWIN_IDCODE                      0x11U
#define GOWIN_ADDRESS_INITIALIZATION      0x12U
#define GOWIN_READ_USERCODE               0x13U
#define GOWIN_CONFIG_ENABLE               0x15U
#define GOWIN_TRANSFER_CONFIGURATION_DATA 0x17U
#define GOWIN_CONFIG_DISABLE              0x3AU
#define GOWIN_WRITE_DATA                  0x3BU
#define GOWIN_RELOAD                      0x3CU
#define GOWIN_STATUS_REGISTER             0x41U
#define GOWIN_WRITE_FLASH_PAGE            0x71U
#define GOWIN_READ_FLASH                  0x73U
#define GOWIN_ERASE_FLASH                 0x75U
#define GOWIN_JTAG1149_PREAMBLE           0x00U

#define GOWIN_STATUS_CRC_ERROR       (1U << 0)
#define GOWIN_STATUS_BAD_COMMAND     (1U << 1)
#define GOWIN_STATUS_ID_VERIFY_FAIL  (1U << 2)
#define GOWIN_STATUS_TIMEOUT         (1U << 3)
#define GOWIN_STATUS_VALID           (1U << 12)
#define GOWIN_STATUS_DONE            (1U << 13)
#define GOWIN_STATUS_SECURITY        (1U << 14)
#define GOWIN_STATUS_READY           (1U << 15)
#define GOWIN_STATUS_POR             (1U << 16)
#define GOWIN_STATUS_ERROR_MASK      (GOWIN_STATUS_CRC_ERROR | GOWIN_STATUS_BAD_COMMAND | \
                                      GOWIN_STATUS_ID_VERIFY_FAIL | GOWIN_STATUS_TIMEOUT)
#define GOWIN_STATUS_CONFIGURED_MASK (GOWIN_STATUS_DONE | GOWIN_STATUS_READY | GOWIN_STATUS_POR)

typedef enum {
    HBPROBE_GOWIN_STAGE_IDLE = 0,
    HBPROBE_GOWIN_STAGE_PARSE = 1,
    HBPROBE_GOWIN_STAGE_JTAG_SETUP = 2,
    HBPROBE_GOWIN_STAGE_PREAMBLE = 3,
    HBPROBE_GOWIN_STAGE_ERASE1 = 4,
    HBPROBE_GOWIN_STAGE_ERASE2 = 5,
    HBPROBE_GOWIN_STAGE_TRANSFER = 6,
    HBPROBE_GOWIN_STAGE_VERIFY = 7,
    HBPROBE_GOWIN_STAGE_DONE = 8,
    HBPROBE_GOWIN_STAGE_FLASH_ERASE = 9,
    HBPROBE_GOWIN_STAGE_FLASH_PROGRAM = 10,
    HBPROBE_GOWIN_STAGE_FLASH_RELOAD = 11,
} hbprobe_gowin_stage_t;

typedef struct {
    uint8_t *image;
    uint32_t capacity;
    uint32_t expected_size;
    uint32_t received_size;
    uint32_t expected_crc32;
    uint32_t running_crc32;
    uint32_t sequence;
    uint32_t target;
    uint32_t flags;
    uint32_t status;
    uint32_t last_error;
    int64_t start_us;
    hbprobe_gowin_prog_state_t state;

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
} hbprobe_gowin_prog_ctx_t;

typedef struct {
    uint8_t *data;
    uint32_t length;
    bool is_fs;
    bool has_fs_id;
    uint32_t fs_id;
    bool crc_en;
    bool has_usercode;
    uint32_t usercode;
} hbprobe_gowin_bitstream_t;

static const char *TAG = "hbprobe_gowin";
static hbprobe_gowin_prog_ctx_t s_prog;
static TaskHandle_t s_prog_task;

static uint32_t hbprobe_gowin_u32_le(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static uint32_t hbprobe_gowin_u32_be(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) |
           ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) |
           (uint32_t)data[3];
}

static uint32_t hbprobe_gowin_elapsed_since_us(int64_t start_us)
{
    if (start_us == 0) {
        return 0;
    }

    const int64_t elapsed = esp_timer_get_time() - start_us;
    if (elapsed <= 0) {
        return 1U;
    }
    if (elapsed > UINT32_MAX) {
        return UINT32_MAX;
    }
    return (uint32_t)elapsed;
}

static uint32_t hbprobe_gowin_elapsed_us(void)
{
    return hbprobe_gowin_elapsed_since_us(s_prog.start_us);
}

static void hbprobe_gowin_set_error(uint32_t status)
{
    s_prog.status = status;
    s_prog.last_error = status;
    if (status != HBPROBE_GOWIN_PROG_STATUS_OK) {
        s_prog.state = HBPROBE_GOWIN_PROG_STATE_ERROR;
    }
}

static void hbprobe_gowin_set_busy(void)
{
    s_prog.status = HBPROBE_GOWIN_PROG_STATUS_BUSY;
    s_prog.last_error = HBPROBE_GOWIN_PROG_STATUS_BUSY;
}

static void hbprobe_gowin_set_stage(uint32_t stage)
{
    s_prog.program_stage = stage;
}

static bool hbprobe_gowin_valid_target(uint32_t target)
{
    return target == HBPROBE_GOWIN_PROG_TARGET_SRAM ||
           target == HBPROBE_GOWIN_PROG_TARGET_FLASH;
}

static void hbprobe_gowin_reset_program_fields(void)
{
    s_prog.program_stage = HBPROBE_GOWIN_STAGE_IDLE;
    s_prog.jtag_clock_hz = 0;
    s_prog.idcode = 0;
    s_prog.fs_idcode = 0;
    s_prog.status_initial = 0;
    s_prog.status_after_preamble = 0;
    s_prog.status_after_erase = 0;
    s_prog.status_final = 0;
    s_prog.usercode_expected = 0;
    s_prog.usercode_read = 0;
    s_prog.bitstream_bytes = 0;
    s_prog.bitstream_bits = 0;
    s_prog.program_elapsed_us = 0;
    s_prog.parse_elapsed_us = 0;
    s_prog.jtag_elapsed_us = 0;
    s_prog.flash_payload_bytes = 0;
    s_prog.flash_pages = 0;
    s_prog.flash_current_page = 0;
    s_prog.flash_current_word = 0;
    s_prog.verify_words = 0;
    s_prog.verify_current_word = 0;
    s_prog.verify_mismatch_index = UINT32_MAX;
    s_prog.verify_expected = 0;
    s_prog.verify_actual = 0;
}

void hbprobe_gowin_prog_clear(void)
{
    if (s_prog.state == HBPROBE_GOWIN_PROG_STATE_PROGRAMMING) {
        hbprobe_gowin_set_busy();
        return;
    }

    if (s_prog.image != NULL) {
        heap_caps_free(s_prog.image);
    }
    memset(&s_prog, 0, sizeof(s_prog));
    s_prog.state = HBPROBE_GOWIN_PROG_STATE_IDLE;
}

static void hbprobe_gowin_fill_status(hbprobe_gowin_prog_status_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = HBPROBE_GOWIN_PROG_MAGIC;
    out->version = HBPROBE_GOWIN_PROG_VERSION;
    out->state = (uint16_t)s_prog.state;
    out->status = s_prog.status;
    out->target = s_prog.target;
    out->flags = s_prog.flags;
    out->expected_size = s_prog.expected_size;
    out->received_size = s_prog.received_size;
    out->expected_crc32 = s_prog.expected_crc32;
    out->running_crc32 = s_prog.running_crc32;
    out->sequence = s_prog.sequence;
    out->last_error = s_prog.last_error;
    out->elapsed_us = hbprobe_gowin_elapsed_us();
    out->buffer_capacity = s_prog.capacity;
    out->psram_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->psram_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->internal_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    out->internal_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    out->program_stage = s_prog.program_stage;
    out->jtag_clock_hz = s_prog.jtag_clock_hz;
    out->idcode = s_prog.idcode;
    out->fs_idcode = s_prog.fs_idcode;
    out->status_initial = s_prog.status_initial;
    out->status_after_preamble = s_prog.status_after_preamble;
    out->status_after_erase = s_prog.status_after_erase;
    out->status_final = s_prog.status_final;
    out->usercode_expected = s_prog.usercode_expected;
    out->usercode_read = s_prog.usercode_read;
    out->bitstream_bytes = s_prog.bitstream_bytes;
    out->bitstream_bits = s_prog.bitstream_bits;
    out->program_elapsed_us = s_prog.program_elapsed_us;
    out->parse_elapsed_us = s_prog.parse_elapsed_us;
    out->jtag_elapsed_us = s_prog.jtag_elapsed_us;
    out->flash_payload_bytes = s_prog.flash_payload_bytes;
    out->flash_pages = s_prog.flash_pages;
    out->flash_current_page = s_prog.flash_current_page;
    out->flash_current_word = s_prog.flash_current_word;
    out->verify_words = s_prog.verify_words;
    out->verify_current_word = s_prog.verify_current_word;
    out->verify_mismatch_index = s_prog.verify_mismatch_index;
    out->verify_expected = s_prog.verify_expected;
    out->verify_actual = s_prog.verify_actual;
}

static bool hbprobe_gowin_write_status_response(uint8_t op, uint8_t *response,
                                                uint32_t response_capacity,
                                                uint32_t *response_len)
{
    const uint32_t len = 2U + sizeof(hbprobe_gowin_prog_status_t);
    if (response == NULL || response_len == NULL || response_capacity < len) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_RESPONSE_TOO_SMALL);
        return false;
    }

    response[0] = HBPROBE_GOWIN_PROG_USB_CMD;
    response[1] = op;
    hbprobe_gowin_fill_status((hbprobe_gowin_prog_status_t *)&response[2]);
    *response_len = len;
    return true;
}

static bool hbprobe_gowin_image_looks_like_fs(const uint8_t *data, uint32_t length)
{
    const uint32_t inspect = length < 512U ? length : 512U;
    bool first_token_seen = false;

    for (uint32_t i = 0; i < inspect; i++) {
        const uint8_t c = data[i];
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            continue;
        }
        if (c < 0x20U || c > 0x7eU) {
            return false;
        }
        if (!first_token_seen) {
            if (c != '/' && c != '0' && c != '1') {
                return false;
            }
            first_token_seen = true;
        }
    }

    return first_token_seen;
}

static bool hbprobe_gowin_fs_cmd_matches(uint8_t byte, uint8_t cmd)
{
    return (byte & 0x7fU) == cmd;
}

static uint64_t hbprobe_gowin_read_bits_be(const uint8_t *bits, uint32_t length)
{
    uint64_t value = 0;
    for (uint32_t i = 0; i < length; i++) {
        value = (value << 1) | (bits[i] == '1' ? 1U : 0U);
    }
    return value;
}

static bool hbprobe_gowin_line_is_bits(const uint8_t *line, uint32_t length)
{
    if (length == 0U || (length % 8U) != 0U) {
        return false;
    }
    for (uint32_t i = 0; i < length; i++) {
        if (line[i] != '0' && line[i] != '1') {
            return false;
        }
    }
    return true;
}

static bool hbprobe_gowin_get_line(const uint8_t *data, uint32_t length,
                                   uint32_t *offset, const uint8_t **line,
                                   uint32_t *line_length)
{
    if (*offset >= length) {
        return false;
    }

    const uint32_t start = *offset;
    while (*offset < length && data[*offset] != '\n' && data[*offset] != '\r') {
        (*offset)++;
    }
    uint32_t end = *offset;
    while (end > start && (data[end - 1U] == '\n' || data[end - 1U] == '\r')) {
        end--;
    }
    while (*offset < length && (data[*offset] == '\n' || data[*offset] == '\r')) {
        (*offset)++;
    }

    *line = &data[start];
    *line_length = end - start;
    return true;
}

static bool hbprobe_gowin_add_byte(hbprobe_gowin_bitstream_t *bitstream, uint8_t byte,
                                   uint32_t capacity)
{
    if (bitstream->length >= capacity) {
        return false;
    }
    bitstream->data[bitstream->length++] = byte;
    return true;
}

static bool hbprobe_gowin_find_write_data_segment(const hbprobe_gowin_bitstream_t *bitstream,
                                                  uint32_t fs_frame_bytes,
                                                  uint32_t *trailer_offset)
{
    const uint8_t *data = bitstream->data;
    const uint32_t length = bitstream->length;
    const uint32_t limit = length < 4096U ? length : 4096U;

    for (uint32_t i = 0; i + 4U <= limit; i++) {
        if (!hbprobe_gowin_fs_cmd_matches(data[i], GOWIN_WRITE_DATA)) {
            continue;
        }

        const uint32_t count = (((uint32_t)data[i + 1U] & 0x7fU) << 16) |
                               ((uint32_t)data[i + 2U] << 8) |
                               (uint32_t)data[i + 3U];
        if (count == 0U) {
            continue;
        }
        if (count > UINT32_MAX / fs_frame_bytes) {
            continue;
        }
        const uint32_t payload_bytes = count * fs_frame_bytes;
        if (i + 4U + payload_bytes > length) {
            continue;
        }

        *trailer_offset = i + 4U + payload_bytes;
        return true;
    }

    return false;
}

static bool hbprobe_gowin_find_usercode(const hbprobe_gowin_bitstream_t *bitstream,
                                        uint32_t offset, uint32_t *usercode)
{
    const uint8_t *data = bitstream->data;
    const uint32_t length = bitstream->length;

    for (uint32_t i = offset; i + 8U <= length; i++) {
        if (!hbprobe_gowin_fs_cmd_matches(data[i], GOWIN_WRITE_USERCODE)) {
            continue;
        }
        if (data[i + 1U] != 0U || data[i + 2U] != 0U || data[i + 3U] != 0U) {
            continue;
        }

        *usercode = ((uint32_t)data[i + 4U] << 24) |
                    ((uint32_t)data[i + 5U] << 16) |
                    ((uint32_t)data[i + 6U] << 8) |
                    (uint32_t)data[i + 7U];
        return true;
    }

    return false;
}

static uint8_t hbprobe_gowin_reverse8(uint8_t value)
{
    value = (uint8_t)(((value & 0xf0U) >> 4) | ((value & 0x0fU) << 4));
    value = (uint8_t)(((value & 0xccU) >> 2) | ((value & 0x33U) << 2));
    value = (uint8_t)(((value & 0xaaU) >> 1) | ((value & 0x55U) << 1));
    return value;
}

static bool hbprobe_gowin_parse_fs_image(const uint8_t *image, uint32_t image_size,
                                         hbprobe_gowin_bitstream_t *bitstream)
{
    uint32_t offset = 0;
    bool header_done = false;

    bitstream->is_fs = true;
    while (!header_done) {
        const uint8_t *line = NULL;
        uint32_t line_length = 0;
        if (!hbprobe_gowin_get_line(image, image_size, &offset, &line, &line_length)) {
            return false;
        }
        if (line_length == 0U || line[0] == '/') {
            continue;
        }
        if (!hbprobe_gowin_line_is_bits(line, line_length)) {
            return false;
        }

        for (uint32_t i = 0; i < line_length; i += 8U) {
            const uint8_t byte = (uint8_t)hbprobe_gowin_read_bits_be(&line[i], 8U);
            if (!hbprobe_gowin_add_byte(bitstream, byte, image_size)) {
                return false;
            }
        }

        const uint8_t key = (uint8_t)hbprobe_gowin_read_bits_be(line, 8U);
        const uint32_t value_bits = line_length - 8U;
        const uint64_t value = hbprobe_gowin_read_bits_be(&line[8], value_bits);
        if (key == 0x06U) {
            bitstream->has_fs_id = true;
            bitstream->fs_id = (uint32_t)value;
        } else if (key == GOWIN_WRITE_DATA) {
            bitstream->crc_en = (value & (1ULL << 23)) != 0ULL;
            header_done = true;
        }
    }

    uint8_t byte = 0;
    uint32_t bit_count = 0;
    while (offset < image_size) {
        const uint8_t c = image[offset++];
        if (c == '\n' || c == '\r') {
            continue;
        }
        if (c != '0' && c != '1') {
            return false;
        }

        byte = (uint8_t)((byte << 1) | (c == '1' ? 1U : 0U));
        bit_count++;
        if (bit_count == 8U) {
            if (!hbprobe_gowin_add_byte(bitstream, byte, image_size)) {
                return false;
            }
            byte = 0;
            bit_count = 0;
        }
    }

    return bit_count == 0U && bitstream->length != 0U;
}

static bool hbprobe_gowin_parse_image(hbprobe_gowin_bitstream_t *bitstream, bool reverse_bytes)
{
    const uint8_t *image = s_prog.image;
    const uint32_t image_size = s_prog.received_size;
    memset(bitstream, 0, sizeof(*bitstream));

    if (image == NULL || image_size == 0U) {
        return false;
    }

    bitstream->data = heap_caps_malloc(image_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (bitstream->data == NULL) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_ALLOC_FAIL);
        return false;
    }

    if (hbprobe_gowin_image_looks_like_fs(image, image_size)) {
        if (!hbprobe_gowin_parse_fs_image(image, image_size, bitstream)) {
            return false;
        }

        uint32_t trailer_offset = 0;
        const uint32_t frame_bytes = HBPROBE_GOWIN_GW1N4_ADDRESS_BYTES +
                                     (bitstream->crc_en ? HBPROBE_GOWIN_FS_FRAME_CRC_BYTES : 0U);
        if (hbprobe_gowin_find_write_data_segment(bitstream, frame_bytes, &trailer_offset)) {
            bitstream->has_usercode =
                hbprobe_gowin_find_usercode(bitstream, trailer_offset, &bitstream->usercode);
        }
    } else {
        memcpy(bitstream->data, image, image_size);
        bitstream->length = image_size;
    }

    if (reverse_bytes) {
        for (uint32_t i = 0; i < bitstream->length; i++) {
            bitstream->data[i] = hbprobe_gowin_reverse8(bitstream->data[i]);
        }
    }

    return bitstream->length != 0U;
}

static void hbprobe_gowin_jtag_set_instr(uint8_t instr)
{
    hbprobe_jtag_io_shift_ir(instr, 8U);
    hbprobe_jtag_io_run_idle(3U);
}

static uint32_t hbprobe_gowin_jtag_read_register1149(uint8_t reg)
{
    hbprobe_gowin_jtag_set_instr(reg);
    return (uint32_t)hbprobe_jtag_io_shift_dr_zero_u64(HBPROBE_GOWIN_JTAG1149_REGISTER_BITS);
}

static uint32_t hbprobe_gowin_jtag_shift_dr_u32(uint32_t value)
{
    return hbprobe_jtag_io_shift_dr_u32(value);
}

static void hbprobe_gowin_jtag_run_idle_us(uint32_t duration_us)
{
    /*
     * The Run-Test/Idle-only TCK loop has less per-bit work than Shift-DR, so
     * it can run faster than the nominal JTAG frequency. The Gowin flash timing
     * requirements are wall-time requirements; over-generate idle clocks so the
     * physical idle interval does not fall below the documented microseconds.
     */
    const uint64_t cycles =
        (((uint64_t)HBPROBE_GOWIN_JTAG_CLOCK_HZ * (uint64_t)duration_us *
          HBPROBE_GOWIN_FLASH_RUNTEST_CYCLE_SCALE) + 999999ULL) /
        1000000ULL;
    hbprobe_jtag_io_run_idle(cycles > UINT32_MAX ? UINT32_MAX : (uint32_t)cycles);
}

static bool hbprobe_gowin_make_flash_payload(const hbprobe_gowin_bitstream_t *bitstream,
                                             uint32_t first_word,
                                             uint8_t **payload,
                                             uint32_t *payload_bytes)
{
    if (bitstream->length < 4U) {
        return false;
    }

    const uint32_t unpadded = bitstream->length;
    if (unpadded > UINT32_MAX - (HBPROBE_GOWIN_FLASH_PAGE_BYTES - 1U)) {
        return false;
    }

    const uint32_t padded =
        (unpadded + (HBPROBE_GOWIN_FLASH_PAGE_BYTES - 1U)) &
        ~(HBPROBE_GOWIN_FLASH_PAGE_BYTES - 1U);
    uint8_t *out = heap_caps_malloc(padded, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (out == NULL) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_ALLOC_FAIL);
        return false;
    }

    memset(out, 0xff, padded);
    memcpy(out, bitstream->data, bitstream->length);
    out[0] = (uint8_t)(first_word >> 24);
    out[1] = (uint8_t)(first_word >> 16);
    out[2] = (uint8_t)(first_word >> 8);
    out[3] = (uint8_t)first_word;

    *payload = out;
    *payload_bytes = padded;
    return true;
}

static void hbprobe_gowin_erase_sram1149(bool leave_idcode)
{
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_ENABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_ERASE_SRAM);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    esp_rom_delay_us(10000U);
    hbprobe_gowin_jtag_set_instr(GOWIN_SRAM_ERASE_DONE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    if (leave_idcode) {
        hbprobe_gowin_jtag_set_instr(GOWIN_IDCODE);
    }
    esp_rom_delay_us(100000U);
}

static uint32_t hbprobe_gowin_validate_final_status(uint32_t status)
{
    if (status == 0U || status == UINT32_MAX) {
        return HBPROBE_GOWIN_PROG_STATUS_JTAG_FAIL;
    }
    if ((status & GOWIN_STATUS_ERROR_MASK) != 0U) {
        return HBPROBE_GOWIN_PROG_STATUS_FPGA_STATUS;
    }
    if ((status & GOWIN_STATUS_CONFIGURED_MASK) != GOWIN_STATUS_CONFIGURED_MASK) {
        return HBPROBE_GOWIN_PROG_STATUS_FPGA_STATUS;
    }
    return HBPROBE_GOWIN_PROG_STATUS_OK;
}

static uint32_t hbprobe_gowin_program_sram_jtag(const hbprobe_gowin_bitstream_t *bitstream)
{
    uint32_t status = HBPROBE_GOWIN_PROG_STATUS_OK;
    const int64_t jtag_start_us = esp_timer_get_time();

    hbprobe_dap_lock();
    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_JTAG_SETUP);
    hbprobe_dap_jtag_connect_setup();
    hbprobe_jtag_io_set_clock_hz(HBPROBE_GOWIN_JTAG_CLOCK_HZ);
    s_prog.jtag_clock_hz = HBPROBE_GOWIN_JTAG_CLOCK_HZ;
    hbprobe_jtag_io_tap_reset();

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_PREAMBLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_JTAG1149_PREAMBLE);
    s_prog.idcode = hbprobe_gowin_jtag_read_register1149(GOWIN_IDCODE);
    s_prog.status_initial = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_JTAG1149_PREAMBLE);
    s_prog.status_after_preamble = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    hbprobe_gowin_jtag_set_instr(GOWIN_IDCODE);

    if (bitstream->has_fs_id && s_prog.idcode != bitstream->fs_id) {
        status = HBPROBE_GOWIN_PROG_STATUS_ID_MISMATCH;
        goto out;
    }

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_ERASE1);
    hbprobe_gowin_erase_sram1149(true);
    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_ERASE2);
    hbprobe_gowin_erase_sram1149(false);
    s_prog.status_after_erase = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_TRANSFER);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_ENABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_ADDRESS_INITIALIZATION);
    hbprobe_gowin_jtag_set_instr(GOWIN_TRANSFER_CONFIGURATION_DATA);
    hbprobe_jtag_io_shift_dr(bitstream->data, NULL, bitstream->length * 8U);
    hbprobe_jtag_io_run_idle(3U);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_VERIFY);
    s_prog.usercode_read = hbprobe_gowin_jtag_read_register1149(GOWIN_READ_USERCODE);
    s_prog.status_final = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    s_prog.status_final = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);

    status = hbprobe_gowin_validate_final_status(s_prog.status_final);
    if (status == HBPROBE_GOWIN_PROG_STATUS_OK && bitstream->has_usercode &&
        s_prog.usercode_read != bitstream->usercode) {
        status = HBPROBE_GOWIN_PROG_STATUS_USERCODE_MISMATCH;
    }

out:
    s_prog.jtag_elapsed_us = hbprobe_gowin_elapsed_since_us(jtag_start_us);
    hbprobe_dap_unlock();
    return status;
}

static uint32_t hbprobe_gowin_program_flash_jtag(const hbprobe_gowin_bitstream_t *bitstream)
{
    uint8_t *payload = NULL;
    uint32_t payload_bytes = 0;
    uint32_t status = HBPROBE_GOWIN_PROG_STATUS_OK;
    uint32_t payload_words = 0;
    uint32_t pages = 0;
    const int64_t jtag_start_us = esp_timer_get_time();

    hbprobe_dap_lock();
    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_JTAG_SETUP);
    hbprobe_dap_jtag_connect_setup();
    hbprobe_jtag_io_set_clock_hz(HBPROBE_GOWIN_JTAG_CLOCK_HZ);
    s_prog.jtag_clock_hz = HBPROBE_GOWIN_JTAG_CLOCK_HZ;
    hbprobe_jtag_io_tap_reset();

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_PREAMBLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_JTAG1149_PREAMBLE);
    s_prog.idcode = hbprobe_gowin_jtag_read_register1149(GOWIN_IDCODE);
    s_prog.status_initial = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_JTAG1149_PREAMBLE);
    s_prog.status_after_preamble = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    hbprobe_gowin_jtag_set_instr(GOWIN_IDCODE);

    if (s_prog.idcode == 0U || s_prog.idcode == UINT32_MAX) {
        status = HBPROBE_GOWIN_PROG_STATUS_JTAG_FAIL;
        goto out;
    }
    if (bitstream->has_fs_id && s_prog.idcode != bitstream->fs_id) {
        status = HBPROBE_GOWIN_PROG_STATUS_ID_MISMATCH;
        goto out;
    }

    if (!hbprobe_gowin_make_flash_payload(bitstream,
                                          HBPROBE_GOWIN_FLASH_READABLE_PATTERN_T_PROCESS,
                                          &payload, &payload_bytes)) {
        status = s_prog.status != HBPROBE_GOWIN_PROG_STATUS_OK ?
                 s_prog.status : HBPROBE_GOWIN_PROG_STATUS_ALLOC_FAIL;
        goto out;
    }
    payload_words = payload_bytes / 4U;
    pages = payload_bytes / HBPROBE_GOWIN_FLASH_PAGE_BYTES;
    s_prog.flash_payload_bytes = payload_bytes;
    s_prog.flash_pages = pages;
    s_prog.verify_words = payload_words;

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_FLASH_ERASE);
    hbprobe_gowin_erase_sram1149(true);
    hbprobe_gowin_erase_sram1149(false);
    (void)hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    (void)hbprobe_gowin_jtag_read_register1149(GOWIN_IDCODE);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_ENABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_ERASE_FLASH);
    hbprobe_gowin_jtag_shift_dr_u32(0U);
    vTaskDelay(pdMS_TO_TICKS(HBPROBE_GOWIN_FLASH_ERASE_WAIT_MS));
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    hbprobe_gowin_jtag_set_instr(GOWIN_IDCODE);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    hbprobe_gowin_jtag_set_instr(GOWIN_RELOAD);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    vTaskDelay(pdMS_TO_TICKS(HBPROBE_GOWIN_FLASH_RELOAD_WAIT_MS));
    (void)hbprobe_gowin_jtag_read_register1149(GOWIN_IDCODE);
    (void)hbprobe_gowin_jtag_read_register1149(GOWIN_IDCODE);
    s_prog.status_after_erase = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    s_prog.status_after_erase = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    s_prog.status_after_erase = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_FLASH_PROGRAM);
    for (uint32_t page = 0; page < pages; page++) {
        s_prog.flash_current_page = page;
        s_prog.flash_current_word = 0;
        if (page != 0U) {
            hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
            hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
        }
        hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_ENABLE);
        hbprobe_gowin_jtag_set_instr(GOWIN_WRITE_FLASH_PAGE);
        hbprobe_gowin_jtag_shift_dr_u32(page * HBPROBE_GOWIN_FLASH_PAGE_WORDS);
        hbprobe_gowin_jtag_run_idle_us(HBPROBE_GOWIN_FLASH_ADDRESS_RUNTEST_US);

        const uint32_t page_offset = page * HBPROBE_GOWIN_FLASH_PAGE_BYTES;
        for (uint32_t word = 0; word < HBPROBE_GOWIN_FLASH_PAGE_WORDS; word++) {
            const uint32_t word_offset = page_offset + (word * 4U);
            s_prog.flash_current_word = word;
            hbprobe_gowin_jtag_shift_dr_u32(hbprobe_gowin_u32_be(&payload[word_offset]));
            hbprobe_gowin_jtag_run_idle_us(HBPROBE_GOWIN_FLASH_Y_PAGE_RUNTEST_US);
        }
        hbprobe_gowin_jtag_run_idle_us(HBPROBE_GOWIN_FLASH_X_PAGE_RUNTEST_US);
    }
    s_prog.flash_current_page = pages;

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_FLASH_RELOAD);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    vTaskDelay(pdMS_TO_TICKS(HBPROBE_GOWIN_FLASH_PROGRAM_SETTLE_WAIT_MS));
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    hbprobe_gowin_jtag_set_instr(GOWIN_RELOAD);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    vTaskDelay(pdMS_TO_TICKS(HBPROBE_GOWIN_FLASH_RELOAD_WAIT_MS));

    hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_VERIFY);
    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_ENABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_READ_FLASH);
    hbprobe_gowin_jtag_shift_dr_u32(0U);
    for (uint32_t base_word = 0; base_word < payload_words;) {
        uint32_t readback[HBPROBE_GOWIN_FLASH_VERIFY_CHUNK_WORDS];
        uint32_t chunk = payload_words - base_word;
        if (chunk > HBPROBE_GOWIN_FLASH_VERIFY_CHUNK_WORDS) {
            chunk = HBPROBE_GOWIN_FLASH_VERIFY_CHUNK_WORDS;
        }

        hbprobe_jtag_io_shift_dr_zero52_low32_series(readback, chunk);
        for (uint32_t i = 0; i < chunk; i++) {
            const uint32_t word = base_word + i;
            s_prog.verify_current_word = word;
            const uint32_t expected = hbprobe_gowin_u32_be(&payload[word * 4U]);
            if (readback[i] != expected) {
                s_prog.verify_mismatch_index = word;
                s_prog.verify_expected = expected;
                s_prog.verify_actual = readback[i];
                status = HBPROBE_GOWIN_PROG_STATUS_VERIFY_MISMATCH;
                break;
            }
        }

        if (status != HBPROBE_GOWIN_PROG_STATUS_OK) {
            break;
        }
        base_word += chunk;
    }
    if (status == HBPROBE_GOWIN_PROG_STATUS_OK) {
        s_prog.verify_current_word = payload_words > 0U ? payload_words - 1U : 0U;
    }

    hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
    hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
    if (status == HBPROBE_GOWIN_PROG_STATUS_OK) {
        hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_ENABLE);
        hbprobe_gowin_jtag_set_instr(GOWIN_WRITE_FLASH_PAGE);
        hbprobe_gowin_jtag_shift_dr_u32(0U);
        hbprobe_gowin_jtag_run_idle_us(HBPROBE_GOWIN_FLASH_ADDRESS_RUNTEST_US);
        hbprobe_gowin_jtag_shift_dr_u32(HBPROBE_GOWIN_FLASH_AUTOBOOT_PATTERN_GW1N);
        hbprobe_gowin_jtag_run_idle_us(HBPROBE_GOWIN_FLASH_Y_PAGE_RUNTEST_US);
        hbprobe_gowin_jtag_run_idle_us(HBPROBE_GOWIN_FLASH_X_PAGE_RUNTEST_US);

        hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_FLASH_RELOAD);
        hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
        hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
        vTaskDelay(pdMS_TO_TICKS(HBPROBE_GOWIN_FLASH_PROGRAM_SETTLE_WAIT_MS));
        hbprobe_gowin_jtag_set_instr(GOWIN_CONFIG_DISABLE);
        hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
        hbprobe_gowin_jtag_set_instr(GOWIN_RELOAD);
        hbprobe_gowin_jtag_set_instr(GOWIN_NO_OP);
        vTaskDelay(pdMS_TO_TICKS(HBPROBE_GOWIN_FLASH_RELOAD_WAIT_MS));
    }
    s_prog.status_final = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    s_prog.status_final = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    s_prog.status_final = hbprobe_gowin_jtag_read_register1149(GOWIN_STATUS_REGISTER);
    s_prog.usercode_read = hbprobe_gowin_jtag_read_register1149(GOWIN_READ_USERCODE);

    if (status == HBPROBE_GOWIN_PROG_STATUS_OK) {
        status = hbprobe_gowin_validate_final_status(s_prog.status_final);
    }
    if (status == HBPROBE_GOWIN_PROG_STATUS_OK && bitstream->has_usercode &&
        s_prog.usercode_read != bitstream->usercode) {
        status = HBPROBE_GOWIN_PROG_STATUS_USERCODE_MISMATCH;
    }

out:
    s_prog.jtag_elapsed_us = hbprobe_gowin_elapsed_since_us(jtag_start_us);
    hbprobe_dap_unlock();
    heap_caps_free(payload);
    return status;
}

static void hbprobe_gowin_program_task(void *arg)
{
    (void)arg;

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        const uint32_t target = s_prog.target;
        hbprobe_gowin_bitstream_t bitstream;
        hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_PARSE);
        const int64_t parse_start_us = esp_timer_get_time();
        bool parsed = hbprobe_gowin_parse_image(&bitstream,
                                                target == HBPROBE_GOWIN_PROG_TARGET_SRAM);
        s_prog.parse_elapsed_us = hbprobe_gowin_elapsed_since_us(parse_start_us);
        if (!parsed) {
            if (s_prog.status == HBPROBE_GOWIN_PROG_STATUS_OK) {
                hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_IMAGE_FORMAT);
            }
            if (bitstream.data != NULL) {
                heap_caps_free(bitstream.data);
            }
            hbprobe_csi_hw_owner_release(
                HBPROBE_CSI_HW_OWNER_GOWIN_PROGRAM);
            continue;
        }

        s_prog.fs_idcode = bitstream.has_fs_id ? bitstream.fs_id : 0U;
        s_prog.usercode_expected = bitstream.has_usercode ? bitstream.usercode : 0U;
        s_prog.bitstream_bytes = bitstream.length;
        s_prog.bitstream_bits = bitstream.length * 8U;

        uint32_t status;
        if (target == HBPROBE_GOWIN_PROG_TARGET_FLASH) {
            status = hbprobe_gowin_program_flash_jtag(&bitstream);
        } else {
            status = hbprobe_gowin_program_sram_jtag(&bitstream);
        }
        heap_caps_free(bitstream.data);
        s_prog.program_elapsed_us = hbprobe_gowin_elapsed_us();

        if (status == HBPROBE_GOWIN_PROG_STATUS_OK) {
            hbprobe_gowin_set_stage(HBPROBE_GOWIN_STAGE_DONE);
            s_prog.status = HBPROBE_GOWIN_PROG_STATUS_OK;
            s_prog.last_error = HBPROBE_GOWIN_PROG_STATUS_OK;
            s_prog.state = HBPROBE_GOWIN_PROG_STATE_PROGRAMMED;
            ESP_LOGI(TAG, "%s programmed id=0x%08lx status=0x%08lx usercode=0x%08lx bytes=%lu",
                     target == HBPROBE_GOWIN_PROG_TARGET_FLASH ? "flash" : "SRAM",
                     (unsigned long)s_prog.idcode, (unsigned long)s_prog.status_final,
                     (unsigned long)s_prog.usercode_read, (unsigned long)s_prog.bitstream_bytes);
        } else {
            hbprobe_gowin_set_error(status);
            ESP_LOGW(TAG, "%s program failed status=0x%08lx id=0x%08lx fpga_status=0x%08lx",
                     target == HBPROBE_GOWIN_PROG_TARGET_FLASH ? "flash" : "SRAM",
                     (unsigned long)status, (unsigned long)s_prog.idcode,
                     (unsigned long)s_prog.status_final);
        }
        hbprobe_csi_hw_owner_release(HBPROBE_CSI_HW_OWNER_GOWIN_PROGRAM);
    }
}

void hbprobe_gowin_prog_init(void)
{
    if (s_prog_task != NULL) {
        return;
    }

    const BaseType_t ret = xTaskCreatePinnedToCore(hbprobe_gowin_program_task,
                                                   "gowin_prog",
                                                   HBPROBE_GOWIN_PROG_TASK_STACK,
                                                   NULL,
                                                   HBPROBE_GOWIN_PROG_TASK_PRIORITY,
                                                   &s_prog_task,
                                                   HBPROBE_GOWIN_PROG_TASK_CORE);
    if (ret != pdPASS) {
        s_prog_task = NULL;
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_TASK_FAIL);
    }
}

static void hbprobe_gowin_begin(const uint8_t *request, uint32_t request_len)
{
    if (request_len < 16U) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_LENGTH);
        return;
    }
    if (s_prog.state == HBPROBE_GOWIN_PROG_STATE_PROGRAMMING) {
        hbprobe_gowin_set_busy();
        return;
    }

    const uint32_t version = request[2];
    const uint32_t target = request[3];
    const uint32_t flags = hbprobe_gowin_u32_le(&request[4]);
    const uint32_t expected_size = hbprobe_gowin_u32_le(&request[8]);
    const uint32_t expected_crc32 = hbprobe_gowin_u32_le(&request[12]);

    hbprobe_gowin_prog_clear();
    if (version != HBPROBE_GOWIN_PROG_VERSION) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_VERSION);
        return;
    }
    if (!hbprobe_gowin_valid_target(target)) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_TARGET);
        return;
    }
    if (expected_size == 0U || expected_size > HBPROBE_GOWIN_PROG_MAX_IMAGE_BYTES) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_LENGTH);
        return;
    }

    s_prog.image = heap_caps_malloc(expected_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_prog.image == NULL) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_ALLOC_FAIL);
        return;
    }

    s_prog.capacity = expected_size;
    s_prog.expected_size = expected_size;
    s_prog.expected_crc32 = expected_crc32;
    s_prog.target = target;
    s_prog.flags = flags;
    s_prog.start_us = esp_timer_get_time();
    s_prog.state = HBPROBE_GOWIN_PROG_STATE_RECEIVING;
    s_prog.status = HBPROBE_GOWIN_PROG_STATUS_OK;
}

static void hbprobe_gowin_data(const uint8_t *request, uint32_t request_len)
{
    if (request_len < 12U) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_LENGTH);
        return;
    }
    if (request[2] != HBPROBE_GOWIN_PROG_VERSION) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_VERSION);
        return;
    }
    if (s_prog.state != HBPROBE_GOWIN_PROG_STATE_RECEIVING || s_prog.image == NULL) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_STATE);
        return;
    }

    const uint32_t sequence = hbprobe_gowin_u32_le(&request[4]);
    const uint32_t offset = hbprobe_gowin_u32_le(&request[8]);
    const uint32_t payload_len = request_len - 12U;

    if (sequence != s_prog.sequence) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_SEQUENCE);
        return;
    }
    if (offset != s_prog.received_size) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_OFFSET);
        return;
    }
    if (payload_len == 0U || payload_len > s_prog.expected_size - s_prog.received_size) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_OVERFLOW);
        return;
    }

    memcpy(s_prog.image + s_prog.received_size, &request[12], payload_len);
    s_prog.running_crc32 = esp_rom_crc32_le(s_prog.running_crc32, &request[12], payload_len);
    s_prog.received_size += payload_len;
    s_prog.sequence++;
}

static void hbprobe_gowin_end(const uint8_t *request, uint32_t request_len)
{
    if (request_len < 3U) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_LENGTH);
        return;
    }
    if (request[2] != HBPROBE_GOWIN_PROG_VERSION) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_VERSION);
        return;
    }
    if (s_prog.state != HBPROBE_GOWIN_PROG_STATE_RECEIVING) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_STATE);
        return;
    }
    if (s_prog.received_size != s_prog.expected_size) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_SIZE_MISMATCH);
        return;
    }
    if (s_prog.running_crc32 != s_prog.expected_crc32) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_CRC_MISMATCH);
        return;
    }

    s_prog.status = HBPROBE_GOWIN_PROG_STATUS_OK;
    s_prog.last_error = HBPROBE_GOWIN_PROG_STATUS_OK;
    s_prog.state = HBPROBE_GOWIN_PROG_STATE_READY;
}

static void hbprobe_gowin_program_start(const uint8_t *request, uint32_t request_len,
                                        uint32_t target)
{
    if (request_len < 3U) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_LENGTH);
        return;
    }
    if (request[2] != HBPROBE_GOWIN_PROG_VERSION) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_VERSION);
        return;
    }
    if (s_prog_task == NULL) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_TASK_FAIL);
        return;
    }
    if (s_prog.state == HBPROBE_GOWIN_PROG_STATE_PROGRAMMING) {
        hbprobe_gowin_set_busy();
        return;
    }
    if (s_prog.state != HBPROBE_GOWIN_PROG_STATE_READY || s_prog.image == NULL) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_STATE);
        return;
    }
    if (s_prog.target != target) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_UNSUPPORTED);
        return;
    }
    if (!hbprobe_csi_hw_owner_try_acquire(
            HBPROBE_CSI_HW_OWNER_GOWIN_PROGRAM)) {
        hbprobe_gowin_set_busy();
        return;
    }

    hbprobe_gowin_reset_program_fields();
    s_prog.status = HBPROBE_GOWIN_PROG_STATUS_OK;
    s_prog.last_error = HBPROBE_GOWIN_PROG_STATUS_OK;
    s_prog.start_us = esp_timer_get_time();
    s_prog.state = HBPROBE_GOWIN_PROG_STATE_PROGRAMMING;
    xTaskNotifyGive(s_prog_task);
}

bool hbprobe_gowin_prog_bulk_execute(const uint8_t *request, uint32_t request_len,
                                     uint8_t *response, uint32_t response_capacity,
                                     uint32_t *response_len)
{
    if (request == NULL || request_len < 2U ||
        request[0] != HBPROBE_GOWIN_PROG_USB_CMD) {
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_COMMAND);
        return hbprobe_gowin_write_status_response(0, response, response_capacity, response_len);
    }

    const uint8_t op = request[1];
    switch (op) {
    case HBPROBE_GOWIN_PROG_OP_BEGIN:
        hbprobe_gowin_begin(request, request_len);
        break;
    case HBPROBE_GOWIN_PROG_OP_DATA:
        hbprobe_gowin_data(request, request_len);
        break;
    case HBPROBE_GOWIN_PROG_OP_END:
        hbprobe_gowin_end(request, request_len);
        break;
    case HBPROBE_GOWIN_PROG_OP_STATUS:
        break;
    case HBPROBE_GOWIN_PROG_OP_CLEAR:
        hbprobe_gowin_prog_clear();
        break;
    case HBPROBE_GOWIN_PROG_OP_PROGRAM_SRAM:
        hbprobe_gowin_program_start(request, request_len, HBPROBE_GOWIN_PROG_TARGET_SRAM);
        break;
    case HBPROBE_GOWIN_PROG_OP_PROGRAM_FLASH:
        hbprobe_gowin_program_start(request, request_len, HBPROBE_GOWIN_PROG_TARGET_FLASH);
        break;
    default:
        hbprobe_gowin_set_error(HBPROBE_GOWIN_PROG_STATUS_BAD_COMMAND);
        break;
    }

    return hbprobe_gowin_write_status_response(op, response, response_capacity, response_len);
}

const uint8_t *hbprobe_gowin_prog_image_data(uint32_t *size, uint32_t *target,
                                             uint32_t *crc32)
{
    if (s_prog.state != HBPROBE_GOWIN_PROG_STATE_READY || s_prog.image == NULL) {
        return NULL;
    }

    if (size != NULL) {
        *size = s_prog.received_size;
    }
    if (target != NULL) {
        *target = s_prog.target;
    }
    if (crc32 != NULL) {
        *crc32 = s_prog.running_crc32;
    }
    return s_prog.image;
}
