#include "DAP_queue.h"

#include <string.h>

#include "DAP.h"

#define DAP_QUEUE_STATUS_MAGIC 0x44515153u

static void DAP_queue_note_depth(DAP_queue *queue)
{
    const uint32_t used_count = DAP_PACKET_COUNT - queue->free_count;
    const uint32_t inflight_count = used_count >= queue->send_count ? used_count - queue->send_count : 0U;

    if (queue->send_count > queue->max_send_count) {
        queue->max_send_count = queue->send_count;
    }
    if (inflight_count > queue->max_inflight_count) {
        queue->max_inflight_count = inflight_count;
    }
    if (used_count > queue->max_used_count) {
        queue->max_used_count = used_count;
    }
    if (queue->free_count < queue->min_free_count) {
        queue->min_free_count = queue->free_count;
    }
}

void DAP_queue_init(DAP_queue *queue)
{
    queue->recv_idx = 0;
    queue->send_idx = 0;
    queue->free_count = DAP_QUEUE_FREE_COUNT_INIT;
    queue->send_count = DAP_QUEUE_SEND_COUNT_INIT;
    queue->execute_count = 0;
    queue->execute_fail_count = 0;
    queue->pop_count = 0;
    queue->release_count = 0;
    queue->max_send_count = 0;
    queue->max_inflight_count = 0;
    queue->max_used_count = 0;
    queue->min_free_count = queue->free_count;
}

bool DAP_queue_can_receive(const DAP_queue *queue)
{
    return queue->free_count > 0U;
}

bool DAP_queue_has_send_buf(const DAP_queue *queue)
{
    return queue->send_count > 0U;
}

bool DAP_queue_peek_send_buf(DAP_queue *queue, uint8_t **buf, size_t *len)
{
    if (!DAP_queue_has_send_buf(queue)) {
        return false;
    }

    *buf = queue->USB_Request[queue->send_idx];
    *len = queue->resp_size[queue->send_idx];
    return true;
}

void DAP_queue_pop_send_buf(DAP_queue *queue)
{
    if (!DAP_queue_has_send_buf(queue)) {
        return;
    }

    queue->send_count--;
    queue->send_idx = (queue->send_idx + 1U) % DAP_PACKET_COUNT;
    queue->pop_count++;
    DAP_queue_note_depth(queue);
}

void DAP_queue_release_sent_buf(DAP_queue *queue)
{
    if (queue->free_count < DAP_PACKET_COUNT) {
        queue->free_count++;
        queue->release_count++;
        DAP_queue_note_depth(queue);
    }
}

bool DAP_queue_execute_buf(DAP_queue *queue, const uint8_t *reqbuf, size_t len, uint8_t **retbuf)
{
    if (queue->free_count == 0) {
        queue->execute_fail_count++;
        DAP_queue_note_depth(queue);
        return false;
    }

    if (len > DAP_PACKET_SIZE) {
        len = DAP_PACKET_SIZE;
    }

    queue->free_count--;
    memcpy(queue->USB_Request[queue->recv_idx], reqbuf, len);

    uint32_t counts = DAP_ExecuteCommand(reqbuf, queue->USB_Request[queue->recv_idx]);
    queue->resp_size[queue->recv_idx] = (uint16_t)(counts & 0xFFFFU);
    *retbuf = queue->USB_Request[queue->recv_idx];
    queue->recv_idx = (queue->recv_idx + 1U) % DAP_PACKET_COUNT;
    queue->send_count++;
    queue->execute_count++;
    DAP_queue_note_depth(queue);
    return true;
}

void DAP_queue_get_status(const DAP_queue *queue, DAP_queue_status_t *status)
{
    memset(status, 0, sizeof(*status));
    const uint32_t used_count = DAP_PACKET_COUNT - queue->free_count;
    const uint32_t inflight_count = used_count >= queue->send_count ? used_count - queue->send_count : 0U;

    status->magic = DAP_QUEUE_STATUS_MAGIC;
    status->packet_count = DAP_PACKET_COUNT;
    status->packet_size = DAP_PACKET_SIZE;
    status->free_count = queue->free_count;
    status->send_count = queue->send_count;
    status->inflight_count = inflight_count;
    status->used_count = used_count;
    status->recv_idx = queue->recv_idx;
    status->send_idx = queue->send_idx;
    status->execute_count = queue->execute_count;
    status->execute_fail_count = queue->execute_fail_count;
    status->pop_count = queue->pop_count;
    status->release_count = queue->release_count;
    status->max_send_count = queue->max_send_count;
    status->max_inflight_count = queue->max_inflight_count;
    status->max_used_count = queue->max_used_count;
    status->min_free_count = queue->min_free_count;
}
