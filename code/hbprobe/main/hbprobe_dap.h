#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

void hbprobe_dap_init(void);
size_t hbprobe_dap_process_packet(const uint8_t *request, size_t request_len,
                                  uint8_t *response, size_t response_capacity);
void hbprobe_swo_uart_init(void);
void hbprobe_swo_set_synthetic(bool enabled);
void hbprobe_swo_set_rx_backend(uint8_t backend);
