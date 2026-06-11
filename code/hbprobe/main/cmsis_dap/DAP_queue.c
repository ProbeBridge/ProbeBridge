#include "DAP_queue.h"

#include <string.h>

#include "DAP.h"

void DAP_queue_init(DAP_queue *queue)
{
    queue->recv_idx = 0;
    queue->send_idx = 0;
    queue->free_count = DAP_QUEUE_FREE_COUNT_INIT;
    queue->send_count = DAP_QUEUE_SEND_COUNT_INIT;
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
}

void DAP_queue_release_sent_buf(DAP_queue *queue)
{
    if (queue->free_count < DAP_PACKET_COUNT) {
        queue->free_count++;
    }
}

bool DAP_queue_execute_buf(DAP_queue *queue, const uint8_t *reqbuf, size_t len, uint8_t **retbuf)
{
    if (queue->free_count == 0) {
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
    return true;
}
