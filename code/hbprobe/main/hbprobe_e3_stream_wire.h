#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HBPROBE_E3_WIRE_CHANNEL_COUNT 8U
#define HBPROBE_E3_WIRE_SAMPLE_RATE_HZ 160000000U
#define HBPROBE_E3_WIRE_SAMPLES_PER_BLOCK 1024U
#define HBPROBE_E3_WIRE_CSI_FRAME_BYTES 15360U

#define HBPROBE_E3_WIRE_MANIFEST_MAGIC 0x4d533345U
#define HBPROBE_E3_WIRE_MANIFEST_VERSION 1U
#define HBPROBE_E3_WIRE_MANIFEST_BYTES 128U

enum {
    HBPROBE_E3_WIRE_TRIGGER_OFF = 0,
    HBPROBE_E3_WIRE_TRIGGER_LEVEL = 1,
    HBPROBE_E3_WIRE_TRIGGER_RISE = 2,
    HBPROBE_E3_WIRE_TRIGGER_FALL = 3,
};

enum {
    HBPROBE_E3_WIRE_MANIFEST_TRIGGER_SEEN = 1U << 0,
    HBPROBE_E3_WIRE_MANIFEST_STOP_TARGET_REACHED = 1U << 1,
    HBPROBE_E3_WIRE_MANIFEST_MISSING_PRE = 1U << 2,
    HBPROBE_E3_WIRE_MANIFEST_INCOMPLETE_POST = 1U << 3,
    HBPROBE_E3_WIRE_MANIFEST_HISTORY_OVERFLOW = 1U << 4,
    HBPROBE_E3_WIRE_MANIFEST_DATA_INVALID = 1U << 5,
    HBPROBE_E3_WIRE_MANIFEST_KNOWN_FLAGS = 0x003fU,
};

#define HBPROBE_E3_WIRE_CAPTURE_RING_STATE_MASK UINT32_C(0xff)
#define HBPROBE_E3_WIRE_FPGA_PIPELINE_STATUS_SHIFT 8U
#define HBPROBE_E3_WIRE_FPGA_PIPELINE_STATUS_MASK \
    (UINT32_C(0xff) << HBPROBE_E3_WIRE_FPGA_PIPELINE_STATUS_SHIFT)

typedef struct {
    uint64_t session_id;
    uint8_t trigger_mode;
    uint16_t trigger_mask;
    uint16_t trigger_value;
    uint16_t channel_enable;
    uint32_t sample_rate_hz;
    uint16_t manifest_flags;
    uint32_t ring_capacity_frames;
    uint32_t pre_trigger_frames;
    uint32_t prefill_frames;
    uint32_t post_trigger_frames;
    uint32_t stop_guard_frames;
    uint64_t retained_first_generation;
    uint32_t retained_frame_count;
    uint64_t irq_completed_generation;
    uint64_t stop_generation_exclusive;
    uint32_t lane_rate_bps;
    uint32_t csi_error_count;
    uint32_t vdma_error_count;
    uint32_t dropped_frame_count;
    uint32_t usb_error_count;
    uint32_t capture_state_flags;
    uint64_t csi_completed_frame_count;
    uint64_t first_prlb_sequence;
} hbprobe_e3_wire_manifest_t;

#define HBPROBE_E3_PRLB_MAGIC 0x424c5250U
#define HBPROBE_E3_PRLB_VERSION 1U
#define HBPROBE_E3_PRLB_HEADER_BYTES 64U
#define HBPROBE_E3_PRLB_BLOCK_BYTES 65024U
#define HBPROBE_E3_PRLB_PAYLOAD_CAPACITY \
    (HBPROBE_E3_PRLB_BLOCK_BYTES - HBPROBE_E3_PRLB_HEADER_BYTES)
#define HBPROBE_E3_PRLB_MODE_CSI_E3_WORD_STREAM 3U

enum {
    HBPROBE_E3_PRLB_FLAG_FINAL = 1U << 0,
    HBPROBE_E3_PRLB_FLAG_STOP = 1U << 1,
    HBPROBE_E3_PRLB_FLAG_WRAP = 1U << 2,
    HBPROBE_E3_PRLB_FLAG_SESSION_START = 1U << 8,
    HBPROBE_E3_PRLB_FLAG_SESSION_END = 1U << 9,
    HBPROBE_E3_PRLB_FLAG_HAS_MANIFEST = 1U << 10,
    HBPROBE_E3_PRLB_FLAG_DATA_INVALID = 1U << 11,
    HBPROBE_E3_PRLB_KNOWN_FLAGS = 0x00000f07U,
};

typedef struct {
    uint32_t flags;
    uint64_t sequence;
    uint32_t block_index;
    uint32_t payload_bytes;
    uint32_t frame_count;
    uint32_t sample_rate_hz;
    uint32_t channel_mask;
    uint64_t first_transport_generation;
    uint32_t payload_crc32;
    uint32_t header_crc32;
} hbprobe_e3_prlb_header_t;

enum {
    HBPROBE_E3_WIRE_OK = 0,
    HBPROBE_E3_WIRE_ERR_ARGUMENT = -1,
    HBPROBE_E3_WIRE_ERR_MANIFEST = -2,
    HBPROBE_E3_WIRE_ERR_CRC = -3,
    HBPROBE_E3_WIRE_ERR_PRLB = -4,
};

uint32_t hbprobe_e3_wire_crc32(const uint8_t *data, size_t len);
uint32_t hbprobe_e3_wire_crc32_update(uint32_t crc, const uint8_t *data,
                                      size_t len);

int hbprobe_e3_wire_manifest_pack(
    const hbprobe_e3_wire_manifest_t *manifest,
    uint8_t out[HBPROBE_E3_WIRE_MANIFEST_BYTES]);
int hbprobe_e3_wire_manifest_unpack(
    const uint8_t data[HBPROBE_E3_WIRE_MANIFEST_BYTES],
    hbprobe_e3_wire_manifest_t *manifest);

int hbprobe_e3_prlb_header_pack(
    const hbprobe_e3_prlb_header_t *header,
    const uint8_t *payload,
    uint8_t out[HBPROBE_E3_PRLB_HEADER_BYTES]);
int hbprobe_e3_prlb_header_pack_crc(
    const hbprobe_e3_prlb_header_t *header,
    uint32_t payload_crc32,
    uint8_t out[HBPROBE_E3_PRLB_HEADER_BYTES]);
int hbprobe_e3_prlb_header_unpack(
    const uint8_t data[HBPROBE_E3_PRLB_HEADER_BYTES],
    const uint8_t *payload,
    size_t payload_bytes,
    hbprobe_e3_prlb_header_t *header);

#ifdef __cplusplus
}
#endif
