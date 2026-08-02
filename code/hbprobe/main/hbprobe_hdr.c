#include "hbprobe_hdr.h"

/* Algorithm provenance
 * --------------------
 * The radiance estimator is a fixed-point, saturation-aware specialization
 * of the Poisson Photon Noise Estimator (PPNE), equation 12 in:
 *   P. Hanji, F. Zhong, R. K. Mantiuk, "Noise-Aware Merging of High Dynamic
 *   Range Image Stacks without Camera Calibration", ECCV Workshops 2020.
 * PPNE is the minimum-variance unbiased estimator under its photon-noise
 * model: valid photon counts are summed and divided by total exposure.
 *
 * The highlight shoulder follows the extended photographic/Reinhard global
 * operator.  A bounded, bilinearly interpolated 64-pixel adaptation grid is
 * used instead of a full floating-point Gaussian pyramid so the operator can
 * run in the ESP32-P4 memory budget without visible tile boundaries.
 *
 * OpenCV MergeDebevec/MergeMertens, image-hdr, and HDRMerge were evaluated
 * before this embedded specialization.  See reports/hdr_algorithm_selection.md.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define HDR_TILE_SHIFT 6U
#define HDR_TILE_SIZE (1U << HDR_TILE_SHIFT)
#define HDR_TILE_SAMPLE_STEP 8U
#define HDR_LOCAL_GAIN_MIN_Q10 832U
#define HDR_LOCAL_GAIN_MAX_Q10 1280U
#define HDR_LINEAR_MAX 16383U
#define HDR_PROGRESS_ROW_INTERVAL 256U
#define HDR_TONE_LUT_SHIFT 3U
#define HDR_TONE_LUT_MAX_INPUT \
    ((HDR_LINEAR_MAX * HDR_LOCAL_GAIN_MAX_Q10 + 512U) >> 10)
#define HDR_TONE_LUT_ENTRIES \
    ((HDR_TONE_LUT_MAX_INPUT >> HDR_TONE_LUT_SHIFT) + 2U)

/* 8-bit sRGB transfer function sampled at 8-bit linear precision.  Linear
 * RGB remains 12-bit until this final lookup, with interpolation below. */
static const uint8_t s_linear_to_srgb[256] = {
      0,  13,  22,  28,  34,  38,  42,  46,  50,  53,  56,  59,  61,  64,  66,  69,
     71,  73,  75,  77,  79,  81,  83,  85,  86,  88,  90,  92,  93,  95,  96,  98,
     99, 101, 102, 104, 105, 106, 108, 109, 110, 112, 113, 114, 115, 117, 118, 119,
    120, 121, 122, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136,
    137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 148, 149, 150, 151,
    152, 153, 154, 155, 155, 156, 157, 158, 159, 159, 160, 161, 162, 163, 163, 164,
    165, 166, 167, 167, 168, 169, 170, 170, 171, 172, 173, 173, 174, 175, 175, 176,
    177, 178, 178, 179, 180, 180, 181, 182, 182, 183, 184, 185, 185, 186, 187, 187,
    188, 189, 189, 190, 190, 191, 192, 192, 193, 194, 194, 195, 196, 196, 197, 197,
    198, 199, 199, 200, 200, 201, 202, 202, 203, 203, 204, 205, 205, 206, 206, 207,
    208, 208, 209, 209, 210, 210, 211, 212, 212, 213, 213, 214, 214, 215, 215, 216,
    216, 217, 218, 218, 219, 219, 220, 220, 221, 221, 222, 222, 223, 223, 224, 224,
    225, 226, 226, 227, 227, 228, 228, 229, 229, 230, 230, 231, 231, 232, 232, 233,
    233, 234, 234, 235, 235, 236, 236, 237, 237, 238, 238, 238, 239, 239, 240, 240,
    241, 241, 242, 242, 243, 243, 244, 244, 245, 245, 246, 246, 246, 247, 247, 248,
    248, 249, 249, 250, 250, 251, 251, 251, 252, 252, 253, 253, 254, 254, 255, 255,
};

typedef struct {
    const uint8_t *frame[HBPROBE_HDR_FRAME_COUNT];
    uint16_t width;
    uint16_t height;
    uint16_t black;
    uint16_t white;
    uint32_t exposure_scale_q16[HBPROBE_HDR_FRAME_COUNT];
    uint32_t merge_scale_q16[1U << HBPROBE_HDR_FRAME_COUNT];
} hdr_merge_context_t;

static uint16_t hdr_clamp_u16(uint32_t value, uint16_t maximum)
{
    return value > maximum ? maximum : (uint16_t)value;
}

static int32_t hdr_clamp_s32(int32_t value, int32_t minimum, int32_t maximum)
{
    if (value < minimum) {
        return minimum;
    }
    return value > maximum ? maximum : value;
}

static uint32_t hdr_abs_diff(uint16_t a, uint16_t b)
{
    return a > b ? (uint32_t)a - b : (uint32_t)b - a;
}

static uint32_t hdr_isqrt(uint32_t value)
{
    uint32_t result = 0;
    uint32_t bit = 1UL << 30;
    while (bit > value) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (value >= result + bit) {
            value -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }
    return result;
}

uint16_t hbprobe_hdr_raw10_pixel(const uint8_t *frame, uint16_t width,
                                 uint16_t x, uint16_t y)
{
    if (frame == NULL || width == 0 || x >= width || (width & 3U) != 0) {
        return 0;
    }
    const size_t stride = (size_t)width * 5U / 4U;
    const uint8_t *row = frame + (size_t)y * stride;
    const size_t group = (size_t)(x >> 2) * 5U;
    const uint8_t lane = (uint8_t)(x & 3U);
    return (uint16_t)(((uint16_t)row[group + lane] << 2) |
                      ((row[group + 4U] >> (lane * 2U)) & 0x03U));
}

static uint16_t hdr_raw10_row_pixel(const uint8_t *row, uint16_t x)
{
    const size_t group = (size_t)(x >> 2) * 5U;
    const uint8_t lane = (uint8_t)(x & 3U);
    return (uint16_t)(((uint16_t)row[group + lane] << 2) |
                      ((row[group + 4U] >> (lane * 2U)) & 0x03U));
}

static uint16_t hdr_merge_row_pixel(const hdr_merge_context_t *ctx,
                                    const uint8_t *rows[HBPROBE_HDR_FRAME_COUNT],
                                    uint16_t x)
{
    uint32_t photon_sum = 0;
    unsigned valid_mask = 0;
    uint16_t fallback = 0;
    const uint16_t range = (uint16_t)(ctx->white - ctx->black);

    for (unsigned i = 0; i < HBPROBE_HDR_FRAME_COUNT; ++i) {
        const uint16_t raw = hdr_raw10_row_pixel(rows[i], x);
        const uint16_t signal = raw > ctx->black ? raw - ctx->black : 0;
        uint32_t normalized =
            ((uint32_t)signal * ctx->exposure_scale_q16[i] + 32768U) >> 16;
        if (normalized > HDR_LINEAR_MAX) {
            normalized = HDR_LINEAR_MAX;
        }
        if (i == 0) {
            fallback = (uint16_t)normalized;
        }

        /* PPNE: sum valid photon counts and divide by their total exposure.
         * A clipped sample is not drawn from the assumed Poisson process and
         * must be excluded.  Near-black samples remain valid measurements;
         * dropping them produces the positive shadow bias of hat weights. */
        if (raw + 8U < ctx->white) {
            photon_sum += signal;
            valid_mask |= 1U << i;
        }
    }
    if (valid_mask == 0) {
        return fallback;
    }
    /* There are only seven non-empty saturation masks for a three-frame
     * bracket.  Their reciprocal exposure sums are precomputed once, which
     * preserves the PPNE estimator while removing divisions from this
     * two-million-pixel hot path. */
    uint32_t merged =
        (photon_sum * ctx->merge_scale_q16[valid_mask] + 32768U) >> 16;
    /* The range is referenced to the middle exposure; preserve up to four
     * stops of headroom but reject pathological register/capture metadata. */
    uint32_t const ceiling = (uint32_t)range * 8U;
    if (merged > ceiling) {
        merged = ceiling;
    }
    return hdr_clamp_u16(merged, HDR_LINEAR_MAX);
}

static uint16_t hdr_merge_pixel(const hdr_merge_context_t *ctx,
                                uint16_t x, uint16_t y)
{
    const size_t stride = (size_t)ctx->width * 5U / 4U;
    const uint8_t *rows[HBPROBE_HDR_FRAME_COUNT];
    for (unsigned i = 0; i < HBPROBE_HDR_FRAME_COUNT; ++i) {
        rows[i] = ctx->frame[i] + (size_t)y * stride;
    }
    return hdr_merge_row_pixel(ctx, rows, x);
}

static void hdr_fill_merged_row(const hdr_merge_context_t *ctx, uint16_t y,
                                uint16_t *row)
{
    const size_t stride = (size_t)ctx->width * 5U / 4U;
    const uint8_t *source_rows[HBPROBE_HDR_FRAME_COUNT];
    for (unsigned i = 0; i < HBPROBE_HDR_FRAME_COUNT; ++i) {
        source_rows[i] = ctx->frame[i] + (size_t)y * stride;
    }
    for (uint16_t x = 0; x < ctx->width; ++x) {
        row[x] = hdr_merge_row_pixel(ctx, source_rows, x);
    }
}

static void hdr_demosaic_bggr(const uint16_t *previous,
                              const uint16_t *current,
                              const uint16_t *next, uint16_t width,
                              uint16_t x, uint16_t y,
                              uint16_t rgb[3])
{
    const uint16_t xm = x == 0 ? 1U : (uint16_t)(x - 1U);
    const uint16_t xp = x + 1U >= width ? (uint16_t)(width - 2U) :
                                         (uint16_t)(x + 1U);
    const uint16_t center = current[x];
    const bool even_x = (x & 1U) == 0;
    const bool even_y = (y & 1U) == 0;

    if (even_x == even_y) {
        const uint16_t horizontal = (uint16_t)(((uint32_t)current[xm] +
                                                current[xp] + 1U) >> 1);
        const uint16_t vertical = (uint16_t)(((uint32_t)previous[x] +
                                              next[x] + 1U) >> 1);
        const uint16_t green =
            hdr_abs_diff(current[xm], current[xp]) <=
                    hdr_abs_diff(previous[x], next[x])
                ? horizontal
                : vertical;
        const uint16_t diagonal = (uint16_t)(((uint32_t)previous[xm] +
                                              previous[xp] + next[xm] +
                                              next[xp] + 2U) >> 2);
        if (even_y) { /* B site in BGGR. */
            rgb[0] = diagonal;
            rgb[1] = green;
            rgb[2] = center;
        } else { /* R site. */
            rgb[0] = center;
            rgb[1] = green;
            rgb[2] = diagonal;
        }
    } else {
        rgb[1] = center;
        if (even_y) { /* G on a B row. */
            rgb[0] = (uint16_t)(((uint32_t)previous[x] + next[x] + 1U) >> 1);
            rgb[2] = (uint16_t)(((uint32_t)current[xm] + current[xp] + 1U) >> 1);
        } else { /* G on an R row. */
            rgb[0] = (uint16_t)(((uint32_t)current[xm] + current[xp] + 1U) >> 1);
            rgb[2] = (uint16_t)(((uint32_t)previous[x] + next[x] + 1U) >> 1);
        }
    }
}

static void hdr_apply_color(const int32_t matrix_q10[9], bool diagonal,
                            uint16_t rgb[3])
{
    if (diagonal) {
        for (unsigned channel = 0; channel < 3U; ++channel) {
            int32_t const value =
                ((int32_t)rgb[channel] * matrix_q10[channel * 3U + channel] +
                 512) >> 10;
            rgb[channel] =
                (uint16_t)hdr_clamp_s32(value, 0, HDR_LINEAR_MAX);
        }
        return;
    }
    const uint16_t input_rgb[3] = {rgb[0], rgb[1], rgb[2]};
    uint16_t colored_rgb[3];
    for (unsigned output = 0; output < 3U; ++output) {
        int32_t value = 512;
        for (unsigned channel = 0; channel < 3U; ++channel) {
            value += (int32_t)input_rgb[channel] *
                     matrix_q10[output * 3U + channel];
        }
        colored_rgb[output] =
            (uint16_t)hdr_clamp_s32(value >> 10, 0, HDR_LINEAR_MAX);
    }
    rgb[0] = colored_rgb[0];
    rgb[1] = colored_rgb[1];
    rgb[2] = colored_rgb[2];
}

static void hdr_fill_local_gain_row(const uint16_t *tile_gain,
                                    uint16_t tiles_x, uint16_t tiles_y,
                                    uint16_t width, uint16_t y,
                                    uint16_t *anchors, uint16_t *gain_row)
{
    uint16_t ty0;
    uint16_t fy;
    if (y < HDR_TILE_SIZE / 2U) {
        ty0 = 0;
        fy = 0;
    } else {
        uint16_t shifted = (uint16_t)(y - HDR_TILE_SIZE / 2U);
        ty0 = (uint16_t)(shifted >> HDR_TILE_SHIFT);
        fy = (uint16_t)(shifted & (HDR_TILE_SIZE - 1U));
    }
    if (ty0 >= tiles_y) {
        ty0 = (uint16_t)(tiles_y - 1U);
        fy = 0;
    }
    const uint16_t ty1 = ty0 + 1U < tiles_y ? (uint16_t)(ty0 + 1U) : ty0;
    for (uint16_t tx = 0; tx < tiles_x; ++tx) {
        uint32_t const top = tile_gain[(size_t)ty0 * tiles_x + tx];
        uint32_t const bottom = tile_gain[(size_t)ty1 * tiles_x + tx];
        anchors[tx] = (uint16_t)(
            (top * (HDR_TILE_SIZE - fy) + bottom * fy +
             HDR_TILE_SIZE / 2U) >> HDR_TILE_SHIFT);
    }

    uint16_t x = 0;
    const uint16_t first_center =
        width < HDR_TILE_SIZE / 2U ? width : HDR_TILE_SIZE / 2U;
    for (; x < first_center; ++x) {
        gain_row[x] = anchors[0];
    }
    for (uint16_t tx = 0; tx + 1U < tiles_x && x < width; ++tx) {
        uint32_t const end_candidate =
            HDR_TILE_SIZE / 2U + (uint32_t)(tx + 1U) * HDR_TILE_SIZE;
        const uint16_t end =
            end_candidate < width ? (uint16_t)end_candidate : width;
        int32_t value_q6 = (int32_t)anchors[tx] << HDR_TILE_SHIFT;
        const int32_t delta = (int32_t)anchors[tx + 1U] - anchors[tx];
        for (; x < end; ++x) {
            gain_row[x] = (uint16_t)((value_q6 + HDR_TILE_SIZE / 2U) >>
                                     HDR_TILE_SHIFT);
            value_q6 += delta;
        }
    }
    for (; x < width; ++x) {
        gain_row[x] = anchors[tiles_x - 1U];
    }
}

static uint8_t hdr_srgb8(uint16_t linear_q12)
{
    if (linear_q12 >= 4095U) {
        return 255U;
    }
    const uint16_t index = (uint16_t)(linear_q12 >> 4);
    const uint16_t fraction = (uint16_t)(linear_q12 & 15U);
    const uint16_t a = s_linear_to_srgb[index];
    const uint16_t b = s_linear_to_srgb[index + 1U];
    return (uint8_t)((a * (16U - fraction) + b * fraction + 8U) >> 4);
}

static uint16_t hdr_tone_scale_q12(uint32_t luminance,
                                   uint16_t reference_white)
{
    if (luminance == 0) {
        uint32_t const slope =
            ((uint32_t)1U << 24) / reference_white;
        return hdr_clamp_u16(slope, UINT16_MAX);
    }
    uint32_t const x_q12 =
        ((uint64_t)luminance * 4096U + reference_white / 2U) /
        reference_white;
    uint32_t mapped_q12 =
        (uint32_t)(((uint64_t)x_q12 * (4096U + x_q12 / 16U)) /
                   (4096U + x_q12));
    if (mapped_q12 > 4095U) {
        mapped_q12 = 4095U;
    }
    uint32_t const scale_q12 =
        ((uint64_t)mapped_q12 * 4096U + luminance / 2U) / luminance;
    return hdr_clamp_u16(scale_q12, UINT16_MAX);
}

static void hdr_build_tone_lut(uint16_t *tone_scale_q12,
                               uint16_t reference_white)
{
    for (uint32_t i = 0; i < HDR_TONE_LUT_ENTRIES; ++i) {
        tone_scale_q12[i] = hdr_tone_scale_q12(
            i << HDR_TONE_LUT_SHIFT, reference_white);
    }
}

static void hdr_tone_map(const uint16_t input_rgb[3], uint16_t local_gain_q10,
                         const uint16_t *tone_scale_q12,
                         uint16_t output_linear_q12[3])
{
    uint32_t rgb[3];
    for (unsigned i = 0; i < 3U; ++i) {
        rgb[i] = ((uint32_t)input_rgb[i] * local_gain_q10 + 512U) >> 10;
    }
    uint32_t const luminance = (77U * rgb[0] + 150U * rgb[1] +
                                29U * rgb[2] + 128U) >> 8;
    if (luminance == 0) {
        output_linear_q12[0] = output_linear_q12[1] =
            output_linear_q12[2] = 0;
        return;
    }

    uint32_t const index = luminance >> HDR_TONE_LUT_SHIFT;
    uint32_t const fraction = luminance & ((1U << HDR_TONE_LUT_SHIFT) - 1U);
    uint32_t const scale0 = tone_scale_q12[index];
    uint32_t const scale1 = tone_scale_q12[index + 1U];
    uint32_t const scale_q12 =
        (scale0 * ((1U << HDR_TONE_LUT_SHIFT) - fraction) +
         scale1 * fraction + (1U << (HDR_TONE_LUT_SHIFT - 1U))) >>
        HDR_TONE_LUT_SHIFT;
    for (unsigned channel = 0; channel < 3U; ++channel) {
        uint32_t linear_q12 =
            (rgb[channel] * scale_q12 + 2048U) >> 12;
        if (linear_q12 > 4095U) {
            linear_q12 = 4095U;
        }
        output_linear_q12[channel] = (uint16_t)linear_q12;
    }
}

static void hdr_build_srgb565_lut(uint8_t *srgb5, uint8_t *srgb6)
{
    for (uint16_t linear = 0; linear < 4096U; ++linear) {
        const uint8_t srgb = hdr_srgb8(linear);
        srgb5[linear] = (uint8_t)(srgb >> 3);
        srgb6[linear] = (uint8_t)(srgb >> 2);
    }
}

static bool hdr_config_valid(const uint8_t *frames[HBPROBE_HDR_FRAME_COUNT],
                             size_t frame_bytes,
                             const hbprobe_hdr_config_t *config,
                             const uint8_t *output, size_t output_capacity)
{
    if (frames == NULL || config == NULL || output == NULL ||
        config->width < 4U || config->height < 2U ||
        (config->width & 3U) != 0 || config->black_level >= config->white_level ||
        config->white_level > 1023U ||
        frame_bytes != (size_t)config->width * config->height * 5U / 4U ||
        output_capacity < (size_t)config->width * config->height * 2U) {
        return false;
    }
    for (unsigned i = 0; i < HBPROBE_HDR_FRAME_COUNT; ++i) {
        if (frames[i] == NULL || config->exposure_lines16[i] == 0) {
            return false;
        }
    }
    return true;
}

hbprobe_hdr_result_t hbprobe_hdr_merge_raw10_bggr_rows(
    const uint8_t *frames[HBPROBE_HDR_FRAME_COUNT], size_t frame_bytes,
    const hbprobe_hdr_config_t *config, uint8_t *rgb565,
    size_t rgb565_capacity, uint16_t first_row, uint16_t end_row,
    hbprobe_hdr_stats_t *stats)
{
    if (!hdr_config_valid(frames, frame_bytes, config, rgb565,
                          rgb565_capacity) || first_row >= end_row ||
        end_row > config->height) {
        return HBPROBE_HDR_INVALID_ARGUMENT;
    }
    if (stats != NULL) {
        memset(stats, 0, sizeof(*stats));
    }

    hdr_merge_context_t merge = {
        .width = config->width,
        .height = config->height,
        .black = config->black_level,
        .white = config->white_level,
    };
    const uint32_t reference_exposure = config->exposure_lines16[1];
    for (unsigned i = 0; i < HBPROBE_HDR_FRAME_COUNT; ++i) {
        merge.frame[i] = frames[i];
        merge.exposure_scale_q16[i] =
            (uint32_t)(((uint64_t)reference_exposure << 16) /
                       config->exposure_lines16[i]);
    }
    for (unsigned mask = 1U; mask < (1U << HBPROBE_HDR_FRAME_COUNT); ++mask) {
        uint32_t exposure_sum_q12 = 0;
        for (unsigned i = 0; i < HBPROBE_HDR_FRAME_COUNT; ++i) {
            if ((mask & (1U << i)) != 0) {
                exposure_sum_q12 += (uint32_t)(
                    ((uint64_t)config->exposure_lines16[i] << 12) /
                    reference_exposure);
            }
        }
        merge.merge_scale_q16[mask] =
            (uint32_t)(((uint64_t)4096U << 16) / exposure_sum_q12);
    }

    int32_t color_matrix_q10[9];
    bool color_matrix_diagonal = true;
    for (unsigned output = 0; output < 3U; ++output) {
        for (unsigned input = 0; input < 3U; ++input) {
            int32_t const product =
                (int32_t)config->ccm_q10[output * 3U + input] *
                config->wb_gain_q10[input];
            color_matrix_q10[output * 3U + input] =
                product >= 0 ? (product + 512) >> 10 :
                               -(((-product) + 512) >> 10);
            if (output != input &&
                color_matrix_q10[output * 3U + input] != 0) {
                color_matrix_diagonal = false;
            }
        }
    }

    const uint16_t tiles_x =
        (uint16_t)((config->width + HDR_TILE_SIZE - 1U) >> HDR_TILE_SHIFT);
    const uint16_t tiles_y =
        (uint16_t)((config->height + HDR_TILE_SIZE - 1U) >> HDR_TILE_SHIFT);
    const size_t tile_count = (size_t)tiles_x * tiles_y;
    uint16_t *tile_gain = calloc(tile_count, sizeof(*tile_gain));
    const size_t scratch_u16_count = (size_t)config->width * 4U + tiles_x +
                                     HDR_TONE_LUT_ENTRIES;
    uint8_t *scratch = malloc(scratch_u16_count * sizeof(uint16_t) + 8192U);
    if (tile_gain == NULL || scratch == NULL) {
        free(tile_gain);
        free(scratch);
        return HBPROBE_HDR_NO_MEMORY;
    }
    uint16_t *line_storage = (uint16_t *)scratch;
    uint16_t *local_gain_row =
        line_storage + (size_t)config->width * 3U;
    uint16_t *gain_anchors = local_gain_row + config->width;
    uint16_t *tone_scale_q12 = gain_anchors + tiles_x;
    uint8_t *srgb5 = (uint8_t *)(tone_scale_q12 + HDR_TONE_LUT_ENTRIES);
    uint8_t *srgb6 = srgb5 + 4096U;
    const uint16_t reference_white =
        (uint16_t)(config->white_level - config->black_level);
    hdr_build_tone_lut(tone_scale_q12, reference_white);
    hdr_build_srgb565_lut(srgb5, srgb6);

    uint32_t global_sum = 0;
    uint16_t scene_min = UINT16_MAX;
    uint16_t scene_max = 0;
    for (uint16_t ty = 0; ty < tiles_y; ++ty) {
        for (uint16_t tx = 0; tx < tiles_x; ++tx) {
            uint32_t sum = 0;
            uint32_t count = 0;
            const uint16_t y_end =
                (uint16_t)(((uint32_t)(ty + 1U) * HDR_TILE_SIZE < config->height)
                               ? (uint32_t)(ty + 1U) * HDR_TILE_SIZE
                               : config->height);
            const uint16_t x_end =
                (uint16_t)(((uint32_t)(tx + 1U) * HDR_TILE_SIZE < config->width)
                               ? (uint32_t)(tx + 1U) * HDR_TILE_SIZE
                               : config->width);
            for (uint16_t y = (uint16_t)(ty * HDR_TILE_SIZE + 3U); y < y_end;
                 y = (uint16_t)(y + HDR_TILE_SAMPLE_STEP)) {
                for (uint16_t x = (uint16_t)(tx * HDR_TILE_SIZE + 3U);
                     x < x_end; x = (uint16_t)(x + HDR_TILE_SAMPLE_STEP)) {
                    uint16_t gx = x;
                    if (((gx ^ y) & 1U) == 0) {
                        gx = gx + 1U < config->width ? (uint16_t)(gx + 1U) :
                                                      (uint16_t)(gx - 1U);
                    }
                    uint16_t const value = hdr_merge_pixel(&merge, gx, y);
                    sum += value;
                    count++;
                }
            }
            uint16_t const mean = count == 0 ? 1U : (uint16_t)(sum / count);
            tile_gain[(size_t)ty * tiles_x + tx] = mean;
            global_sum += mean;
            if (mean < scene_min) {
                scene_min = mean;
            }
            if (mean > scene_max) {
                scene_max = mean;
            }
        }
    }
    uint16_t const global_mean =
        tile_count == 0 ? 1U : (uint16_t)(global_sum / tile_count);
    for (size_t i = 0; i < tile_count; ++i) {
        const uint32_t local = tile_gain[i] == 0 ? 1U : tile_gain[i];
        uint32_t gain = hdr_isqrt((uint32_t)(((uint64_t)global_mean << 20) /
                                             local));
        if (gain < HDR_LOCAL_GAIN_MIN_Q10) {
            gain = HDR_LOCAL_GAIN_MIN_Q10;
        } else if (gain > HDR_LOCAL_GAIN_MAX_Q10) {
            gain = HDR_LOCAL_GAIN_MAX_Q10;
        }
        tile_gain[i] = (uint16_t)gain;
    }
    if (config->progress_cb != NULL &&
        !config->progress_cb(config->progress_context, 0, config->height)) {
        free(scratch);
        free(tile_gain);
        return HBPROBE_HDR_ABORTED;
    }

    uint16_t *previous = line_storage;
    uint16_t *current = previous + config->width;
    uint16_t *next = current + config->width;
    const uint16_t previous_y = first_row == 0 ? 0 : (uint16_t)(first_row - 1U);
    const uint16_t next_y = first_row + 1U < config->height ?
                                (uint16_t)(first_row + 1U) : first_row;
    hdr_fill_merged_row(&merge, previous_y, previous);
    hdr_fill_merged_row(&merge, first_row, current);
    hdr_fill_merged_row(&merge, next_y, next);
    for (uint16_t y = first_row; y < end_row; ++y) {
        hdr_fill_local_gain_row(tile_gain, tiles_x, tiles_y, config->width, y,
                                gain_anchors, local_gain_row);
        for (uint16_t x = 0; x < config->width; ++x) {
            uint16_t linear_rgb[3];
            uint16_t display_linear[3];
            hdr_demosaic_bggr(previous, current, next, config->width, x, y,
                              linear_rgb);
            hdr_apply_color(color_matrix_q10, color_matrix_diagonal,
                            linear_rgb);
            hdr_tone_map(linear_rgb, local_gain_row[x], tone_scale_q12,
                         display_linear);
            const uint16_t packed =
                (uint16_t)(((uint16_t)srgb5[display_linear[0]] << 11) |
                           ((uint16_t)srgb6[display_linear[1]] << 5) |
                           srgb5[display_linear[2]]);
            const size_t offset = ((size_t)y * config->width + x) * 2U;
            rgb565[offset] = (uint8_t)packed;
            rgb565[offset + 1U] = (uint8_t)(packed >> 8);
        }
        uint16_t *retired = previous;
        previous = current;
        current = next;
        next = retired;
        uint16_t const source_y =
            y + 2U < config->height ? (uint16_t)(y + 2U) :
                                     (uint16_t)(config->height - 1U);
        hdr_fill_merged_row(&merge, source_y, next);
        if ((((uint32_t)y + 1U) % HDR_PROGRESS_ROW_INTERVAL) == 0U &&
            config->progress_cb != NULL &&
            !config->progress_cb(config->progress_context,
                                 (uint16_t)(y + 1U), config->height)) {
            free(scratch);
            free(tile_gain);
            return HBPROBE_HDR_ABORTED;
        }
    }

    if (stats != NULL) {
        stats->scene_mean = global_mean;
        stats->scene_min = scene_min;
        stats->scene_max = scene_max;
    }
    free(scratch);
    free(tile_gain);
    return HBPROBE_HDR_OK;
}

hbprobe_hdr_result_t hbprobe_hdr_merge_raw10_bggr(
    const uint8_t *frames[HBPROBE_HDR_FRAME_COUNT], size_t frame_bytes,
    const hbprobe_hdr_config_t *config, uint8_t *rgb565,
    size_t rgb565_capacity, hbprobe_hdr_stats_t *stats)
{
    if (config == NULL) {
        return HBPROBE_HDR_INVALID_ARGUMENT;
    }
    return hbprobe_hdr_merge_raw10_bggr_rows(
        frames, frame_bytes, config, rgb565, rgb565_capacity, 0,
        config->height, stats);
}
