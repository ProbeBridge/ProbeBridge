#include "hbprobe_e3_stream_wire.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t read_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static hbprobe_e3_wire_manifest_t golden_manifest(void)
{
    return (hbprobe_e3_wire_manifest_t) {
        .session_id = UINT64_C(0x0123456789abcdef),
        .trigger_mode = HBPROBE_E3_WIRE_TRIGGER_RISE,
        .trigger_mask = 0x00a5,
        .trigger_value = 0x0021,
        .channel_enable = 0x00ff,
        .sample_rate_hz = 800000000U,
        .manifest_flags = HBPROBE_E3_WIRE_MANIFEST_TRIGGER_SEEN |
                          HBPROBE_E3_WIRE_MANIFEST_STOP_TARGET_REACHED,
        .ring_capacity_frames = 64,
        .pre_trigger_frames = 12,
        .prefill_frames = 4,
        .post_trigger_frames = 7,
        .stop_guard_frames = 3,
        .retained_first_generation = UINT64_C(0x100000002),
        .retained_frame_count = 20,
        .irq_completed_generation = UINT64_C(0x10000000e),
        .stop_generation_exclusive = UINT64_C(0x100000015),
        .lane_rate_bps = 1000000000U,
        .csi_error_count = 1,
        .vdma_error_count = 2,
        .dropped_frame_count = 3,
        .usb_error_count = 4,
        .capture_state_flags = 0x55aa00f0U,
        .csi_completed_frame_count = UINT64_C(0x200000003),
        .first_prlb_sequence = UINT64_C(0x300000004),
    };
}

static void test_manifest_golden(void)
{
    hbprobe_e3_wire_manifest_t manifest = golden_manifest();
    hbprobe_e3_wire_manifest_t decoded;
    uint8_t packed[HBPROBE_E3_WIRE_MANIFEST_BYTES];

    assert(hbprobe_e3_wire_manifest_pack(&manifest, packed) ==
           HBPROBE_E3_WIRE_OK);
    assert(memcmp(packed, "E3SM", 4) == 0);
    assert(read_u32(packed + 36) == 64U);
    assert(read_u32(packed + 88) == 1000000000U);
    assert(read_u32(packed + 124) == 0xfe7829d1U);
    assert(hbprobe_e3_wire_manifest_unpack(packed, &decoded) ==
           HBPROBE_E3_WIRE_OK);
    assert(decoded.session_id == manifest.session_id);
    assert(decoded.first_prlb_sequence == manifest.first_prlb_sequence);
    assert(decoded.capture_state_flags == manifest.capture_state_flags);
    assert((decoded.capture_state_flags &
            HBPROBE_E3_WIRE_CAPTURE_RING_STATE_MASK) == 0xf0U);
    assert(((decoded.capture_state_flags &
             HBPROBE_E3_WIRE_FPGA_PIPELINE_STATUS_MASK) >>
            HBPROBE_E3_WIRE_FPGA_PIPELINE_STATUS_SHIFT) == 0U);

    packed[84] ^= 1U;
    assert(hbprobe_e3_wire_manifest_unpack(packed, &decoded) ==
           HBPROBE_E3_WIRE_ERR_CRC);
}

static void test_prlb_round_trip(void)
{
    uint8_t payload[HBPROBE_E3_WIRE_MANIFEST_BYTES +
                    HBPROBE_E3_WIRE_CSI_FRAME_BYTES];
    uint8_t packed[HBPROBE_E3_PRLB_HEADER_BYTES];
    hbprobe_e3_prlb_header_t decoded;
    for (size_t index = 0; index < sizeof(payload); index++) {
        payload[index] = (uint8_t)(index ^ (index >> 8) ^ 0xa5U);
    }
    const hbprobe_e3_prlb_header_t header = {
        .flags = HBPROBE_E3_PRLB_FLAG_SESSION_START |
                 HBPROBE_E3_PRLB_FLAG_SESSION_END |
                 HBPROBE_E3_PRLB_FLAG_HAS_MANIFEST |
                 HBPROBE_E3_PRLB_FLAG_FINAL |
                 HBPROBE_E3_PRLB_FLAG_STOP,
        .sequence = UINT64_C(0x123456789abcdef0),
        .block_index = 1,
        .payload_bytes = sizeof(payload),
        .frame_count = 1,
        .sample_rate_hz = HBPROBE_E3_WIRE_SAMPLE_RATE_HZ,
        .channel_mask = 0xff,
        .first_transport_generation = UINT64_C(0x100000002),
    };
    assert(hbprobe_e3_prlb_header_pack(&header, payload, packed) ==
           HBPROBE_E3_WIRE_OK);
    assert(read_u32(packed) == HBPROBE_E3_PRLB_MAGIC);
    assert(read_u32(packed + 12) ==
           HBPROBE_E3_PRLB_MODE_CSI_E3_WORD_STREAM);
    assert(read_u32(packed + 56) == 0x553fb39fU);
    assert(read_u32(packed + 60) == 0x1f62426eU);
    uint32_t split_crc = hbprobe_e3_wire_crc32_update(
        0U, payload, HBPROBE_E3_WIRE_MANIFEST_BYTES);
    split_crc = hbprobe_e3_wire_crc32_update(
        split_crc, payload + HBPROBE_E3_WIRE_MANIFEST_BYTES,
        HBPROBE_E3_WIRE_CSI_FRAME_BYTES);
    assert(split_crc == 0x553fb39fU);
    assert(hbprobe_e3_prlb_header_unpack(packed, payload, sizeof(payload),
                                         &decoded) == HBPROBE_E3_WIRE_OK);
    assert(decoded.sequence == header.sequence);
    assert(decoded.payload_bytes == sizeof(payload));
    assert(decoded.payload_crc32 == hbprobe_e3_wire_crc32(payload,
                                                           sizeof(payload)));

    payload[sizeof(payload) - 1U] ^= 1U;
    assert(hbprobe_e3_prlb_header_unpack(packed, payload, sizeof(payload),
                                         &decoded) == HBPROBE_E3_WIRE_ERR_CRC);
}

int main(void)
{
    test_manifest_golden();
    test_prlb_round_trip();
    puts("E3 stream wire tests passed");
    return 0;
}
