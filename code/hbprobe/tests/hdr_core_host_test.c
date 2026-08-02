#include "hbprobe_hdr.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH 8U
#define HEIGHT 4U
#define RAW_BYTES (WIDTH * HEIGHT * 5U / 4U)
#define RGB_BYTES (WIDTH * HEIGHT * 2U)

static void pack_raw10(uint8_t *frame, uint16_t x, uint16_t y, uint16_t value)
{
    size_t const group = (size_t)y * WIDTH * 5U / 4U + (x / 4U) * 5U;
    uint8_t const lane = (uint8_t)(x & 3U);
    frame[group + lane] = (uint8_t)(value >> 2);
    frame[group + 4U] =
        (uint8_t)((frame[group + 4U] & ~(3U << (lane * 2U))) |
                  ((value & 3U) << (lane * 2U)));
}

static uint16_t rgb565_at(const uint8_t *image, unsigned x, unsigned y)
{
    size_t const offset = ((size_t)y * WIDTH + x) * 2U;
    return (uint16_t)(image[offset] | ((uint16_t)image[offset + 1U] << 8));
}

static void unpack_rgb565(uint16_t packed, unsigned *red, unsigned *green,
                          unsigned *blue)
{
    *red = (packed >> 11) & 31U;
    *green = (packed >> 5) & 63U;
    *blue = packed & 31U;
}

int main(void)
{
    uint8_t frames[HBPROBE_HDR_FRAME_COUNT][RAW_BYTES];
    memset(frames, 0, sizeof(frames));

    /* Reference-exposure signal is 100 DN.  The +2 EV frame has 400 DN;
     * PPNE must normalize the three measurements back to one radiance. */
    const uint16_t signal[HBPROBE_HDR_FRAME_COUNT] = {25U, 100U, 400U};
    for (unsigned frame = 0; frame < HBPROBE_HDR_FRAME_COUNT; ++frame) {
        for (uint16_t y = 0; y < HEIGHT; ++y) {
            for (uint16_t x = 0; x < WIDTH; ++x) {
                pack_raw10(frames[frame], x, y,
                           (uint16_t)(64U + signal[frame]));
            }
        }
    }
    for (uint16_t y = 0; y < HEIGHT; ++y) {
        for (uint16_t x = 0; x < WIDTH; ++x) {
            assert(hbprobe_hdr_raw10_pixel(frames[2], WIDTH, x, y) == 464U);
        }
    }

    const uint8_t *inputs[HBPROBE_HDR_FRAME_COUNT] = {
        frames[0], frames[1], frames[2]
    };
    const hbprobe_hdr_config_t config = {
        .width = WIDTH,
        .height = HEIGHT,
        .black_level = 64U,
        .white_level = 1008U,
        .exposure_lines16 = {100U, 400U, 1600U},
        .wb_gain_q10 = {1024U, 1024U, 1024U},
        .ccm_q10 = {
            1024, 0, 0,
            0, 1024, 0,
            0, 0, 1024,
        },
    };
    uint8_t output[RGB_BYTES];
    hbprobe_hdr_stats_t stats;
    assert(hbprobe_hdr_merge_raw10_bggr(inputs, RAW_BYTES, &config, output,
                                        sizeof(output), &stats) ==
           HBPROBE_HDR_OK);
    assert(stats.scene_mean >= 98U && stats.scene_mean <= 102U);

    uint16_t const first = rgb565_at(output, 0, 0);
    assert(first != 0U && first != 0xFFFFU);
    for (unsigned y = 0; y < HEIGHT; ++y) {
        for (unsigned x = 0; x < WIDTH; ++x) {
            unsigned r, g, b;
            uint16_t const pixel = rgb565_at(output, x, y);
            assert(pixel == first);
            unpack_rgb565(pixel, &r, &g, &b);
            /* Compare at common 5-bit precision. */
            assert(r == b);
            assert(r == (g >> 1) || r + 1U == (g >> 1));
        }
    }

    /* Saturate the long frame.  It must be excluded rather than darkening
     * the result or introducing a seam. */
    for (uint16_t y = 0; y < HEIGHT; ++y) {
        for (uint16_t x = 0; x < WIDTH; ++x) {
            pack_raw10(frames[0], x, y, 164U);  /* 100 DN */
            pack_raw10(frames[1], x, y, 464U);  /* 400 DN */
            pack_raw10(frames[2], x, y, 1023U); /* clipped */
        }
    }
    assert(hbprobe_hdr_merge_raw10_bggr(inputs, RAW_BYTES, &config, output,
                                        sizeof(output), &stats) ==
           HBPROBE_HDR_OK);
    assert(stats.scene_mean >= 398U && stats.scene_mean <= 402U);
    assert(rgb565_at(output, 0, 0) > first);

    puts("hdr_core_host_test: PASS");
    return 0;
}
