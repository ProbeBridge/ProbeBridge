#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HBPROBE_CSI_CAPTURE_CONFIG_MAGIC 0x43495343U
#define HBPROBE_CSI_CAPTURE_STATUS_MAGIC 0x53495343U
#define HBPROBE_CSI_CAPTURE_MANIFEST_MAGIC 0x4d495343U
#define HBPROBE_CSI_CAPTURE_ABI_VERSION 1U
#define HBPROBE_CSI_CAPTURE_FRAME_BYTES 15360U
#define HBPROBE_CSI_CAPTURE_H_RES 1920U
#define HBPROBE_CSI_CAPTURE_V_RES 8U
#define HBPROBE_CSI_CAPTURE_MAX_CHANNELS 8U
#define HBPROBE_CSI_CAPTURE_IMPLEMENTED_CHANNEL_MASK 0xffU

typedef enum {
    HBPROBE_CSI_CAPTURE_STATE_IDLE = 0,
    HBPROBE_CSI_CAPTURE_STATE_STARTING = 1,
    HBPROBE_CSI_CAPTURE_STATE_PREFILL = 2,
    HBPROBE_CSI_CAPTURE_STATE_ARMED = 3,
    HBPROBE_CSI_CAPTURE_STATE_TRIGGERED = 4,
    HBPROBE_CSI_CAPTURE_STATE_STOPPING = 5,
    HBPROBE_CSI_CAPTURE_STATE_FROZEN = 6,
    HBPROBE_CSI_CAPTURE_STATE_ERROR = 7,
} hbprobe_csi_capture_state_t;

typedef enum {
    HBPROBE_CSI_CAPTURE_TRIGGER_LEVEL = 0,
    HBPROBE_CSI_CAPTURE_TRIGGER_RISING = 1,
    HBPROBE_CSI_CAPTURE_TRIGGER_FALLING = 2,
} hbprobe_csi_capture_trigger_mode_t;

enum {
    HBPROBE_CSI_CAPTURE_CFG_BAD_HEADER = 1U << 0,
    HBPROBE_CSI_CAPTURE_CFG_BAD_GEOMETRY = 1U << 1,
    HBPROBE_CSI_CAPTURE_CFG_BAD_CSI = 1U << 2,
    HBPROBE_CSI_CAPTURE_CFG_BAD_BOOLEAN = 1U << 3,
    HBPROBE_CSI_CAPTURE_CFG_BAD_CHANNEL_ENABLE = 1U << 4,
    HBPROBE_CSI_CAPTURE_CFG_BAD_TRIGGER_MODE = 1U << 5,
    HBPROBE_CSI_CAPTURE_CFG_BAD_TRIGGER_MASK = 1U << 6,
    HBPROBE_CSI_CAPTURE_CFG_BAD_PREFILL = 1U << 7,
    HBPROBE_CSI_CAPTURE_CFG_BAD_CAPACITY = 1U << 8,
};

enum {
    HBPROBE_CSI_CAPTURE_RUNTIME_STOP_REQUESTED = 1U << 0,
    HBPROBE_CSI_CAPTURE_RUNTIME_GPIO_IRQ_SEEN = 1U << 1,
    HBPROBE_CSI_CAPTURE_RUNTIME_CACHE_SYNC_FAILED = 1U << 2,
    HBPROBE_CSI_CAPTURE_RUNTIME_SPI_STATUS_MISMATCH = 1U << 3,
    HBPROBE_CSI_CAPTURE_RUNTIME_CSI_ERROR_INDICATION = 1U << 4,
    HBPROBE_CSI_CAPTURE_RUNTIME_FPGA_PIPELINE_ERROR = 1U << 5,
};

enum {
    HBPROBE_CSI_CAPTURE_FPGA_CAPTURE_CAPACITY_STOP = 1U << 0,
    HBPROBE_CSI_CAPTURE_FPGA_CAPTURE_ERROR = 1U << 1,
    HBPROBE_CSI_CAPTURE_FPGA_BACKEND_CAPACITY_STOP = 1U << 2,
    HBPROBE_CSI_CAPTURE_FPGA_BACKEND_ERROR = 1U << 3,
    HBPROBE_CSI_CAPTURE_FPGA_INTEGRATION_ERROR = 1U << 4,
    HBPROBE_CSI_CAPTURE_FPGA_FRAME_FIFO_OVERFLOW = 1U << 5,
    HBPROBE_CSI_CAPTURE_FPGA_FRAME_FIFO_UNDERFLOW = 1U << 6,
    HBPROBE_CSI_CAPTURE_FPGA_CSI_ERROR = 1U << 7,
};

/*
 * ring_state_flags keeps capture-ring state in bits [7:0]. Bits [15:8]
 * carry the raw FPGA register 0x20 value without changing the fixed ABI.
 */
#define HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_SHIFT 8U
#define HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_MASK \
    (UINT32_C(0xff) << HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_SHIFT)

static inline uint8_t hbprobe_csi_capture_fpga_pipeline_status(
    uint32_t state_flags)
{
    return (uint8_t)(
        (state_flags & HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_MASK) >>
        HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_SHIFT);
}

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t slot_count;
    uint32_t pre_trigger_frames;
    uint32_t prefill_frames;
    uint32_t post_trigger_frames;
    uint32_t stop_guard_frames;
    uint32_t safety_slots;
    uint32_t lane_bit_rate_mbps;
    uint32_t h_res;
    uint32_t v_res;
    uint32_t data_lane_num;
    uint32_t phy_clk_25m;
    uint32_t hsfreq_override_valid;
    uint32_t hsfreq_override;
    uint32_t input_source_synthetic;
    uint32_t channel_enable;
    uint32_t trigger_mode;
    uint32_t trigger_mask;
    uint32_t trigger_value;
    uint32_t trigger_timeout_ms;
} hbprobe_csi_capture_config_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t state;
    int32_t last_error;
    uint32_t config_errors;
    uint32_t ring_state_flags;
    uint32_t runtime_flags;
    uint64_t session_id;
    uint64_t history_alloc_bytes;
    uint64_t next_submit_generation;
    uint64_t next_complete_generation;
    uint64_t history_end_generation;
    uint64_t irq_anchor_generation;
    uint64_t stop_target_generation;
    uint64_t sacrificial_completed_frames;
    uint64_t invalid_completed_frames;
    uint64_t stop_race_history_frames;
    uint32_t frame_bytes;
    uint32_t slot_count;
    uint32_t prefill_ready;
    uint32_t trigger_seen;
    uint32_t stop_target_reached;
    uint32_t irq_count;
    uint32_t new_trans_count;
    uint32_t trans_done_count;
    uint32_t last_received_size;
    uint32_t cache_sync_error_count;
    uint32_t spi_error_count;
    uint32_t vdma_error_count;
    uint32_t export_flags;
    uint32_t export_frame_count;
    uint32_t export_first_slot;
    uint32_t export_first_span_frames;
    uint32_t export_second_span_frames;
    uint32_t gpio_irq_level;
    uint32_t csi_host_int_st_main;
    uint32_t csi_host_int_st_phy_fatal;
    uint32_t csi_host_int_st_pkt_fatal;
    uint32_t csi_host_int_st_phy;
    uint32_t csi_host_int_st_bndry_frame_fatal;
    uint32_t csi_host_int_st_seq_frame_fatal;
    uint32_t csi_host_int_st_crc_frame_fatal;
    uint32_t csi_host_int_st_pld_crc_fatal;
    uint32_t csi_host_int_st_data_id;
    uint32_t csi_host_int_st_ecc_corrected;
    uint32_t csi_bridge_int_raw;
    uint32_t csi_error_indication_count;
} hbprobe_csi_capture_status_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t state;
    uint64_t session_id;
    uint64_t first_generation;
    uint64_t end_generation;
    uint64_t irq_anchor_generation;
    uint64_t stop_target_generation;
    uint64_t submitted_frames;
    uint64_t completed_frames;
    uint32_t frame_bytes;
    uint32_t slot_count;
    uint32_t frame_count;
    uint32_t first_slot;
    uint32_t first_span_frames;
    uint32_t second_span_frames;
    uint32_t flags;
    uint32_t ring_state_flags;
    int32_t last_error;
    uint32_t lane_bit_rate_mbps;
    uint32_t h_res;
    uint32_t v_res;
    uint32_t data_lane_num;
    uint32_t channel_enable;
    uint32_t input_source_synthetic;
    uint32_t trigger_mode;
    uint32_t trigger_mask;
    uint32_t trigger_value;
    uint32_t pre_trigger_frames;
    uint32_t prefill_frames;
    uint32_t post_trigger_frames;
    uint32_t stop_guard_frames;
    uint32_t safety_slots;
    uint32_t trigger_seen;
    uint32_t runtime_flags;
} hbprobe_csi_capture_manifest_t;

typedef struct {
    uint64_t first_generation;
    uint32_t frame_offset;
    uint32_t first_slot;
    uint32_t frame_count;
    uint32_t byte_count;
} hbprobe_csi_capture_chunk_t;

static inline uint32_t hbprobe_csi_capture_validate_config(
    const hbprobe_csi_capture_config_t *config)
{
    if (config == NULL) {
        return HBPROBE_CSI_CAPTURE_CFG_BAD_HEADER;
    }

    uint32_t errors = 0;
    if (config->magic != HBPROBE_CSI_CAPTURE_CONFIG_MAGIC ||
        config->version != HBPROBE_CSI_CAPTURE_ABI_VERSION ||
        config->size != sizeof(*config)) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_HEADER;
    }
    if (config->h_res != HBPROBE_CSI_CAPTURE_H_RES ||
        config->v_res != HBPROBE_CSI_CAPTURE_V_RES ||
        (uint64_t)config->h_res * config->v_res != HBPROBE_CSI_CAPTURE_FRAME_BYTES) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_GEOMETRY;
    }
    if (config->lane_bit_rate_mbps < 80U || config->lane_bit_rate_mbps > 1500U ||
        (config->data_lane_num != 1U && config->data_lane_num != 2U) ||
        config->hsfreq_override > 0x3fU) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_CSI;
    }
    if (config->phy_clk_25m > 1U || config->hsfreq_override_valid > 1U ||
        config->input_source_synthetic > 1U) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_BOOLEAN;
    }
    if (config->channel_enable == 0U ||
        (config->channel_enable &
         ~HBPROBE_CSI_CAPTURE_IMPLEMENTED_CHANNEL_MASK) != 0U) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_CHANNEL_ENABLE;
    }
    if (config->trigger_mode > HBPROBE_CSI_CAPTURE_TRIGGER_FALLING) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_TRIGGER_MODE;
    }
    if (config->trigger_mask == 0U ||
        (config->trigger_mask & ~UINT32_C(0xff)) != 0U ||
        (config->trigger_mask &
         ~HBPROBE_CSI_CAPTURE_IMPLEMENTED_CHANNEL_MASK) != 0U ||
        (config->trigger_mask & ~config->channel_enable) != 0U ||
        (config->trigger_value & ~UINT32_C(0xff)) != 0U) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_TRIGGER_MASK;
    }
    if (config->prefill_frames < config->pre_trigger_frames) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_PREFILL;
    }
    const uint64_t required_slots = (uint64_t)config->pre_trigger_frames +
                                    config->post_trigger_frames +
                                    config->stop_guard_frames +
                                    config->safety_slots;
    if (config->slot_count == 0U || config->safety_slots < 2U ||
        required_slots > config->slot_count) {
        errors |= HBPROBE_CSI_CAPTURE_CFG_BAD_CAPACITY;
    }
    return errors;
}

#if defined(__cplusplus)
static_assert(sizeof(hbprobe_csi_capture_config_t) == 88, "capture config ABI changed");
static_assert(sizeof(hbprobe_csi_capture_status_t) == 232, "capture status ABI changed");
static_assert(sizeof(hbprobe_csi_capture_manifest_t) == 176, "capture manifest ABI changed");
static_assert(sizeof(hbprobe_csi_capture_chunk_t) == 24, "capture chunk ABI changed");
#else
_Static_assert(sizeof(hbprobe_csi_capture_config_t) == 88, "capture config ABI changed");
_Static_assert(sizeof(hbprobe_csi_capture_status_t) == 232, "capture status ABI changed");
_Static_assert(sizeof(hbprobe_csi_capture_manifest_t) == 176, "capture manifest ABI changed");
_Static_assert(sizeof(hbprobe_csi_capture_chunk_t) == 24, "capture chunk ABI changed");
_Static_assert(offsetof(hbprobe_csi_capture_config_t, trigger_timeout_ms) == 84,
               "capture config field layout changed");
_Static_assert(offsetof(hbprobe_csi_capture_status_t, session_id) == 32,
               "capture status counter layout changed");
_Static_assert(offsetof(hbprobe_csi_capture_status_t, frame_bytes) == 112,
               "capture status tail layout changed");
_Static_assert(offsetof(hbprobe_csi_capture_status_t, csi_host_int_st_main) == 184,
               "capture CSI diagnostic layout changed");
_Static_assert(offsetof(hbprobe_csi_capture_manifest_t, session_id) == 16,
               "capture manifest counter layout changed");
_Static_assert(offsetof(hbprobe_csi_capture_manifest_t, frame_bytes) == 72,
               "capture manifest tail layout changed");
#endif

#ifdef __cplusplus
}
#endif
