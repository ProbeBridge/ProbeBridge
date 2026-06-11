#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void hbprobe_profile_uart_init(void);
void hbprobe_profile_set(bool enabled, uint32_t sample_div);
bool hbprobe_profile_packet_begin(uint8_t cmd);
uint32_t hbprobe_profile_stamp(void);
void hbprobe_profile_dap_cmd(uint8_t cmd, uint32_t count, uint32_t status,
                             uint32_t start_cycle, uint32_t end_cycle);
void hbprobe_profile_packet_end(uint8_t cmd, uint16_t req_len, uint16_t resp_len,
                                uint32_t msync_cycles, uint32_t exec_cycles,
                                uint32_t submit_cycles, uint32_t total_cycles,
                                uint32_t free_count, uint32_t send_count);

#ifdef __cplusplus
}
#endif
