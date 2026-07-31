#include "hbprobe_e3_stream_wire.h"

#include <stdbool.h>
#include <string.h>

#define HBPROBE_E3_WIRE_MANIFEST_CRC_OFFSET 124U

static uint16_t hbprobe_e3_wire_read_u16(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t hbprobe_e3_wire_read_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static uint64_t hbprobe_e3_wire_read_u64(const uint8_t *data)
{
    return (uint64_t)hbprobe_e3_wire_read_u32(data) |
           ((uint64_t)hbprobe_e3_wire_read_u32(data + 4) << 32);
}

static void hbprobe_e3_wire_write_u16(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
}

static void hbprobe_e3_wire_write_u32(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
    data[2] = (uint8_t)(value >> 16);
    data[3] = (uint8_t)(value >> 24);
}

static void hbprobe_e3_wire_write_u64(uint8_t *data, uint64_t value)
{
    hbprobe_e3_wire_write_u32(data, (uint32_t)value);
    hbprobe_e3_wire_write_u32(data + 4, (uint32_t)(value >> 32));
}

uint32_t hbprobe_e3_wire_crc32_update(uint32_t crc, const uint8_t *data,
                                      size_t len)
{
    if (data == NULL && len != 0U) {
        return 0U;
    }
    crc = ~crc;
    for (size_t index = 0; index < len; index++) {
        crc ^= data[index];
        for (unsigned int bit = 0; bit < 8U; bit++) {
            const uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & mask);
        }
    }
    return ~crc;
}

uint32_t hbprobe_e3_wire_crc32(const uint8_t *data, size_t len)
{
    return hbprobe_e3_wire_crc32_update(0U, data, len);
}

static bool hbprobe_e3_wire_manifest_valid(
    const hbprobe_e3_wire_manifest_t *manifest)
{
    if (manifest == NULL ||
        manifest->trigger_mode > HBPROBE_E3_WIRE_TRIGGER_FALL ||
        manifest->channel_enable == 0U ||
        (manifest->channel_enable & UINT16_C(0xff00)) != 0U ||
        manifest->sample_rate_hz == 0U || manifest->lane_rate_bps == 0U ||
        manifest->ring_capacity_frames == 0U ||
        manifest->retained_frame_count > manifest->ring_capacity_frames ||
        (manifest->manifest_flags &
         ~HBPROBE_E3_WIRE_MANIFEST_KNOWN_FLAGS) != 0U) {
        return false;
    }
    if (manifest->trigger_mode != HBPROBE_E3_WIRE_TRIGGER_OFF &&
        (manifest->trigger_mask == 0U ||
         (manifest->trigger_mask & ~manifest->channel_enable) != 0U)) {
        return false;
    }
    return true;
}

int hbprobe_e3_wire_manifest_pack(
    const hbprobe_e3_wire_manifest_t *manifest,
    uint8_t out[HBPROBE_E3_WIRE_MANIFEST_BYTES])
{
    if (out == NULL) {
        return HBPROBE_E3_WIRE_ERR_ARGUMENT;
    }
    if (!hbprobe_e3_wire_manifest_valid(manifest)) {
        return HBPROBE_E3_WIRE_ERR_MANIFEST;
    }

    memset(out, 0, HBPROBE_E3_WIRE_MANIFEST_BYTES);
    memcpy(out, "E3SM", 4);
    hbprobe_e3_wire_write_u16(out + 4, HBPROBE_E3_WIRE_MANIFEST_VERSION);
    hbprobe_e3_wire_write_u16(out + 6, HBPROBE_E3_WIRE_MANIFEST_BYTES);
    hbprobe_e3_wire_write_u64(out + 8, manifest->session_id);
    out[16] = manifest->trigger_mode;
    out[17] = HBPROBE_E3_WIRE_CHANNEL_COUNT;
    hbprobe_e3_wire_write_u16(out + 18, manifest->manifest_flags);
    hbprobe_e3_wire_write_u16(out + 20, manifest->trigger_mask);
    hbprobe_e3_wire_write_u16(out + 22, manifest->trigger_value);
    hbprobe_e3_wire_write_u16(out + 24, manifest->channel_enable);
    hbprobe_e3_wire_write_u32(out + 28, manifest->sample_rate_hz);
    hbprobe_e3_wire_write_u16(out + 32, HBPROBE_E3_WIRE_SAMPLES_PER_BLOCK);
    hbprobe_e3_wire_write_u16(out + 34, HBPROBE_E3_WIRE_CSI_FRAME_BYTES);
    hbprobe_e3_wire_write_u32(out + 36, manifest->ring_capacity_frames);
    hbprobe_e3_wire_write_u32(out + 40, manifest->pre_trigger_frames);
    hbprobe_e3_wire_write_u32(out + 44, manifest->prefill_frames);
    hbprobe_e3_wire_write_u32(out + 48, manifest->post_trigger_frames);
    hbprobe_e3_wire_write_u32(out + 52, manifest->stop_guard_frames);
    hbprobe_e3_wire_write_u32(out + 56, manifest->retained_frame_count);
    hbprobe_e3_wire_write_u32(out + 60, manifest->capture_state_flags);
    hbprobe_e3_wire_write_u64(out + 64,
                              manifest->retained_first_generation);
    hbprobe_e3_wire_write_u64(out + 72,
                              manifest->irq_completed_generation);
    hbprobe_e3_wire_write_u64(out + 80,
                              manifest->stop_generation_exclusive);
    hbprobe_e3_wire_write_u32(out + 88, manifest->lane_rate_bps);
    hbprobe_e3_wire_write_u32(out + 92, manifest->csi_error_count);
    hbprobe_e3_wire_write_u32(out + 96, manifest->vdma_error_count);
    hbprobe_e3_wire_write_u32(out + 100, manifest->dropped_frame_count);
    hbprobe_e3_wire_write_u32(out + 104, manifest->usb_error_count);
    hbprobe_e3_wire_write_u64(out + 108,
                              manifest->csi_completed_frame_count);
    hbprobe_e3_wire_write_u64(out + 116,
                              manifest->first_prlb_sequence);
    hbprobe_e3_wire_write_u32(
        out + HBPROBE_E3_WIRE_MANIFEST_CRC_OFFSET,
        hbprobe_e3_wire_crc32(out, HBPROBE_E3_WIRE_MANIFEST_CRC_OFFSET));
    return HBPROBE_E3_WIRE_OK;
}

int hbprobe_e3_wire_manifest_unpack(
    const uint8_t data[HBPROBE_E3_WIRE_MANIFEST_BYTES],
    hbprobe_e3_wire_manifest_t *manifest)
{
    if (data == NULL || manifest == NULL) {
        return HBPROBE_E3_WIRE_ERR_ARGUMENT;
    }
    if (hbprobe_e3_wire_read_u32(data) != HBPROBE_E3_WIRE_MANIFEST_MAGIC ||
        hbprobe_e3_wire_read_u16(data + 4) !=
            HBPROBE_E3_WIRE_MANIFEST_VERSION ||
        hbprobe_e3_wire_read_u16(data + 6) !=
            HBPROBE_E3_WIRE_MANIFEST_BYTES ||
        data[17] != HBPROBE_E3_WIRE_CHANNEL_COUNT ||
        hbprobe_e3_wire_read_u16(data + 26) != 0U ||
        hbprobe_e3_wire_read_u16(data + 32) !=
            HBPROBE_E3_WIRE_SAMPLES_PER_BLOCK ||
        hbprobe_e3_wire_read_u16(data + 34) !=
            HBPROBE_E3_WIRE_CSI_FRAME_BYTES) {
        return HBPROBE_E3_WIRE_ERR_MANIFEST;
    }
    const uint32_t expected_crc = hbprobe_e3_wire_crc32(
        data, HBPROBE_E3_WIRE_MANIFEST_CRC_OFFSET);
    if (hbprobe_e3_wire_read_u32(
            data + HBPROBE_E3_WIRE_MANIFEST_CRC_OFFSET) != expected_crc) {
        return HBPROBE_E3_WIRE_ERR_CRC;
    }

    hbprobe_e3_wire_manifest_t decoded = {0};
    decoded.session_id = hbprobe_e3_wire_read_u64(data + 8);
    decoded.trigger_mode = data[16];
    decoded.manifest_flags = hbprobe_e3_wire_read_u16(data + 18);
    decoded.trigger_mask = hbprobe_e3_wire_read_u16(data + 20);
    decoded.trigger_value = hbprobe_e3_wire_read_u16(data + 22);
    decoded.channel_enable = hbprobe_e3_wire_read_u16(data + 24);
    decoded.sample_rate_hz = hbprobe_e3_wire_read_u32(data + 28);
    decoded.ring_capacity_frames = hbprobe_e3_wire_read_u32(data + 36);
    decoded.pre_trigger_frames = hbprobe_e3_wire_read_u32(data + 40);
    decoded.prefill_frames = hbprobe_e3_wire_read_u32(data + 44);
    decoded.post_trigger_frames = hbprobe_e3_wire_read_u32(data + 48);
    decoded.stop_guard_frames = hbprobe_e3_wire_read_u32(data + 52);
    decoded.retained_frame_count = hbprobe_e3_wire_read_u32(data + 56);
    decoded.capture_state_flags = hbprobe_e3_wire_read_u32(data + 60);
    decoded.retained_first_generation = hbprobe_e3_wire_read_u64(data + 64);
    decoded.irq_completed_generation = hbprobe_e3_wire_read_u64(data + 72);
    decoded.stop_generation_exclusive = hbprobe_e3_wire_read_u64(data + 80);
    decoded.lane_rate_bps = hbprobe_e3_wire_read_u32(data + 88);
    decoded.csi_error_count = hbprobe_e3_wire_read_u32(data + 92);
    decoded.vdma_error_count = hbprobe_e3_wire_read_u32(data + 96);
    decoded.dropped_frame_count = hbprobe_e3_wire_read_u32(data + 100);
    decoded.usb_error_count = hbprobe_e3_wire_read_u32(data + 104);
    decoded.csi_completed_frame_count = hbprobe_e3_wire_read_u64(data + 108);
    decoded.first_prlb_sequence = hbprobe_e3_wire_read_u64(data + 116);
    if (!hbprobe_e3_wire_manifest_valid(&decoded)) {
        return HBPROBE_E3_WIRE_ERR_MANIFEST;
    }
    *manifest = decoded;
    return HBPROBE_E3_WIRE_OK;
}

static bool hbprobe_e3_prlb_header_valid(
    const hbprobe_e3_prlb_header_t *header)
{
    if (header == NULL || header->frame_count == 0U ||
        header->frame_count > 4U || header->sample_rate_hz == 0U ||
        header->channel_mask == 0U ||
        (header->channel_mask & ~UINT32_C(0xff)) != 0U ||
        (header->flags & ~HBPROBE_E3_PRLB_KNOWN_FLAGS) != 0U) {
        return false;
    }
    const uint32_t prefix =
        (header->flags & HBPROBE_E3_PRLB_FLAG_HAS_MANIFEST) != 0U ?
            HBPROBE_E3_WIRE_MANIFEST_BYTES : 0U;
    const uint32_t expected = prefix +
        header->frame_count * HBPROBE_E3_WIRE_CSI_FRAME_BYTES;
    return header->payload_bytes == expected &&
           expected <= HBPROBE_E3_PRLB_PAYLOAD_CAPACITY;
}

int hbprobe_e3_prlb_header_pack(
    const hbprobe_e3_prlb_header_t *header,
    const uint8_t *payload,
    uint8_t out[HBPROBE_E3_PRLB_HEADER_BYTES])
{
    if (header == NULL || out == NULL || payload == NULL) {
        return HBPROBE_E3_WIRE_ERR_ARGUMENT;
    }
    return hbprobe_e3_prlb_header_pack_crc(
        header, hbprobe_e3_wire_crc32(payload, header->payload_bytes), out);
}

int hbprobe_e3_prlb_header_pack_crc(
    const hbprobe_e3_prlb_header_t *header,
    uint32_t payload_crc32,
    uint8_t out[HBPROBE_E3_PRLB_HEADER_BYTES])
{
    if (out == NULL) {
        return HBPROBE_E3_WIRE_ERR_ARGUMENT;
    }
    if (!hbprobe_e3_prlb_header_valid(header)) {
        return HBPROBE_E3_WIRE_ERR_PRLB;
    }

    memset(out, 0, HBPROBE_E3_PRLB_HEADER_BYTES);
    hbprobe_e3_wire_write_u32(out + 0, HBPROBE_E3_PRLB_MAGIC);
    hbprobe_e3_wire_write_u16(out + 4, HBPROBE_E3_PRLB_VERSION);
    hbprobe_e3_wire_write_u16(out + 6, HBPROBE_E3_PRLB_HEADER_BYTES);
    hbprobe_e3_wire_write_u32(out + 8, header->flags);
    hbprobe_e3_wire_write_u32(out + 12,
                              HBPROBE_E3_PRLB_MODE_CSI_E3_WORD_STREAM);
    hbprobe_e3_wire_write_u64(out + 16, header->sequence);
    hbprobe_e3_wire_write_u32(out + 24, header->block_index);
    hbprobe_e3_wire_write_u32(out + 28, HBPROBE_E3_PRLB_BLOCK_BYTES);
    hbprobe_e3_wire_write_u32(out + 32, header->payload_bytes);
    hbprobe_e3_wire_write_u32(out + 36, header->frame_count);
    hbprobe_e3_wire_write_u32(out + 40, header->sample_rate_hz);
    hbprobe_e3_wire_write_u32(out + 44, header->channel_mask);
    hbprobe_e3_wire_write_u64(out + 48,
                              header->first_transport_generation);
    hbprobe_e3_wire_write_u32(out + 56, payload_crc32);
    hbprobe_e3_wire_write_u32(out + 60, hbprobe_e3_wire_crc32(out, 60));
    return HBPROBE_E3_WIRE_OK;
}

int hbprobe_e3_prlb_header_unpack(
    const uint8_t data[HBPROBE_E3_PRLB_HEADER_BYTES],
    const uint8_t *payload,
    size_t payload_bytes,
    hbprobe_e3_prlb_header_t *header)
{
    if (data == NULL || payload == NULL || header == NULL) {
        return HBPROBE_E3_WIRE_ERR_ARGUMENT;
    }
    if (hbprobe_e3_wire_read_u32(data + 0) != HBPROBE_E3_PRLB_MAGIC ||
        hbprobe_e3_wire_read_u16(data + 4) != HBPROBE_E3_PRLB_VERSION ||
        hbprobe_e3_wire_read_u16(data + 6) != HBPROBE_E3_PRLB_HEADER_BYTES ||
        hbprobe_e3_wire_read_u32(data + 12) !=
            HBPROBE_E3_PRLB_MODE_CSI_E3_WORD_STREAM ||
        hbprobe_e3_wire_read_u32(data + 28) != HBPROBE_E3_PRLB_BLOCK_BYTES ||
        hbprobe_e3_wire_read_u32(data + 32) != payload_bytes ||
        hbprobe_e3_wire_read_u32(data + 60) !=
            hbprobe_e3_wire_crc32(data, 60) ||
        hbprobe_e3_wire_read_u32(data + 56) !=
            hbprobe_e3_wire_crc32(payload, payload_bytes)) {
        return HBPROBE_E3_WIRE_ERR_CRC;
    }

    hbprobe_e3_prlb_header_t decoded = {
        .flags = hbprobe_e3_wire_read_u32(data + 8),
        .sequence = hbprobe_e3_wire_read_u64(data + 16),
        .block_index = hbprobe_e3_wire_read_u32(data + 24),
        .payload_bytes = hbprobe_e3_wire_read_u32(data + 32),
        .frame_count = hbprobe_e3_wire_read_u32(data + 36),
        .sample_rate_hz = hbprobe_e3_wire_read_u32(data + 40),
        .channel_mask = hbprobe_e3_wire_read_u32(data + 44),
        .first_transport_generation = hbprobe_e3_wire_read_u64(data + 48),
        .payload_crc32 = hbprobe_e3_wire_read_u32(data + 56),
        .header_crc32 = hbprobe_e3_wire_read_u32(data + 60),
    };
    if (!hbprobe_e3_prlb_header_valid(&decoded)) {
        return HBPROBE_E3_WIRE_ERR_PRLB;
    }
    *header = decoded;
    return HBPROBE_E3_WIRE_OK;
}
