#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#define WIDE_PHASE_COUNT 4U
#define WIDE_ROW_BYTES (BENCH_DMA_BLOCK_BYTES / WIDE_PHASE_COUNT)
#define WIDE_IN_WIDTH_PIXELS (WIDE_ROW_BYTES / 2U)
#define WIDE_IN_HEIGHT WIDE_PHASE_COUNT
#define WIDE_OUT_WIDTH WIDE_PHASE_COUNT
#define WIDE_OUT_HEIGHT WIDE_IN_WIDTH_PIXELS
#define WIDE_OUT_STRIDE_BYTES (WIDE_OUT_WIDTH * 2U)
#define WIDE_PAIR2_COUNT (BENCH_PAIR_COUNT / 2U)

static inline BENCH_ALWAYS_INLINE uint64_t load_u64_aligned(const void *ptr)
{
    return *(const uint64_t *)ptr;
}

static inline BENCH_ALWAYS_INLINE void store_u64_aligned(void *ptr,
                                                         uint64_t value)
{
    *(uint64_t *)ptr = value;
}

static void IRAM_ATTR reshape_native_to_mod4_rgb565_wide(const uint8_t *raw,
                                                         uint8_t *wide)
{
    for (uint32_t group = 0U; group < BENCH_GROUP_COUNT; group++) {
        const uint32_t phase = group & (WIDE_PHASE_COUNT - 1U);
        const uint32_t chunk = group >> 2U;
        const uint32_t dst_off = phase * WIDE_ROW_BYTES + chunk * 8U;
        const uint32_t src_off = group * BENCH_PAIR_COUNT;
        store_u64_aligned(wide + dst_off, load_u64_aligned(raw + src_off));
    }
}

static bool verify_mod4_wide_layout(const uint8_t *raw,
                                    const uint8_t *wide,
                                    uint32_t *bad_group,
                                    uint64_t *actual,
                                    uint64_t *expected)
{
    for (uint32_t group = 0U; group < BENCH_GROUP_COUNT; group++) {
        const uint32_t phase = group & (WIDE_PHASE_COUNT - 1U);
        const uint32_t chunk = group >> 2U;
        const uint32_t wide_off = phase * WIDE_ROW_BYTES + chunk * 8U;
        const uint32_t raw_off = group * BENCH_PAIR_COUNT;
        const uint64_t a = load_u64_aligned(wide + wide_off);
        const uint64_t e = load_u64_aligned(raw + raw_off);
        if (a != e) {
            *bad_group = group;
            *actual = a;
            *expected = e;
            return false;
        }
    }
    return true;
}

static bool verify_wide_rgb565_transpose_layout(const uint8_t *raw,
                                                const uint8_t *out,
                                                uint32_t *bad_pair2,
                                                uint32_t *bad_group,
                                                uint16_t *actual,
                                                uint16_t *expected)
{
    for (uint32_t pair2 = 0U; pair2 < WIDE_PAIR2_COUNT; pair2++) {
        for (uint32_t group = 0U; group < BENCH_GROUP_COUNT; group++) {
            const uint32_t phase = group & (WIDE_PHASE_COUNT - 1U);
            const uint32_t chunk = group >> 2U;
            const uint32_t row = chunk * WIDE_PAIR2_COUNT + pair2;
            const uint32_t out_off =
                row * WIDE_OUT_STRIDE_BYTES + phase * 2U;
            const uint32_t in_off = group * BENCH_PAIR_COUNT + pair2 * 2U;
            const uint16_t a =
                (uint16_t)out[out_off] | ((uint16_t)out[out_off + 1U] << 8U);
            const uint16_t e =
                (uint16_t)raw[in_off] | ((uint16_t)raw[in_off + 1U] << 8U);
            if (a != e) {
                *bad_pair2 = pair2;
                *bad_group = group;
                *actual = a;
                *expected = e;
                return false;
            }
        }
    }
    return true;
}

static esp_err_t ppa_rgb565_wide_transpose(ppa_client_handle_t client,
                                           const uint8_t *wide,
                                           uint8_t *out,
                                           ppa_srm_rotation_angle_t rotation,
                                           bool mirror_x,
                                           bool mirror_y,
                                           uint64_t *ppa_us)
{
    ppa_srm_oper_config_t config = {
        .in.buffer = wide,
        .in.pic_w = WIDE_IN_WIDTH_PIXELS,
        .in.pic_h = WIDE_IN_HEIGHT,
        .in.block_w = WIDE_IN_WIDTH_PIXELS,
        .in.block_h = WIDE_IN_HEIGHT,
        .in.block_offset_x = 0,
        .in.block_offset_y = 0,
        .in.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .out.buffer = out,
        .out.buffer_size = BENCH_DMA_BLOCK_BYTES,
        .out.pic_w = WIDE_OUT_WIDTH,
        .out.pic_h = WIDE_OUT_HEIGHT,
        .out.block_offset_x = 0,
        .out.block_offset_y = 0,
        .out.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .rotation_angle = rotation,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .mirror_x = mirror_x,
        .mirror_y = mirror_y,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };

    const int64_t start = esp_timer_get_time();
    const esp_err_t ret = ppa_do_scale_rotate_mirror(client, &config);
    *ppa_us = (uint64_t)(esp_timer_get_time() - start);
    return ret;
}

static esp_err_t ppa_rgb565_probe_wide_transpose(
    const uint8_t *raw,
    const uint8_t *wide,
    uint8_t *out,
    bench_ppa_transpose_result_t *selected)
{
    static const struct {
        ppa_srm_rotation_angle_t rotation;
        bool mirror_x;
        bool mirror_y;
        const char *name;
    } variants[] = {
        {PPA_SRM_ROTATION_ANGLE_270, true, false, "cw_horizontal_mirror"},
        {PPA_SRM_ROTATION_ANGLE_270, false, true, "cw_vertical_mirror"},
        {PPA_SRM_ROTATION_ANGLE_90, true, false, "ccw_horizontal_mirror"},
        {PPA_SRM_ROTATION_ANGLE_90, false, true, "ccw_vertical_mirror"},
    };
    ppa_client_handle_t client = NULL;
    const ppa_client_config_t client_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    esp_err_t ret = ppa_register_client(&client_config, &client);
    if (ret != ESP_OK) {
        return ret;
    }

    memset(selected, 0, sizeof(*selected));
    selected->ret = ESP_FAIL;
    for (uint32_t i = 0U; i < sizeof(variants) / sizeof(variants[0]); i++) {
        uint64_t ppa_us = 0U;
        memset(out, 0, BENCH_DMA_BLOCK_BYTES);
        ret = ppa_rgb565_wide_transpose(client, wide, out,
                                        variants[i].rotation,
                                        variants[i].mirror_x,
                                        variants[i].mirror_y, &ppa_us);

        uint32_t bad_pair2 = 0U;
        uint32_t bad_group = 0U;
        uint16_t actual = 0U;
        uint16_t expected = 0U;
        const bool ok =
            ret == ESP_OK &&
            verify_wide_rgb565_transpose_layout(raw, out, &bad_pair2,
                                                &bad_group, &actual,
                                                &expected);
        printf("ppa_rgb565_wide variant=%s rotation=%s mirror_x=%u"
               " mirror_y=%u ret=0x%x us=%" PRIu64 " verify=%s"
               " bad_pair2=%" PRIu32 " bad_group=%" PRIu32
               " actual=0x%04x expected=0x%04x\n",
               variants[i].name, ppa_rotation_name(variants[i].rotation),
               variants[i].mirror_x, variants[i].mirror_y, (unsigned)ret,
               ppa_us, ok ? "ok" : "fail", bad_pair2, bad_group, actual,
               expected);
        if (ok) {
            selected->valid = true;
            selected->ret = ret;
            selected->rotation = variants[i].rotation;
            selected->mirror_x = variants[i].mirror_x;
            selected->mirror_y = variants[i].mirror_y;
            selected->ppa_us = ppa_us;
            break;
        }
    }

    (void)ppa_unregister_client(client);
    return selected->valid ? ESP_OK : selected->ret;
}

static esp_err_t run_1s_reshape_only(const uint8_t *raw_input_blocks,
                                     uint32_t raw_input_count,
                                     uint8_t *wide,
                                     bench_result_t *result)
{
    if (raw_input_blocks == NULL || raw_input_count == 0U || wide == NULL ||
        result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = "cpu_reshape_u64_mod4_only";

    const uint8_t *last_raw = raw_input_blocks;
    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint8_t *raw =
            raw_input_blocks +
            (frame % raw_input_count) * BENCH_DMA_BLOCK_BYTES;
        reshape_native_to_mod4_rgb565_wide(raw, wide);
        last_raw = raw;
        result->frames++;
        result->loads += BENCH_GROUP_COUNT;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    result->encode_us = result->total_us;
    result->checksum = checksum32(wide, BENCH_DMA_BLOCK_BYTES);

    uint32_t bad_group = 0U;
    uint64_t actual = 0U;
    uint64_t expected = 0U;
    result->verify_failed =
        verify_mod4_wide_layout(last_raw, wide, &bad_group, &actual,
                                &expected) ?
            0U :
            1U;
    if (result->verify_failed != 0U) {
        printf("reshape_verify_failed bad_group=%" PRIu32
               " actual=0x%016" PRIx64 " expected=0x%016" PRIx64 "\n",
               bad_group, actual, expected);
    }
    return ESP_OK;
}

static esp_err_t run_1s_reshape_ppa_blocking(
    ppa_client_handle_t client,
    const bench_ppa_transpose_result_t *ppa_config,
    const uint8_t *raw_input_blocks,
    uint32_t raw_input_count,
    uint8_t *wide,
    uint8_t *out,
    bench_result_t *result)
{
    if (client == NULL || ppa_config == NULL || !ppa_config->valid ||
        raw_input_blocks == NULL || raw_input_count == 0U || wide == NULL ||
        out == NULL || result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = "cpu_reshape_u64_mod4_ppa_blocking";

    const uint8_t *last_raw = raw_input_blocks;
    esp_err_t ret = ESP_OK;
    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint8_t *raw =
            raw_input_blocks +
            (frame % raw_input_count) * BENCH_DMA_BLOCK_BYTES;

        int64_t start = esp_timer_get_time();
        reshape_native_to_mod4_rgb565_wide(raw, wide);
        result->encode_us += (uint64_t)(esp_timer_get_time() - start);

        uint64_t ppa_us = 0U;
        ret = ppa_rgb565_wide_transpose(client, wide, out,
                                        ppa_config->rotation,
                                        ppa_config->mirror_x,
                                        ppa_config->mirror_y, &ppa_us);
        result->ppa_us += ppa_us;
        if (ret != ESP_OK) {
            printf("wide_ppa_frame_failed frame=%" PRIu32 " ret=0x%x\n",
                   frame, (unsigned)ret);
            return ret;
        }

        last_raw = raw;
        result->frames++;
        result->loads += BENCH_GROUP_COUNT;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    result->checksum = checksum32(out, BENCH_DMA_BLOCK_BYTES);

    uint32_t bad_pair2 = 0U;
    uint32_t bad_group = 0U;
    uint16_t actual = 0U;
    uint16_t expected = 0U;
    result->verify_failed =
        verify_wide_rgb565_transpose_layout(last_raw, out, &bad_pair2,
                                            &bad_group, &actual, &expected) ?
            0U :
            1U;
    if (result->verify_failed != 0U) {
        printf("wide_ppa_verify_failed bad_pair2=%" PRIu32
               " bad_group=%" PRIu32 " actual=0x%04x expected=0x%04x\n",
               bad_pair2, bad_group, actual, expected);
    }
    return ESP_OK;
}

static void run_1s_ppa_out_u64_load_only(const uint8_t *out,
                                         bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = "ppa_out_row_u64_load_only";

    uint64_t acc = 0U;
    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        for (uint32_t row = 0U; row < WIDE_OUT_HEIGHT; row++) {
            acc ^= load_u64_aligned(out + row * WIDE_OUT_STRIDE_BYTES);
        }
        result->frames++;
        result->loads += WIDE_OUT_HEIGHT;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->encode_us = result->total_us;
    result->checksum = checksum32(out, BENCH_DMA_BLOCK_BYTES);
    s_sink ^= acc;
}

static void run_1s_ppa_out_u32_load_only(const uint8_t *out,
                                         bench_result_t *result)
{
    memset(result, 0, sizeof(*result));
    result->name = "ppa_out_row_u32_load_only";

    const uint32_t *words = (const uint32_t *)(const void *)out;
    const uint32_t word_count = BENCH_DMA_BLOCK_BYTES / sizeof(uint32_t);
    uint32_t acc = 0U;
    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        for (uint32_t word = 0U; word < word_count; word++) {
            acc ^= words[word];
        }
        result->frames++;
        result->loads += word_count;
        result->bytes_written += BENCH_DMA_BLOCK_BYTES;
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->encode_us = result->total_us;
    result->checksum = checksum32(out, BENCH_DMA_BLOCK_BYTES);
    s_sink ^= acc;
}

void app_main(void)
{
    board_power_init();

    uint8_t *raw_sample_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_DMA_BLOCK_BYTES *
                                    BENCH_RAW_SAMPLE_BLOCK_COUNT,
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_DMA |
                                MALLOC_CAP_8BIT);

    printf("la_encoder_p4_cpu_reshape_ppa_wide duration_us=%u"
           " frame_count=%u block_bytes=%u raw_blocks=%u input_blocks=%u"
           " groups=%u samples=%u wide_in=%ux%u wide_out=%ux%u"
           " wide_row_bytes=%u out_stride=%u speed_opt=1 input=%s"
           " seed=0x%08x route=cpu_reshape_ppa_wide\n",
           (unsigned)BENCH_TEST_DURATION_US, (unsigned)BENCH_TEST_FRAME_COUNT,
           BENCH_DMA_BLOCK_BYTES, BENCH_RAW_SAMPLE_BLOCK_COUNT,
           BENCH_PPA_INPUT_BLOCK_COUNT, BENCH_GROUP_COUNT,
           BENCH_SAMPLE_COUNT, WIDE_IN_WIDTH_PIXELS, WIDE_IN_HEIGHT,
           WIDE_OUT_WIDTH, WIDE_OUT_HEIGHT, WIDE_ROW_BYTES,
           WIDE_OUT_STRIDE_BYTES,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U);
    printf("heap internal_free=%u psram_free=%u psram_largest=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM |
                                                      MALLOC_CAP_8BIT));

    if (raw_sample_blocks == NULL) {
        printf("alloc_failed raw_blocks=%p\n", raw_sample_blocks);
        return;
    }

    uint8_t *raw_input_blocks = raw_sample_blocks;
    uint8_t *wide_block =
        raw_sample_blocks + BENCH_PPA_OUTPUT0_BLOCK_INDEX *
                                BENCH_DMA_BLOCK_BYTES;
    uint8_t *ppa_output =
        raw_sample_blocks + BENCH_PPA_OUTPUT1_BLOCK_INDEX *
                                BENCH_DMA_BLOCK_BYTES;

    for (uint32_t block = 0U; block < BENCH_PPA_INPUT_BLOCK_COUNT; block++) {
        uint8_t *raw = raw_input_blocks + block * BENCH_DMA_BLOCK_BYTES;
        if (BENCH_INPUT_RANDOM) {
            fill_repacked_random16(raw, BENCH_RANDOM_SEED + block * 0x10001U);
        } else {
            fill_repacked_counter16(raw, block * BENCH_SAMPLE_COUNT);
        }
    }

    reshape_native_to_mod4_rgb565_wide(raw_input_blocks, wide_block);
    uint32_t bad_group = 0U;
    uint64_t actual64 = 0U;
    uint64_t expected64 = 0U;
    const bool reshape_ok =
        verify_mod4_wide_layout(raw_input_blocks, wide_block, &bad_group,
                                &actual64, &expected64);
    printf("reshape_probe verify=%s bad_group=%" PRIu32
           " actual=0x%016" PRIx64 " expected=0x%016" PRIx64 "\n",
           reshape_ok ? "ok" : "fail", bad_group, actual64, expected64);
    if (!reshape_ok) {
        heap_caps_free(raw_sample_blocks);
        return;
    }

    bench_ppa_transpose_result_t ppa_config;
    esp_err_t ret =
        ppa_rgb565_probe_wide_transpose(raw_input_blocks, wide_block,
                                        ppa_output, &ppa_config);
    printf("ppa_rgb565_wide_selected ret=0x%x valid=%u rotation=%s"
           " mirror_x=%u mirror_y=%u ppa_us=%" PRIu64 "\n",
           (unsigned)ret, ppa_config.valid,
           ppa_rotation_name(ppa_config.rotation), ppa_config.mirror_x,
           ppa_config.mirror_y, ppa_config.ppa_us);
    if (ret != ESP_OK || !ppa_config.valid) {
        printf("ppa_rgb565_wide_failed\n");
        heap_caps_free(raw_sample_blocks);
        return;
    }

    ppa_client_handle_t ppa_client = NULL;
    const ppa_client_config_t ppa_client_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    ret = ppa_register_client(&ppa_client_config, &ppa_client);
    if (ret != ESP_OK) {
        printf("ppa_register_failed err=0x%x\n", (unsigned)ret);
        heap_caps_free(raw_sample_blocks);
        return;
    }

    bench_result_t reshape_result;
    ret = run_1s_reshape_only(raw_input_blocks, BENCH_PPA_INPUT_BLOCK_COUNT,
                              wide_block, &reshape_result);
    printf("run_done name=cpu_reshape_u64_mod4_only err=0x%x\n",
           (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&reshape_result);
    }

    bench_result_t ppa_result;
    ret = run_1s_reshape_ppa_blocking(
        ppa_client, &ppa_config, raw_input_blocks, BENCH_PPA_INPUT_BLOCK_COUNT,
        wide_block, ppa_output, &ppa_result);
    printf("run_done name=cpu_reshape_u64_mod4_ppa_blocking err=0x%x\n",
           (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&ppa_result);
    }

    bench_result_t u64_load_result;
    run_1s_ppa_out_u64_load_only(ppa_output, &u64_load_result);
    print_result(&u64_load_result);

    bench_result_t u32_load_result;
    run_1s_ppa_out_u32_load_only(ppa_output, &u32_load_result);
    print_result(&u32_load_result);

    printf("complete=%s reshape_verify=%" PRIu32 " ppa_verify=%" PRIu32
           " sink=0x%016" PRIx64 "\n",
           (ret == ESP_OK && reshape_result.verify_failed == 0U &&
            ppa_result.verify_failed == 0U) ?
               "ok" :
               "fail",
           reshape_result.verify_failed, ppa_result.verify_failed, s_sink);

    (void)ppa_unregister_client(ppa_client);
    heap_caps_free(raw_sample_blocks);
}
