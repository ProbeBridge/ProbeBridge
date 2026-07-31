#include "hbprobe_csi_capture_abi.h"

#include <assert.h>
#include <stdio.h>

static hbprobe_csi_capture_config_t valid_config(void)
{
    return (hbprobe_csi_capture_config_t) {
        .magic = HBPROBE_CSI_CAPTURE_CONFIG_MAGIC,
        .version = HBPROBE_CSI_CAPTURE_ABI_VERSION,
        .size = sizeof(hbprobe_csi_capture_config_t),
        .slot_count = 512,
        .pre_trigger_frames = 256,
        .prefill_frames = 260,
        .post_trigger_frames = 64,
        .stop_guard_frames = 4,
        .safety_slots = 2,
        .lane_bit_rate_mbps = 1000,
        .h_res = HBPROBE_CSI_CAPTURE_H_RES,
        .v_res = HBPROBE_CSI_CAPTURE_V_RES,
        .data_lane_num = 2,
        .phy_clk_25m = 0,
        .hsfreq_override_valid = 0,
        .input_source_synthetic = 1,
        .channel_enable = HBPROBE_CSI_CAPTURE_IMPLEMENTED_CHANNEL_MASK,
        .trigger_mode = HBPROBE_CSI_CAPTURE_TRIGGER_RISING,
        .trigger_mask = 0x01,
        .trigger_value = 0x01,
    };
}

int main(void)
{
    const uint32_t composite_state =
        UINT32_C(0xa5) << HBPROBE_CSI_CAPTURE_FPGA_PIPELINE_STATUS_SHIFT |
        UINT32_C(0x5a);
    assert(hbprobe_csi_capture_fpga_pipeline_status(composite_state) == 0xa5U);
    assert((HBPROBE_CSI_CAPTURE_FPGA_CSI_ERROR |
            HBPROBE_CSI_CAPTURE_FPGA_FRAME_FIFO_OVERFLOW |
            HBPROBE_CSI_CAPTURE_FPGA_BACKEND_CAPACITY_STOP |
            HBPROBE_CSI_CAPTURE_FPGA_CAPTURE_CAPACITY_STOP) == 0xa5U);
    assert(HBPROBE_CSI_CAPTURE_RUNTIME_FPGA_PIPELINE_ERROR == (1U << 5));

    hbprobe_csi_capture_config_t config = valid_config();
    assert(hbprobe_csi_capture_validate_config(&config) == 0U);

    config.trigger_mask = 0x100;
    assert((hbprobe_csi_capture_validate_config(&config) &
            HBPROBE_CSI_CAPTURE_CFG_BAD_TRIGGER_MASK) != 0U);
    config = valid_config();
    config.channel_enable = 0x100;
    assert((hbprobe_csi_capture_validate_config(&config) &
            HBPROBE_CSI_CAPTURE_CFG_BAD_CHANNEL_ENABLE) != 0U);

    config = valid_config();
    config.channel_enable = 0x80;
    config.trigger_mask = 0x80;
    config.trigger_value = 0x80;
    assert(hbprobe_csi_capture_validate_config(&config) == 0U);

    config = valid_config();
    config.channel_enable = 0x0f;
    config.trigger_mask = 0x10;
    assert((hbprobe_csi_capture_validate_config(&config) &
            HBPROBE_CSI_CAPTURE_CFG_BAD_TRIGGER_MASK) != 0U);

    config = valid_config();
    config.slot_count = 320;
    assert((hbprobe_csi_capture_validate_config(&config) &
            HBPROBE_CSI_CAPTURE_CFG_BAD_CAPACITY) != 0U);
    config = valid_config();
    config.prefill_frames = 128;
    assert((hbprobe_csi_capture_validate_config(&config) &
            HBPROBE_CSI_CAPTURE_CFG_BAD_PREFILL) != 0U);

    config = valid_config();
    config.size--;
    assert((hbprobe_csi_capture_validate_config(&config) &
            HBPROBE_CSI_CAPTURE_CFG_BAD_HEADER) != 0U);
    puts("CSI capture ABI tests passed");
    return 0;
}
