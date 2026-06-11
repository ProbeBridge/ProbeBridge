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
void hbprobe_swd_spi_accel_set(bool enabled, uint32_t clock_khz);
bool hbprobe_swd_spi_sequence_out(uint32_t count, const uint8_t *data);
bool hbprobe_swd_spi_request_out(uint32_t request);
bool hbprobe_swd_spi_write_data_out(uint32_t data);
