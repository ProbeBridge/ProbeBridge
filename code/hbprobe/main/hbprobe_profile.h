#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t enabled;
    uint32_t sample_div;
    uint32_t packet_count;
    uint32_t sampled_packet_count;
    uint32_t packet_inter_count;
    uint32_t packet_inter_min_cycles;
    uint32_t packet_inter_avg_cycles;
    uint32_t packet_inter_max_cycles;
    uint32_t packet_exec_count;
    uint32_t packet_exec_min_cycles;
    uint32_t packet_exec_avg_cycles;
    uint32_t packet_exec_max_cycles;
    uint32_t dap_cmd_count;
    uint32_t dap_cmd_min_cycles;
    uint32_t dap_cmd_avg_cycles;
    uint32_t dap_cmd_max_cycles;
    uint32_t swd_xfer_count;
    uint32_t swd_xfer_min_cycles;
    uint32_t swd_xfer_avg_cycles;
    uint32_t swd_xfer_max_cycles;
    uint32_t swd_gap_count;
    uint32_t swd_gap_min_cycles;
    uint32_t swd_gap_avg_cycles;
    uint32_t swd_gap_max_cycles;
    uint32_t drop_count;
    uint32_t text_enabled;
    uint32_t execute_commands_count;
    uint32_t execute_commands_min_subcmd;
    uint32_t execute_commands_avg_subcmd;
    uint32_t execute_commands_max_subcmd;
    uint32_t dap_transfer_count;
    uint32_t dap_transfer_min_req;
    uint32_t dap_transfer_avg_req;
    uint32_t dap_transfer_max_req;
    uint32_t dap_transfer_block_count;
    uint32_t dap_transfer_block_min_req;
    uint32_t dap_transfer_block_avg_req;
    uint32_t dap_transfer_block_max_req;
} hbprobe_profile_status_t;

void hbprobe_profile_uart_init(void);
void hbprobe_profile_set(bool enabled, uint32_t sample_div);
bool hbprobe_profile_packet_begin(uint8_t cmd);
bool hbprobe_profile_current_sampled(void);
uint32_t hbprobe_profile_stamp(void);
void hbprobe_profile_swd_stats_reset(void);
void hbprobe_profile_swd_transfer(uint32_t start_cycle, uint32_t end_cycle);
void hbprobe_profile_execute_commands(uint32_t count);
void hbprobe_profile_dap_cmd(uint8_t cmd, uint32_t count, uint32_t status,
                             uint32_t start_cycle, uint32_t end_cycle);
void hbprobe_profile_packet_end(uint8_t cmd, uint16_t req_len, uint16_t resp_len,
                                uint32_t msync_cycles, uint32_t exec_cycles,
                                uint32_t submit_cycles, uint32_t total_cycles,
                                uint32_t free_count, uint32_t send_count);
void hbprobe_profile_get_status(hbprobe_profile_status_t *status);

#ifdef __cplusplus
}
#endif
