#include "hbprobe_dsi_fpga_safety.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
    assert(hbprobe_dsi_fpga_image_recognized(0xd5U, 0x22U));
    assert(hbprobe_dsi_fpga_image_recognized(0xd5U, 0x23U));
    assert(hbprobe_dsi_fpga_image_recognized(0xd5U, 0x24U));
    assert(hbprobe_dsi_fpga_image_recognized(0xd5U, 0x25U));
    assert(!hbprobe_dsi_fpga_image_recognized(0xd4U, 0x24U));
    assert(!hbprobe_dsi_fpga_image_recognized(0xd5U, 0x21U));
    assert(!hbprobe_dsi_fpga_image_recognized(0xd5U, 0x26U));

    assert(hbprobe_dsi_fpga_startup_release_required(
        0xd5U, 0x24U, 0x07U, 0x00U));
    assert(hbprobe_dsi_fpga_startup_release_required(
        0xd5U, 0x23U, 0x09U, 0x03U));
    assert(!hbprobe_dsi_fpga_startup_release_required(
        0xd5U, 0x22U, 0x01U, 0x04U));

    assert(!hbprobe_dsi_fpga_startup_release_required(
        0xd4U, 0x24U, 0x07U, 0x00U));
    assert(hbprobe_dsi_fpga_startup_release_required(
        0xd5U, 0x25U, 0x07U, 0x00U));
    assert(!hbprobe_dsi_fpga_startup_release_required(
        0xd5U, 0x26U, 0x07U, 0x00U));
    assert(!hbprobe_dsi_fpga_startup_release_required(
        0xd5U, 0x24U, 0x00U, 0x00U));

    puts("DSI FPGA startup safety tests passed");
    return 0;
}
