#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PWS_TEST_HEIGHT 16U
#define PWS_SAME_BYTES_ROW_BYTES 4032U
#define PWS_SAME_PIXELS_WIDTH_PX 2016U
#define PWS_MAX_BYTES \
    (PWS_SAME_PIXELS_WIDTH_PX * PWS_TEST_HEIGHT * 4U)

typedef struct {
    const char *suite;
    const char *note;
    const char *mode_name;
    ppa_srm_color_mode_t color_mode;
    uint32_t bytes_per_pixel;
    uint32_t width_px;
    uint32_t height;
} ppa_color_case_t;

typedef struct {
    bool valid;
    ppa_srm_rotation_angle_t rotation;
    bool mirror_x;
    bool mirror_y;
    const char *name;
} ppa_variant_t;

static const ppa_color_case_t s_cases[] = {
    {"same_bytes", "same_bytes_rgb565_32256px_64512B", "RGB565",
     PPA_SRM_COLOR_MODE_RGB565, 2U, 2016U, PWS_TEST_HEIGHT},
    {"same_bytes", "same_bytes_rgb888_21504px_64512B", "RGB888",
     PPA_SRM_COLOR_MODE_RGB888, 3U, 1344U, PWS_TEST_HEIGHT},
    {"same_bytes", "same_bytes_argb8888_16128px_64512B", "ARGB8888",
     PPA_SRM_COLOR_MODE_ARGB8888, 4U, 1008U, PWS_TEST_HEIGHT},
    {"same_pixels", "same_pixels_rgb565_32256px_64512B", "RGB565",
     PPA_SRM_COLOR_MODE_RGB565, 2U, PWS_SAME_PIXELS_WIDTH_PX,
     PWS_TEST_HEIGHT},
    {"same_pixels", "same_pixels_rgb888_32256px_96768B", "RGB888",
     PPA_SRM_COLOR_MODE_RGB888, 3U, PWS_SAME_PIXELS_WIDTH_PX,
     PWS_TEST_HEIGHT},
    {"same_pixels", "same_pixels_argb8888_32256px_129024B", "ARGB8888",
     PPA_SRM_COLOR_MODE_ARGB8888, 4U, PWS_SAME_PIXELS_WIDTH_PX,
     PWS_TEST_HEIGHT},
};

static const ppa_variant_t s_variants[] = {
    {true, PPA_SRM_ROTATION_ANGLE_270, true, false, "cw_horizontal_mirror"},
    {true, PPA_SRM_ROTATION_ANGLE_270, false, true, "cw_vertical_mirror"},
    {true, PPA_SRM_ROTATION_ANGLE_90, true, false, "ccw_horizontal_mirror"},
    {true, PPA_SRM_ROTATION_ANGLE_90, false, true, "ccw_vertical_mirror"},
};

static uint32_t avg_milli_us(uint64_t total_us, uint32_t frames)
{
    if (frames == 0U) {
        return 0U;
    }
    return (uint32_t)((total_us * 1000ULL + frames / 2U) / frames);
}

static uint32_t align_up_u32(uint32_t value, uint32_t align)
{
    return (value + align - 1U) & ~(align - 1U);
}

static void fill_case_input(uint8_t *input, uint32_t len, uint32_t seed)
{
    uint32_t x = seed;
    for (uint32_t i = 0U; i < len; i++) {
        x = x * 1664525U + 1013904223U;
        input[i] = (uint8_t)(x >> 24U);
    }
}

static bool verify_pixel_transpose(const uint8_t *input,
                                   const uint8_t *output,
                                   uint32_t in_w,
                                   uint32_t in_h,
                                   uint32_t bpp,
                                   uint32_t *bad_x,
                                   uint32_t *bad_y,
                                   uint32_t *bad_byte,
                                   uint8_t *actual,
                                   uint8_t *expected)
{
    for (uint32_t y = 0U; y < in_h; y++) {
        for (uint32_t x = 0U; x < in_w; x++) {
            const uint32_t in_off = (y * in_w + x) * bpp;
            const uint32_t out_off = (x * in_h + y) * bpp;
            for (uint32_t byte = 0U; byte < bpp; byte++) {
                const uint8_t e = input[in_off + byte];
                const uint8_t a = output[out_off + byte];
                if (a != e) {
                    *bad_x = x;
                    *bad_y = y;
                    *bad_byte = byte;
                    *actual = a;
                    *expected = e;
                    return false;
                }
            }
        }
    }
    return true;
}

static esp_err_t ppa_color_transpose_blocking(
    ppa_client_handle_t client,
    const uint8_t *input,
    uint8_t *output,
    const ppa_color_case_t *case_config,
    const ppa_variant_t *variant,
    uint64_t *ppa_us)
{
    const uint32_t image_bytes = case_config->width_px *
                                 case_config->height *
                                 case_config->bytes_per_pixel;
    const uint32_t out_buffer_size =
        align_up_u32(image_bytes, BENCH_CACHE_LINE_SIZE);
    ppa_srm_oper_config_t config = {
        .in.buffer = input,
        .in.pic_w = case_config->width_px,
        .in.pic_h = case_config->height,
        .in.block_w = case_config->width_px,
        .in.block_h = case_config->height,
        .in.block_offset_x = 0,
        .in.block_offset_y = 0,
        .in.srm_cm = case_config->color_mode,
        .out.buffer = output,
        .out.buffer_size = out_buffer_size,
        .out.pic_w = case_config->height,
        .out.pic_h = case_config->width_px,
        .out.block_offset_x = 0,
        .out.block_offset_y = 0,
        .out.srm_cm = case_config->color_mode,
        .rotation_angle = variant->rotation,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .mirror_x = variant->mirror_x,
        .mirror_y = variant->mirror_y,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };

    const int64_t start = esp_timer_get_time();
    const esp_err_t ret = ppa_do_scale_rotate_mirror(client, &config);
    *ppa_us = (uint64_t)(esp_timer_get_time() - start);
    return ret;
}

static esp_err_t probe_variant(ppa_client_handle_t client,
                               const uint8_t *input,
                               uint8_t *output,
                               const ppa_color_case_t *case_config,
                               ppa_variant_t *selected)
{
    memset(selected, 0, sizeof(*selected));
    const uint32_t image_bytes = case_config->width_px *
                                 case_config->height *
                                 case_config->bytes_per_pixel;
    for (uint32_t i = 0U; i < sizeof(s_variants) / sizeof(s_variants[0]);
         i++) {
        uint64_t ppa_us = 0U;
        memset(output, 0, align_up_u32(image_bytes, BENCH_CACHE_LINE_SIZE));
        const esp_err_t ret = ppa_color_transpose_blocking(
            client, input, output, case_config, &s_variants[i], &ppa_us);

        uint32_t bad_x = 0U;
        uint32_t bad_y = 0U;
        uint32_t bad_byte = 0U;
        uint8_t actual = 0U;
        uint8_t expected = 0U;
        const bool ok =
            ret == ESP_OK &&
            verify_pixel_transpose(input, output, case_config->width_px,
                                   case_config->height,
                                   case_config->bytes_per_pixel, &bad_x,
                                   &bad_y, &bad_byte, &actual, &expected);
        printf("ppa_color_probe suite=%s mode=%s width_px=%" PRIu32
               " height=%" PRIu32 " bytes=%" PRIu32
               " variant=%s rotation=%s mirror_x=%u mirror_y=%u"
               " ret=0x%x us=%" PRIu64 " verify=%s"
               " bad_x=%" PRIu32 " bad_y=%" PRIu32
               " bad_byte=%" PRIu32 " actual=0x%02x expected=0x%02x\n",
               case_config->suite, case_config->mode_name,
               case_config->width_px, case_config->height, image_bytes,
               s_variants[i].name, ppa_rotation_name(s_variants[i].rotation),
               s_variants[i].mirror_x, s_variants[i].mirror_y,
               (unsigned)ret, ppa_us, ok ? "ok" : "fail", bad_x, bad_y,
               bad_byte, actual, expected);
        if (ok) {
            *selected = s_variants[i];
            return ESP_OK;
        }
    }
    return ESP_FAIL;
}

static esp_err_t run_color_case(ppa_client_handle_t client,
                                const ppa_color_case_t *case_config,
                                uint8_t *input,
                                uint8_t *output,
                                bench_result_t *result)
{
    const uint32_t pixels = case_config->width_px * case_config->height;
    const uint32_t image_bytes = pixels * case_config->bytes_per_pixel;
    const uint32_t row_bytes =
        case_config->width_px * case_config->bytes_per_pixel;
    const uint32_t out_row_bytes =
        case_config->height * case_config->bytes_per_pixel;
    fill_case_input(input, image_bytes,
                    BENCH_RANDOM_SEED ^ pixels ^ image_bytes ^
                        case_config->bytes_per_pixel);

    ppa_variant_t variant = {0};
    esp_err_t ret = probe_variant(client, input, output, case_config,
                                  &variant);
    if (ret != ESP_OK) {
        printf("ppa_color_case_failed suite=%s mode=%s note=%s reason=probe\n",
               case_config->suite, case_config->mode_name,
               case_config->note);
        return ret;
    }

    memset(result, 0, sizeof(*result));
    result->name = case_config->note;
    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        uint64_t ppa_us = 0U;
        ret = ppa_color_transpose_blocking(client, input, output, case_config,
                                           &variant, &ppa_us);
        if (ret != ESP_OK) {
            printf("ppa_color_frame_failed suite=%s mode=%s frame=%" PRIu32
                   " ret=0x%x\n",
                   case_config->suite, case_config->mode_name, frame,
                   (unsigned)ret);
            return ret;
        }
        result->ppa_us += ppa_us;
        result->frames++;
        s_sink ^= ppa_us << (frame & 31U);
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->checksum = checksum32(output, image_bytes);

    uint32_t bad_x = 0U;
    uint32_t bad_y = 0U;
    uint32_t bad_byte = 0U;
    uint8_t actual = 0U;
    uint8_t expected = 0U;
    result->verify_failed =
        verify_pixel_transpose(input, output, case_config->width_px,
                               case_config->height,
                               case_config->bytes_per_pixel, &bad_x, &bad_y,
                               &bad_byte, &actual, &expected) ?
            0U :
            1U;

    printf("ppa_color_result suite=%s mode=%s note=%s width_px=%" PRIu32
           " height=%" PRIu32 " out=%" PRIu32 "x%" PRIu32
           " bpp=%" PRIu32 " pixels=%" PRIu32
           " image_bytes=%" PRIu32 " total_io_bytes=%" PRIu32
           " row_bytes=%" PRIu32 " out_row_bytes=%" PRIu32
           " rotation=%s mirror_x=%u mirror_y=%u"
           " frames=%" PRIu32 " total_us=%" PRIu64 " ppa_us=%" PRIu64
           " avg_total_milli=%" PRIu32 " avg_ppa_milli=%" PRIu32
           " checksum=0x%08" PRIx32 " verify=%s"
           " bad_x=%" PRIu32 " bad_y=%" PRIu32
           " bad_byte=%" PRIu32 " actual=0x%02x expected=0x%02x\n",
           case_config->suite, case_config->mode_name, case_config->note,
           case_config->width_px, case_config->height, case_config->height,
           case_config->width_px, case_config->bytes_per_pixel, pixels,
           image_bytes, image_bytes * 2U, row_bytes, out_row_bytes,
           ppa_rotation_name(variant.rotation), variant.mirror_x,
           variant.mirror_y, result->frames, result->total_us,
           result->ppa_us, avg_milli_us(result->total_us, result->frames),
           avg_milli_us(result->ppa_us, result->frames), result->checksum,
           result->verify_failed == 0U ? "ok" : "fail", bad_x, bad_y,
           bad_byte, actual, expected);

    return result->verify_failed == 0U ? ESP_OK : ESP_FAIL;
}

void app_main(void)
{
    board_power_init();

    uint8_t *input = heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                             PWS_MAX_BYTES,
                                             MALLOC_CAP_INTERNAL |
                                                 MALLOC_CAP_DMA |
                                                 MALLOC_CAP_8BIT);
    uint8_t *output = heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                              PWS_MAX_BYTES,
                                              MALLOC_CAP_INTERNAL |
                                                  MALLOC_CAP_DMA |
                                                  MALLOC_CAP_8BIT);

    printf("la_encoder_p4_ppa_color_limit duration_us=%u frame_count=%u"
           " test_height=%u same_bytes_row_bytes=%u same_pixels_width=%u"
           " max_bytes=%u cases=%u route=ppa_color_limit\n",
           (unsigned)BENCH_TEST_DURATION_US, (unsigned)BENCH_TEST_FRAME_COUNT,
           PWS_TEST_HEIGHT, PWS_SAME_BYTES_ROW_BYTES,
           PWS_SAME_PIXELS_WIDTH_PX, PWS_MAX_BYTES,
           (unsigned)(sizeof(s_cases) / sizeof(s_cases[0])));
    printf("heap internal_free=%u psram_free=%u psram_largest=%u"
           " input=%p output=%p\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM |
                                                      MALLOC_CAP_8BIT),
           input, output);

    if (input == NULL || output == NULL) {
        printf("alloc_failed input=%p output=%p max_bytes=%u\n",
               input, output, PWS_MAX_BYTES);
        heap_caps_free(output);
        heap_caps_free(input);
        return;
    }

    ppa_client_handle_t ppa_client = NULL;
    const ppa_client_config_t client_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    esp_err_t ret = ppa_register_client(&client_config, &ppa_client);
    if (ret != ESP_OK) {
        printf("ppa_register_failed err=0x%x\n", (unsigned)ret);
        heap_caps_free(output);
        heap_caps_free(input);
        return;
    }

    uint32_t failures = 0U;
    for (uint32_t i = 0U; i < sizeof(s_cases) / sizeof(s_cases[0]); i++) {
        bench_result_t result;
        ret = run_color_case(ppa_client, &s_cases[i], input, output, &result);
        if (ret != ESP_OK) {
            failures++;
        }
        vTaskDelay(1);
    }

    printf("ppa_color_limit_complete failures=%" PRIu32
           " sink=0x%016" PRIx64 "\n",
           failures, s_sink);

    (void)ppa_unregister_client(ppa_client);
    heap_caps_free(output);
    heap_caps_free(input);
}
