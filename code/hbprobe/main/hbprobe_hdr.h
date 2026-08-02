#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HBPROBE_HDR_FRAME_COUNT 3U

/* The embedded caller can use this hook to yield to USB/idle tasks and cancel
 * work when the host has abandoned a Still request.  Return false to abort. */
typedef bool (*hbprobe_hdr_progress_cb_t)(void *context,
                                          uint16_t completed_rows,
                                          uint16_t total_rows);

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t black_level;
    uint16_t white_level;
    /* Exposure time in OV2710's native 1/16-line units.  The three entries
     * are short, reference and long.  Gain is deliberately held constant. */
    uint32_t exposure_lines16[HBPROBE_HDR_FRAME_COUNT];
    /* Per-channel linear gains and color correction matrix in Q10.  Identity
     * is 1024.  These are explicit tuning inputs, never hidden auto magic. */
    uint16_t wb_gain_q10[3];
    int16_t ccm_q10[9];
    hbprobe_hdr_progress_cb_t progress_cb;
    void *progress_context;
} hbprobe_hdr_config_t;

typedef struct {
    uint32_t merge_us;
    uint32_t tone_map_us;
    uint16_t scene_mean;
    uint16_t scene_min;
    uint16_t scene_max;
} hbprobe_hdr_stats_t;

typedef enum {
    HBPROBE_HDR_OK = 0,
    HBPROBE_HDR_INVALID_ARGUMENT = -1,
    HBPROBE_HDR_NO_MEMORY = -2,
    HBPROBE_HDR_ABORTED = -3,
} hbprobe_hdr_result_t;

/* Merge three packed MIPI RAW10 BGGR frames in the linear Bayer domain,
 * perform edge-directed demosaic, conservative local tone mapping and sRGB
 * encoding, and write little-endian RGB565 for the ESP32-P4 JPEG engine. */
hbprobe_hdr_result_t hbprobe_hdr_merge_raw10_bggr(
    const uint8_t *frames[HBPROBE_HDR_FRAME_COUNT], size_t frame_bytes,
    const hbprobe_hdr_config_t *config, uint8_t *rgb565,
    size_t rgb565_capacity, hbprobe_hdr_stats_t *stats);

/* Process an independent half-open output row interval.  Each call derives
 * the same global adaptation grid, so two cores may safely render disjoint
 * stripes into one RGB565 image without sharing mutable scratch state. */
hbprobe_hdr_result_t hbprobe_hdr_merge_raw10_bggr_rows(
    const uint8_t *frames[HBPROBE_HDR_FRAME_COUNT], size_t frame_bytes,
    const hbprobe_hdr_config_t *config, uint8_t *rgb565,
    size_t rgb565_capacity, uint16_t first_row, uint16_t end_row,
    hbprobe_hdr_stats_t *stats);

/* Exposed for deterministic host tests and RAW10 capture diagnostics. */
uint16_t hbprobe_hdr_raw10_pixel(const uint8_t *frame, uint16_t width,
                                 uint16_t x, uint16_t y);
