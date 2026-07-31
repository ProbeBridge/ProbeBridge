#include "hbprobe_capture_ring.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

static HBPROBE_CAPTURE_RING_ISR uint64_t hbprobe_capture_ring_add_saturating(
    uint64_t value, uint64_t add, bool *overflow)
{
    if (UINT64_MAX - value < add) {
        *overflow = true;
        return UINT64_MAX;
    }
    return value + add;
}

static HBPROBE_CAPTURE_RING_ISR uint64_t hbprobe_capture_ring_retained_begin(
    const hbprobe_capture_ring_t *ring)
{
    if (ring->history_submit_end_generation > ring->config.slot_count) {
        return ring->history_submit_end_generation - ring->config.slot_count;
    }
    return 0;
}

bool hbprobe_capture_ring_init(hbprobe_capture_ring_t *ring,
                               const hbprobe_capture_ring_config_t *config)
{
    if (ring == NULL || config == NULL || config->slot_count == 0U) {
        return false;
    }

    memset(ring, 0, sizeof(*ring));
    ring->config = *config;
    ring->first_sacrificial_generation = UINT64_MAX;

    const uint64_t required_slots = (uint64_t)config->pre_trigger_frames +
                                    config->post_trigger_frames +
                                    config->stop_guard_frames +
                                    config->safety_slots;
    if (required_slots > config->slot_count) {
        ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_CAPACITY_SHORTFALL;
    }
    return true;
}

HBPROBE_CAPTURE_RING_ISR bool hbprobe_capture_ring_ready_to_arm(
    const hbprobe_capture_ring_t *ring)
{
    if (ring == NULL || ring->trigger_seen ||
        (ring->state_flags & (HBPROBE_CAPTURE_RING_STATE_CAPACITY_SHORTFALL |
                              HBPROBE_CAPTURE_RING_STATE_HISTORY_GAP |
                              HBPROBE_CAPTURE_RING_STATE_INVALID_FRAME)) != 0U) {
        return false;
    }

    const uint64_t retained_begin = hbprobe_capture_ring_retained_begin(ring);
    const uint64_t retained_frames =
        ring->history_end_generation > retained_begin ?
            ring->history_end_generation - retained_begin : 0U;
    return ring->history_end_generation >= ring->config.prefill_frames &&
           retained_frames >= ring->config.pre_trigger_frames;
}

HBPROBE_CAPTURE_RING_ISR hbprobe_capture_ring_request_t
hbprobe_capture_ring_request_buffer(
    hbprobe_capture_ring_t *ring)
{
    hbprobe_capture_ring_request_t request;
    request.generation = 0;
    request.slot_index = 0;
    request.destination = HBPROBE_CAPTURE_RING_DEST_HISTORY;
    request.valid = false;
    if (ring == NULL || ring->next_submit_generation == UINT64_MAX) {
        if (ring != NULL) {
            ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_GENERATION_OVERFLOW;
        }
        return request;
    }

    request.valid = true;
    request.generation = ring->next_submit_generation;
    if (ring->trigger_seen && request.generation >= ring->stop_target_generation) {
        request.destination = HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL;
        request.slot_index = UINT32_MAX;
        if (ring->first_sacrificial_generation == UINT64_MAX) {
            ring->first_sacrificial_generation = request.generation;
        }
    } else {
        request.destination = HBPROBE_CAPTURE_RING_DEST_HISTORY;
        request.slot_index = ring->next_submit_slot;
        ring->history_submit_end_generation = request.generation + 1U;
    }
    ring->next_submit_generation++;
    ring->next_submit_slot++;
    if (ring->next_submit_slot == ring->config.slot_count) {
        ring->next_submit_slot = 0;
    }
    return request;
}

HBPROBE_CAPTURE_RING_ISR bool hbprobe_capture_ring_on_trigger_irq(
    hbprobe_capture_ring_t *ring)
{
    if (ring == NULL) {
        return false;
    }
    if (ring->irq_count != UINT32_MAX) {
        ring->irq_count++;
    }
    if (ring->trigger_seen) {
        ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_MULTIPLE_IRQ;
        return false;
    }

    const bool prefill_ready = hbprobe_capture_ring_ready_to_arm(ring);
    ring->trigger_seen = true;
    ring->irq_anchor_generation = ring->next_complete_generation;
    bool overflow = false;
    uint64_t stop_after = (uint64_t)ring->config.post_trigger_frames +
                          ring->config.stop_guard_frames;
    ring->stop_target_generation = hbprobe_capture_ring_add_saturating(
        ring->irq_anchor_generation, stop_after, &overflow);
    if (overflow) {
        ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_GENERATION_OVERFLOW;
    }
    if (!prefill_ready) {
        ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_EARLY_TRIGGER;
    }
    if (ring->next_submit_generation > ring->stop_target_generation) {
        ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_STOP_RACE;
    }
    ring->stop_target_reached =
        ring->next_complete_generation >= ring->stop_target_generation;
    return true;
}

HBPROBE_CAPTURE_RING_ISR bool hbprobe_capture_ring_complete_frame(
    hbprobe_capture_ring_t *ring,
    hbprobe_capture_ring_destination_t destination,
    uint32_t slot_index,
    bool frame_valid)
{
    if (ring == NULL || ring->next_complete_generation >= ring->next_submit_generation ||
        ring->next_complete_generation == UINT64_MAX) {
        if (ring != NULL) {
            ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_BAD_COMPLETION;
        }
        return false;
    }

    const uint64_t generation = ring->next_complete_generation;
    if (destination == HBPROBE_CAPTURE_RING_DEST_HISTORY) {
        const uint32_t expected_slot = ring->next_complete_slot;
        if (slot_index != expected_slot) {
            ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_BAD_COMPLETION;
            return false;
        }
        if (ring->trigger_seen && generation >= ring->stop_target_generation) {
            ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_STOP_RACE;
            if (ring->stop_race_history_frames != UINT64_MAX) {
                ring->stop_race_history_frames++;
            }
        }
        ring->history_end_generation = generation + 1U;
    } else if (destination == HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL) {
        if (!ring->trigger_seen || generation < ring->stop_target_generation) {
            ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_HISTORY_GAP;
        }
        if (ring->sacrificial_completed_frames != UINT64_MAX) {
            ring->sacrificial_completed_frames++;
        }
    } else {
        ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_BAD_COMPLETION;
        return false;
    }

    if (!frame_valid) {
        ring->state_flags |= HBPROBE_CAPTURE_RING_STATE_INVALID_FRAME;
        if (ring->invalid_completed_frames != UINT64_MAX) {
            ring->invalid_completed_frames++;
        }
    }
    ring->next_complete_generation++;
    ring->next_complete_slot++;
    if (ring->next_complete_slot == ring->config.slot_count) {
        ring->next_complete_slot = 0;
    }
    if (ring->trigger_seen &&
        ring->next_complete_generation >= ring->stop_target_generation) {
        ring->stop_target_reached = true;
    }
    return true;
}

bool hbprobe_capture_ring_get_export(const hbprobe_capture_ring_t *ring,
                                     hbprobe_capture_ring_export_t *out)
{
    if (ring == NULL || out == NULL || ring->config.slot_count == 0U) {
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->trigger_seen = ring->trigger_seen;
    out->stop_target_reached = ring->stop_target_reached;
    out->irq_anchor_generation = ring->irq_anchor_generation;
    out->stop_target_generation = ring->stop_target_generation;

    const uint64_t retained_begin = hbprobe_capture_ring_retained_begin(ring);
    uint64_t wanted_begin = retained_begin;
    uint64_t wanted_end = ring->history_end_generation;
    if (ring->trigger_seen) {
        wanted_begin = ring->irq_anchor_generation > ring->config.pre_trigger_frames ?
                       ring->irq_anchor_generation - ring->config.pre_trigger_frames : 0U;
        wanted_end = ring->stop_target_generation;
        if (ring->irq_anchor_generation < ring->config.pre_trigger_frames) {
            out->flags |= HBPROBE_CAPTURE_RING_EXPORT_MISSING_PRE;
        }
        if (ring->history_end_generation < wanted_end) {
            out->flags |= HBPROBE_CAPTURE_RING_EXPORT_INCOMPLETE_POST;
            wanted_end = ring->history_end_generation;
        }
        if (retained_begin > wanted_begin) {
            out->flags |= HBPROBE_CAPTURE_RING_EXPORT_HISTORY_OVERFLOW |
                          HBPROBE_CAPTURE_RING_EXPORT_MISSING_PRE;
            wanted_begin = retained_begin;
        }
    }

    if ((ring->state_flags & (HBPROBE_CAPTURE_RING_STATE_HISTORY_GAP |
                              HBPROBE_CAPTURE_RING_STATE_BAD_COMPLETION |
                              HBPROBE_CAPTURE_RING_STATE_INVALID_FRAME)) != 0U) {
        out->flags |= HBPROBE_CAPTURE_RING_EXPORT_DATA_INVALID;
    }
    if (wanted_end < wanted_begin) {
        wanted_begin = wanted_end;
    }

    out->first_generation = wanted_begin;
    out->end_generation = wanted_end;
    const uint64_t frame_count = wanted_end - wanted_begin;
    out->frame_count = frame_count > UINT32_MAX ? UINT32_MAX : (uint32_t)frame_count;
    out->first_slot = (uint32_t)(wanted_begin % ring->config.slot_count);
    const uint32_t until_wrap = ring->config.slot_count - out->first_slot;
    out->first_span_frames = out->frame_count < until_wrap ? out->frame_count : until_wrap;
    out->second_span_frames = out->frame_count - out->first_span_frames;
    return true;
}

bool hbprobe_capture_ring_get_export_chunk(
    const hbprobe_capture_ring_t *ring,
    const hbprobe_capture_ring_export_t *export_range,
    uint32_t frame_offset,
    uint32_t max_frames,
    hbprobe_capture_ring_export_chunk_t *out)
{
    if (ring == NULL || export_range == NULL || out == NULL || max_frames == 0U ||
        frame_offset >= export_range->frame_count || ring->config.slot_count == 0U) {
        return false;
    }

    const uint64_t generation = export_range->first_generation + frame_offset;
    const uint32_t slot = (uint32_t)(generation % ring->config.slot_count);
    const uint32_t remaining = export_range->frame_count - frame_offset;
    const uint32_t until_wrap = ring->config.slot_count - slot;
    uint32_t count = remaining < max_frames ? remaining : max_frames;
    if (count > until_wrap) {
        count = until_wrap;
    }

    out->first_generation = generation;
    out->first_slot = slot;
    out->frame_count = count;
    return true;
}
