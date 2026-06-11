#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "DAP_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DAP_QUEUE_FREE_COUNT_INIT ((uint32_t)DAP_PACKET_COUNT)
#define DAP_QUEUE_SEND_COUNT_INIT 0U

typedef struct {
    uint8_t USB_Request[DAP_PACKET_COUNT][DAP_PACKET_SIZE];
    uint16_t resp_size[DAP_PACKET_COUNT];
    uint32_t free_count;
    uint32_t send_count;
    uint32_t recv_idx;
    uint32_t send_idx;
} DAP_queue;

void DAP_queue_init(DAP_queue *queue);
bool DAP_queue_can_receive(const DAP_queue *queue);
bool DAP_queue_has_send_buf(const DAP_queue *queue);
bool DAP_queue_peek_send_buf(DAP_queue *queue, uint8_t **buf, size_t *len);
void DAP_queue_pop_send_buf(DAP_queue *queue);
void DAP_queue_release_sent_buf(DAP_queue *queue);
bool DAP_queue_execute_buf(DAP_queue *queue, const uint8_t *reqbuf, size_t len, uint8_t **retbuf);

#ifdef __cplusplus
}
#endif
