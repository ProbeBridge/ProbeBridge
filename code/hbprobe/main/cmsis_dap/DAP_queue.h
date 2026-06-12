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
    uint32_t execute_count;
    uint32_t execute_fail_count;
    uint32_t pop_count;
    uint32_t release_count;
    uint32_t max_send_count;
    uint32_t max_inflight_count;
    uint32_t max_used_count;
    uint32_t min_free_count;
} DAP_queue;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t packet_count;
    uint32_t packet_size;
    uint32_t free_count;
    uint32_t send_count;
    uint32_t inflight_count;
    uint32_t used_count;
    uint32_t recv_idx;
    uint32_t send_idx;
    uint32_t execute_count;
    uint32_t execute_fail_count;
    uint32_t pop_count;
    uint32_t release_count;
    uint32_t max_send_count;
    uint32_t max_inflight_count;
    uint32_t max_used_count;
    uint32_t min_free_count;
} DAP_queue_status_t;

void DAP_queue_init(DAP_queue *queue);
bool DAP_queue_can_receive(const DAP_queue *queue);
bool DAP_queue_has_send_buf(const DAP_queue *queue);
bool DAP_queue_peek_send_buf(DAP_queue *queue, uint8_t **buf, size_t *len);
void DAP_queue_pop_send_buf(DAP_queue *queue);
void DAP_queue_release_sent_buf(DAP_queue *queue);
bool DAP_queue_execute_buf(DAP_queue *queue, const uint8_t *reqbuf, size_t len, uint8_t **retbuf);
void DAP_queue_get_status(const DAP_queue *queue, DAP_queue_status_t *status);

#ifdef __cplusplus
}
#endif
