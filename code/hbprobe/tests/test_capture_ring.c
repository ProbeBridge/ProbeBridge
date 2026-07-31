#include "hbprobe_capture_ring.h"

#include <assert.h>
#include <stdio.h>

static hbprobe_capture_ring_request_t submit(hbprobe_capture_ring_t *ring)
{
    hbprobe_capture_ring_request_t request = hbprobe_capture_ring_request_buffer(ring);
    assert(request.valid);
    return request;
}

static void complete(hbprobe_capture_ring_t *ring,
                     hbprobe_capture_ring_request_t request)
{
    assert(hbprobe_capture_ring_complete_frame(ring, request.destination,
                                               request.slot_index, true));
}

static void produce(hbprobe_capture_ring_t *ring, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        complete(ring, submit(ring));
    }
}

static void test_wrap_and_no_trigger_export(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 4,
        .pre_trigger_frames = 2,
        .prefill_frames = 3,
        .post_trigger_frames = 1,
        .stop_guard_frames = 0,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    assert(!hbprobe_capture_ring_ready_to_arm(&ring));
    produce(&ring, 10);
    assert(hbprobe_capture_ring_ready_to_arm(&ring));

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(!export.trigger_seen);
    assert(export.first_generation == 6);
    assert(export.end_generation == 10);
    assert(export.frame_count == 4);
    assert(export.first_slot == 2);
    assert(export.first_span_frames == 2);
    assert(export.second_span_frames == 2);
    assert(ring.next_submit_slot == 2);
    assert(ring.next_complete_slot == 2);

    hbprobe_capture_ring_export_chunk_t chunk;
    assert(hbprobe_capture_ring_get_export_chunk(&ring, &export, 0, 4, &chunk));
    assert(chunk.first_generation == 6);
    assert(chunk.first_slot == 2);
    assert(chunk.frame_count == 2);
    assert(hbprobe_capture_ring_get_export_chunk(&ring, &export, 2, 4, &chunk));
    assert(chunk.first_generation == 8);
    assert(chunk.first_slot == 0);
    assert(chunk.frame_count == 2);
}

static void test_trigger_stop_and_sacrificial(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 8,
        .pre_trigger_frames = 3,
        .prefill_frames = 5,
        .post_trigger_frames = 2,
        .stop_guard_frames = 1,
        .safety_slots = 1,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    produce(&ring, 6);
    assert(hbprobe_capture_ring_on_trigger_irq(&ring));
    assert(ring.irq_anchor_generation == 6);
    assert(ring.stop_target_generation == 9);

    hbprobe_capture_ring_request_t current = submit(&ring);
    for (uint64_t generation = 6; generation < 9; generation++) {
        hbprobe_capture_ring_request_t next = submit(&ring);
        complete(&ring, current);
        current = next;
    }
    assert(ring.stop_target_reached);
    assert(current.destination == HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL);
    complete(&ring, current);
    assert(ring.sacrificial_completed_frames == 1);

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(export.first_generation == 3);
    assert(export.end_generation == 9);
    assert(export.frame_count == 6);
    assert(export.flags == 0);

    hbprobe_capture_ring_export_chunk_t chunk;
    assert(hbprobe_capture_ring_get_export_chunk(&ring, &export, 0, 4, &chunk));
    assert(chunk.frame_count == 4);
    assert(hbprobe_capture_ring_get_export_chunk(&ring, &export, 4, 4, &chunk));
    assert(chunk.frame_count == 1);
    assert(hbprobe_capture_ring_get_export_chunk(&ring, &export, 5, 4, &chunk));
    assert(chunk.frame_count == 1);
}

static void test_early_trigger(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 8,
        .pre_trigger_frames = 4,
        .prefill_frames = 6,
        .post_trigger_frames = 2,
        .stop_guard_frames = 1,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    produce(&ring, 1);
    assert(hbprobe_capture_ring_on_trigger_irq(&ring));
    assert((ring.state_flags & HBPROBE_CAPTURE_RING_STATE_EARLY_TRIGGER) != 0U);
    produce(&ring, 3);

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(export.first_generation == 0);
    assert(export.end_generation == 4);
    assert((export.flags & HBPROBE_CAPTURE_RING_EXPORT_MISSING_PRE) != 0U);
}

static void test_stop_race(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 4,
        .post_trigger_frames = 1,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));

    hbprobe_capture_ring_request_t generation0 = submit(&ring);
    hbprobe_capture_ring_request_t generation1 = submit(&ring);
    assert(hbprobe_capture_ring_on_trigger_irq(&ring));
    assert(ring.stop_target_generation == 1);
    complete(&ring, generation0);
    complete(&ring, generation1);
    assert(ring.stop_target_reached);
    assert(ring.stop_race_history_frames == 1);
    assert((ring.state_flags & HBPROBE_CAPTURE_RING_STATE_STOP_RACE) != 0U);

    hbprobe_capture_ring_request_t generation2 = submit(&ring);
    assert(generation2.destination == HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL);

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(export.first_generation == 0);
    assert(export.end_generation == 1);
    assert(export.frame_count == 1);
}

static void test_capacity_overflow(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 4,
        .pre_trigger_frames = 3,
        .prefill_frames = 3,
        .post_trigger_frames = 2,
        .stop_guard_frames = 1,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    assert((ring.state_flags & HBPROBE_CAPTURE_RING_STATE_CAPACITY_SHORTFALL) != 0U);
    produce(&ring, 6);
    assert(!hbprobe_capture_ring_ready_to_arm(&ring));
    assert(hbprobe_capture_ring_on_trigger_irq(&ring));
    produce(&ring, 3);

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(export.first_generation == 5);
    assert(export.end_generation == 9);
    assert(export.frame_count == 4);
    assert((export.flags & HBPROBE_CAPTURE_RING_EXPORT_HISTORY_OVERFLOW) != 0U);
    assert((export.flags & HBPROBE_CAPTURE_RING_EXPORT_MISSING_PRE) != 0U);
}

static void test_bad_completion_and_invalid_data(void)
{
    const hbprobe_capture_ring_config_t config = {.slot_count = 4};
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    hbprobe_capture_ring_request_t request = submit(&ring);
    assert(!hbprobe_capture_ring_complete_frame(&ring, request.destination, 1, true));
    assert((ring.state_flags & HBPROBE_CAPTURE_RING_STATE_BAD_COMPLETION) != 0U);
    assert(hbprobe_capture_ring_complete_frame(&ring, request.destination,
                                               request.slot_index, false));

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert((export.flags & HBPROBE_CAPTURE_RING_EXPORT_DATA_INVALID) != 0U);
}

static void test_driver_order_trigger_with_frame_in_flight(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 8,
        .pre_trigger_frames = 3,
        .prefill_frames = 3,
        .post_trigger_frames = 2,
        .stop_guard_frames = 1,
        .safety_slots = 2,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));

    hbprobe_capture_ring_request_t current = submit(&ring);
    for (uint32_t generation = 0; generation < 3; generation++) {
        hbprobe_capture_ring_request_t next = submit(&ring);
        complete(&ring, current);
        current = next;
    }
    assert(current.generation == 3);
    assert(ring.next_complete_generation == 3);
    assert(ring.next_submit_generation == 4);

    assert(hbprobe_capture_ring_on_trigger_irq(&ring));
    assert(ring.irq_anchor_generation == 3);
    assert(ring.stop_target_generation == 6);
    assert(!hbprobe_capture_ring_on_trigger_irq(&ring));
    assert(ring.irq_anchor_generation == 3);
    assert(ring.stop_target_generation == 6);
    assert((ring.state_flags & HBPROBE_CAPTURE_RING_STATE_MULTIPLE_IRQ) != 0U);

    hbprobe_capture_ring_request_t generation4 = submit(&ring);
    assert(generation4.destination == HBPROBE_CAPTURE_RING_DEST_HISTORY);
    complete(&ring, current);
    hbprobe_capture_ring_request_t generation5 = submit(&ring);
    assert(generation5.destination == HBPROBE_CAPTURE_RING_DEST_HISTORY);
    complete(&ring, generation4);
    hbprobe_capture_ring_request_t generation6 = submit(&ring);
    assert(generation6.destination == HBPROBE_CAPTURE_RING_DEST_SACRIFICIAL);
    complete(&ring, generation5);
    assert(ring.stop_target_reached);
    complete(&ring, generation6);

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(export.first_generation == 0);
    assert(export.end_generation == 6);
    assert(export.frame_count == 6);
}

static void test_manual_stop_without_trigger(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 5,
        .pre_trigger_frames = 2,
        .prefill_frames = 2,
        .post_trigger_frames = 1,
        .safety_slots = 2,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    produce(&ring, 7);

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(!export.trigger_seen);
    assert(export.first_generation == 2);
    assert(export.end_generation == 7);
    assert(export.frame_count == 5);
    assert(export.first_slot == 2);

    hbprobe_capture_ring_export_chunk_t first;
    hbprobe_capture_ring_export_chunk_t second;
    assert(hbprobe_capture_ring_get_export_chunk(&ring, &export, 0, 4,
                                                  &first));
    assert(first.first_slot == 2);
    assert(first.frame_count == 3);
    assert(hbprobe_capture_ring_get_export_chunk(&ring, &export, 3, 4,
                                                  &second));
    assert(second.first_slot == 0);
    assert(second.frame_count == 2);
}

static void test_inflight_history_slot_is_not_exported(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 4,
        .pre_trigger_frames = 1,
        .prefill_frames = 1,
        .post_trigger_frames = 1,
        .safety_slots = 2,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    produce(&ring, 4);
    hbprobe_capture_ring_request_t inflight = submit(&ring);
    assert(inflight.generation == 4);
    assert(inflight.slot_index == 0);
    assert(ring.history_submit_end_generation == 5);
    assert(ring.history_end_generation == 4);

    hbprobe_capture_ring_export_t export;
    assert(hbprobe_capture_ring_get_export(&ring, &export));
    assert(export.first_generation == 1);
    assert(export.end_generation == 4);
    assert(export.frame_count == 3);
    assert(export.first_slot == 1);
}

static void test_inflight_overwrite_cannot_satisfy_prefill(void)
{
    const hbprobe_capture_ring_config_t config = {
        .slot_count = 4,
        .pre_trigger_frames = 1,
        .prefill_frames = 1,
        .safety_slots = 2,
    };
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    hbprobe_capture_ring_request_t first = submit(&ring);
    complete(&ring, first);
    for (uint32_t count = 0; count < 5; count++) {
        (void)submit(&ring);
    }
    assert(ring.history_end_generation == 1);
    assert(ring.history_submit_end_generation == 6);
    assert(!hbprobe_capture_ring_ready_to_arm(&ring));
}

static void test_diagnostic_counters_saturate(void)
{
    const hbprobe_capture_ring_config_t config = {.slot_count = 2};
    hbprobe_capture_ring_t ring;
    assert(hbprobe_capture_ring_init(&ring, &config));
    ring.invalid_completed_frames = UINT64_MAX;
    ring.irq_count = UINT32_MAX;
    hbprobe_capture_ring_request_t request = submit(&ring);
    assert(hbprobe_capture_ring_complete_frame(
        &ring, request.destination, request.slot_index, false));
    assert(ring.invalid_completed_frames == UINT64_MAX);
    assert(hbprobe_capture_ring_on_trigger_irq(&ring));
    assert(ring.irq_count == UINT32_MAX);
}

int main(void)
{
    test_wrap_and_no_trigger_export();
    test_trigger_stop_and_sacrificial();
    test_early_trigger();
    test_stop_race();
    test_capacity_overflow();
    test_bad_completion_and_invalid_data();
    test_driver_order_trigger_with_frame_in_flight();
    test_manual_stop_without_trigger();
    test_inflight_history_slot_is_not_exported();
    test_inflight_overwrite_cannot_satisfy_prefill();
    test_diagnostic_counters_saturate();
    puts("capture ring tests passed");
    return 0;
}
