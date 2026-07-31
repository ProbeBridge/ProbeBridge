#pragma once

#include <stdbool.h>
#include <stdint.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#define HBPROBE_CAPTURE_RING_ISR IRAM_ATTR
#else
#define HBPROBE_CAPTURE_RING_ISR
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HBPROBE_CAPTURE_RING_DEST_HISTORY = 0,
    HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL = 1,
} hbprobe_capture_ring_destination_t;

enum {
    HBPROBE_CAPTURE_RING_STATE_CAPACITY_SHORTFALL = 1U << 0,
    HBPROBE_CAPTURE_RING_STATE_EARLY_TRIGGER = 1U << 1,
    HBPROBE_CAPTURE_RING_STATE_MULTIPLE_IRQ = 1U << 2,
    HBPROBE_CAPTURE_RING_STATE_STOP_RACE = 1U << 3,
    HBPROBE_CAPTURE_RING_STATE_HISTORY_GAP = 1U << 4,
    HBPROBE_CAPTURE_RING_STATE_BAD_COMPLETION = 1U << 5,
    HBPROBE_CAPTURE_RING_STATE_INVALID_FRAME = 1U << 6,
    HBPROBE_CAPTURE_RING_STATE_GENERATION_OVERFLOW = 1U << 7,
};

enum {
    HBPROBE_CAPTURE_RING_EXPORT_MISSING_PRE = 1U << 0,
    HBPROBE_CAPTURE_RING_EXPORT_INCOMPLETE_POST = 1U << 1,
    HBPROBE_CAPTURE_RING_EXPORT_HISTORY_OVERFLOW = 1U << 2,
    HBPROBE_CAPTURE_RING_EXPORT_DATA_INVALID = 1U << 3,
};

typedef struct {
    uint32_t slot_count;
    uint32_t pre_trigger_frames;
    uint32_t prefill_frames;
    uint32_t post_trigger_frames;
    uint32_t stop_guard_frames;
    uint32_t safety_slots;
} hbprobe_capture_ring_config_t;

typedef struct {
    uint64_t generation;
    uint32_t slot_index;
    hbprobe_capture_ring_destination_t destination;
    bool valid;
} hbprobe_capture_ring_request_t;

typedef struct {
    uint64_t first_generation;
    uint64_t end_generation;
    uint64_t irq_anchor_generation;
    uint64_t stop_target_generation;
    uint32_t frame_count;
    uint32_t first_slot;
    uint32_t first_span_frames;
    uint32_t second_span_frames;
    uint32_t flags;
    bool trigger_seen;
    bool stop_target_reached;
} hbprobe_capture_ring_export_t;

typedef struct {
    uint64_t first_generation;
    uint32_t first_slot;
    uint32_t frame_count;
} hbprobe_capture_ring_export_chunk_t;

typedef struct {
    hbprobe_capture_ring_config_t config;
    uint32_t next_submit_slot;
    uint32_t next_complete_slot;
    uint64_t next_submit_generation;
    uint64_t next_complete_generation;
    uint64_t history_submit_end_generation;
    uint64_t history_end_generation;
    uint64_t irq_anchor_generation;
    uint64_t stop_target_generation;
    uint64_t first_sacrificial_generation;
    uint64_t sacrificial_completed_frames;
    uint64_t invalid_completed_frames;
    uint64_t stop_race_history_frames;
    uint32_t irq_count;
    uint32_t state_flags;
    bool trigger_seen;
    bool stop_target_reached;
} hbprobe_capture_ring_t;

/*
 * The caller owns synchronization. ISR users should hold the same spinlock
 * around request, IRQ, and completion calls. None of these functions allocates
 * memory, scans slots, or touches payload bytes.
 */
bool hbprobe_capture_ring_init(hbprobe_capture_ring_t *ring,
                               const hbprobe_capture_ring_config_t *config);

bool hbprobe_capture_ring_ready_to_arm(const hbprobe_capture_ring_t *ring);

hbprobe_capture_ring_request_t hbprobe_capture_ring_request_buffer(
    hbprobe_capture_ring_t *ring);

/*
 * Latch the first GPIO trigger edge. irq_anchor_generation is the exclusive
 * generation boundary of frames completed before the ISR observed the edge.
 * Later edges are counted but never move the anchor or stop target.
 */
bool hbprobe_capture_ring_on_trigger_irq(hbprobe_capture_ring_t *ring);

/*
 * Complete the oldest submitted frame. For a contiguous history allocation,
 * the CSI adapter can derive slot_index in O(1):
 *   (trans->buffer - history_base) / frame_bytes
 * A pointer equal to the dedicated drop buffer maps to SACRIFICIAL.
 */
bool hbprobe_capture_ring_complete_frame(hbprobe_capture_ring_t *ring,
                                         hbprobe_capture_ring_destination_t destination,
                                         uint32_t slot_index,
                                         bool frame_valid);

bool hbprobe_capture_ring_get_export(const hbprobe_capture_ring_t *ring,
                                     hbprobe_capture_ring_export_t *out);

/*
 * Return one physically contiguous part of an export. max_frames can be four
 * for the 64960-byte PRLB payload; calls at a ring wrap or export tail simply
 * return a smaller group. frame_offset is relative to export.first_generation.
 */
bool hbprobe_capture_ring_get_export_chunk(
    const hbprobe_capture_ring_t *ring,
    const hbprobe_capture_ring_export_t *export_range,
    uint32_t frame_offset,
    uint32_t max_frames,
    hbprobe_capture_ring_export_chunk_t *out);

#ifdef __cplusplus
}
#endif
