#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "bench_common.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

/*
 * ESP32-P4 v1.x does not support the Gray8 PPA path needed by the target
 * layout. This benchmark therefore uses RGB565 PPA for the same folded
 * geometry, then measures the encoder against a CPU-built buffer that has the
 * byte order expected from future Gray8 PPA-capable silicon.
 *
 * Native BitScrambler output is an 8-byte-wide matrix:
 *   M[pair, group] = raw[group * 8 + pair]
 *
 * Folded Gray8 input target, with PC_FOLD vertical blocks moved sideways:
 *   folded[y, seg * 8 + pair] = M[pair, seg * PC_SEGMENT_GROUP_COUNT + y]
 *
 * Future Gray8 PPA output target after transpose:
 *   gray8_out[seg * 8 + pair, y] =
 *       M[pair, seg * PC_SEGMENT_GROUP_COUNT + y]
 *
 * Encoder reads each logical pair stream as PC_FOLD direct contiguous row
 * segments. It does not gather bytes across rows or lanes.
 */
#define PC_FOLD 252U
#define PC_SEGMENT_GROUP_COUNT (BENCH_GROUP_COUNT / PC_FOLD)
#define PC_GRAY8_IN_WIDTH_BYTES (BENCH_GROUP_BYTES * PC_FOLD)
#define PC_GRAY8_IN_HEIGHT PC_SEGMENT_GROUP_COUNT
#define PC_RGB565_IN_WIDTH_PIXELS (PC_GRAY8_IN_WIDTH_BYTES / 2U)
#define PC_RGB565_IN_HEIGHT PC_GRAY8_IN_HEIGHT
#define PC_RGB565_OUT_WIDTH PC_RGB565_IN_HEIGHT
#define PC_RGB565_OUT_HEIGHT PC_RGB565_IN_WIDTH_PIXELS
#define PC_RGB565_OUT_STRIDE_BYTES (PC_RGB565_OUT_WIDTH * 2U)
#define PC_GRAY8_OUT_WIDTH PC_SEGMENT_GROUP_COUNT
#define PC_GRAY8_OUT_HEIGHT (BENCH_PAIR_COUNT * PC_FOLD)
#define PC_GRAY8_OUT_STRIDE_BYTES PC_GRAY8_OUT_WIDTH
#define PC_U64_WORDS_PER_SEGMENT (PC_SEGMENT_GROUP_COUNT / 8U)
#define PC_U64_WORD_COUNT (BENCH_GROUP_COUNT / 8U)
#define PC_U32_WORDS_PER_SEGMENT (PC_SEGMENT_GROUP_COUNT / 4U)
#define PC_U32_WORD_COUNT (BENCH_GROUP_COUNT / 4U)
#define PC_STREAM_COUNT BENCH_PAIR_COUNT
#define PC_FRAME_HEADER_BYTES 48U
#define PC_STREAM_HEADER_BYTES 12U
#define PC_ASSUMED_GRAY8_BLOCK_COUNT 1U
#define PC_FRAME_FLAG_ASSUMED_GRAY8_FOLDED 0x00008000U
#define PC_FRAME_FLAG_U32_UNIT 0x00002000U
#define PC_FRAME_FLAG_U64_UNIT 0x00004000U

#if (BENCH_GROUP_COUNT % PC_FOLD) != 0
#error "PC_FOLD must evenly divide BENCH_GROUP_COUNT"
#endif

#if (PC_SEGMENT_GROUP_COUNT % 8U) != 0
#error "PC_SEGMENT_GROUP_COUNT must allow direct u64 row loads"
#endif

static inline BENCH_ALWAYS_INLINE uint32_t load_u32_direct(const void *ptr)
{
    return *(const uint32_t *)ptr;
}

static inline BENCH_ALWAYS_INLINE uint64_t load_u64_direct(const void *ptr)
{
    return *(const uint64_t *)ptr;
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE void put_u16_local(uint8_t *dst,
                                                               uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE void put_u32_local(uint8_t *dst,
                                                               uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8U);
    dst[2] = (uint8_t)(value >> 16U);
    dst[3] = (uint8_t)(value >> 24U);
}

static inline IRAM_ATTR BENCH_ALWAYS_INLINE void put_u64_local(uint8_t *dst,
                                                               uint64_t value)
{
    put_u32_local(dst, (uint32_t)value);
    put_u32_local(dst + 4U, (uint32_t)(value >> 32U));
}

static void IRAM_ATTR build_folded_rgb565_input_from_native(
    const uint8_t *raw,
    uint8_t *folded)
{
    for (uint32_t group = 0U; group < BENCH_GROUP_COUNT; group++) {
        const uint32_t seg = group / PC_SEGMENT_GROUP_COUNT;
        const uint32_t y = group - seg * PC_SEGMENT_GROUP_COUNT;
        const uint32_t dst_off = y * PC_GRAY8_IN_WIDTH_BYTES +
                                 seg * BENCH_GROUP_BYTES;
        const uint32_t src_off = group * BENCH_GROUP_BYTES;
        *(uint64_t *)(void *)(folded + dst_off) =
            *(const uint64_t *)(const void *)(raw + src_off);
    }
}

static void IRAM_ATTR build_assumed_gray8_output_from_native(
    const uint8_t *raw,
    uint8_t *gray8_out)
{
    for (uint32_t seg = 0U; seg < PC_FOLD; seg++) {
        for (uint32_t y = 0U; y < PC_SEGMENT_GROUP_COUNT; y++) {
            const uint32_t group = seg * PC_SEGMENT_GROUP_COUNT + y;
            const uint8_t *src = raw + group * BENCH_GROUP_BYTES;
            for (uint32_t pair = 0U; pair < BENCH_PAIR_COUNT; pair++) {
                gray8_out[(seg * BENCH_PAIR_COUNT + pair) *
                              PC_GRAY8_OUT_STRIDE_BYTES +
                          y] = src[pair];
            }
        }
    }
}

static bool verify_folded_rgb565_input_layout(const uint8_t *raw,
                                              const uint8_t *folded,
                                              uint32_t *bad_group,
                                              uint64_t *actual,
                                              uint64_t *expected)
{
    for (uint32_t group = 0U; group < BENCH_GROUP_COUNT; group++) {
        const uint32_t seg = group / PC_SEGMENT_GROUP_COUNT;
        const uint32_t y = group - seg * PC_SEGMENT_GROUP_COUNT;
        const uint32_t folded_off =
            y * PC_GRAY8_IN_WIDTH_BYTES + seg * BENCH_GROUP_BYTES;
        const uint32_t raw_off = group * BENCH_GROUP_BYTES;
        const uint64_t a = load_u64_direct(folded + folded_off);
        const uint64_t e = load_u64_direct(raw + raw_off);
        if (a != e) {
            *bad_group = group;
            *actual = a;
            *expected = e;
            return false;
        }
    }
    return true;
}

static bool verify_assumed_gray8_output_layout(const uint8_t *raw,
                                               const uint8_t *gray8_out,
                                               uint32_t *bad_seg,
                                               uint32_t *bad_pair,
                                               uint32_t *bad_y,
                                               uint8_t *actual,
                                               uint8_t *expected)
{
    for (uint32_t seg = 0U; seg < PC_FOLD; seg++) {
        for (uint32_t pair = 0U; pair < BENCH_PAIR_COUNT; pair++) {
            const uint8_t *row =
                gray8_out + (seg * BENCH_PAIR_COUNT + pair) *
                                PC_GRAY8_OUT_STRIDE_BYTES;
            for (uint32_t y = 0U; y < PC_SEGMENT_GROUP_COUNT; y++) {
                const uint32_t group = seg * PC_SEGMENT_GROUP_COUNT + y;
                const uint8_t a = row[y];
                const uint8_t e = raw[group * BENCH_GROUP_BYTES + pair];
                if (a != e) {
                    *bad_seg = seg;
                    *bad_pair = pair;
                    *bad_y = y;
                    *actual = a;
                    *expected = e;
                    return false;
                }
            }
        }
    }
    return true;
}

static bool verify_rgb565_folded_transpose_layout(const uint8_t *raw,
                                                  const uint8_t *out,
                                                  uint32_t *bad_seg,
                                                  uint32_t *bad_pair2,
                                                  uint32_t *bad_y,
                                                  uint16_t *actual,
                                                  uint16_t *expected)
{
    for (uint32_t seg = 0U; seg < PC_FOLD; seg++) {
        for (uint32_t pair2 = 0U; pair2 < BENCH_RGB565_PAIR2_COUNT; pair2++) {
            const uint32_t row = seg * BENCH_RGB565_PAIR2_COUNT + pair2;
            for (uint32_t y = 0U; y < PC_SEGMENT_GROUP_COUNT; y++) {
                const uint32_t group = seg * PC_SEGMENT_GROUP_COUNT + y;
                const uint32_t out_off =
                    row * PC_RGB565_OUT_STRIDE_BYTES + y * 2U;
                const uint32_t in_off =
                    group * BENCH_GROUP_BYTES + pair2 * 2U;
                const uint16_t a =
                    (uint16_t)out[out_off] |
                    ((uint16_t)out[out_off + 1U] << 8U);
                const uint16_t e =
                    (uint16_t)raw[in_off] |
                    ((uint16_t)raw[in_off + 1U] << 8U);
                if (a != e) {
                    *bad_seg = seg;
                    *bad_pair2 = pair2;
                    *bad_y = y;
                    *actual = a;
                    *expected = e;
                    return false;
                }
            }
        }
    }
    return true;
}

static esp_err_t ppa_rgb565_folded_transpose(
    ppa_client_handle_t client,
    const uint8_t *folded,
    uint8_t *out,
    const bench_ppa_transpose_result_t *ppa_config,
    uint64_t *ppa_us)
{
    if (client == NULL || folded == NULL || out == NULL ||
        ppa_config == NULL || !ppa_config->valid || ppa_us == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ppa_srm_oper_config_t config = {
        .in.buffer = folded,
        .in.pic_w = PC_RGB565_IN_WIDTH_PIXELS,
        .in.pic_h = PC_RGB565_IN_HEIGHT,
        .in.block_w = PC_RGB565_IN_WIDTH_PIXELS,
        .in.block_h = PC_RGB565_IN_HEIGHT,
        .in.block_offset_x = 0,
        .in.block_offset_y = 0,
        .in.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .out.buffer = out,
        .out.buffer_size = BENCH_DMA_BLOCK_BYTES,
        .out.pic_w = PC_RGB565_OUT_WIDTH,
        .out.pic_h = PC_RGB565_OUT_HEIGHT,
        .out.block_offset_x = 0,
        .out.block_offset_y = 0,
        .out.srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        .rotation_angle = ppa_config->rotation,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .mirror_x = ppa_config->mirror_x,
        .mirror_y = ppa_config->mirror_y,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };

    const int64_t start = esp_timer_get_time();
    const esp_err_t ret = ppa_do_scale_rotate_mirror(client, &config);
    *ppa_us = (uint64_t)(esp_timer_get_time() - start);
    return ret;
}

static esp_err_t ppa_rgb565_probe_folded_transpose(
    const uint8_t *raw,
    const uint8_t *folded,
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
        bench_ppa_transpose_result_t config = {
            .valid = true,
            .ret = ESP_OK,
            .rotation = variants[i].rotation,
            .mirror_x = variants[i].mirror_x,
            .mirror_y = variants[i].mirror_y,
        };
        uint64_t ppa_us = 0U;
        memset(out, 0, BENCH_DMA_BLOCK_BYTES);
        ret = ppa_rgb565_folded_transpose(client, folded, out, &config,
                                          &ppa_us);

        uint32_t bad_seg = 0U;
        uint32_t bad_pair2 = 0U;
        uint32_t bad_y = 0U;
        uint16_t actual = 0U;
        uint16_t expected = 0U;
        const bool ok =
            ret == ESP_OK &&
            verify_rgb565_folded_transpose_layout(
                raw, out, &bad_seg, &bad_pair2, &bad_y, &actual, &expected);
        printf("ppa_rgb565_folded variant=%s rotation=%s mirror_x=%u"
               " mirror_y=%u ret=0x%x us=%" PRIu64 " verify=%s"
               " bad_seg=%" PRIu32 " bad_pair2=%" PRIu32
               " bad_y=%" PRIu32 " actual=0x%04x expected=0x%04x\n",
               variants[i].name, ppa_rotation_name(variants[i].rotation),
               variants[i].mirror_x, variants[i].mirror_y, (unsigned)ret,
               ppa_us, ok ? "ok" : "fail", bad_seg, bad_pair2, bad_y,
               actual, expected);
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

static inline BENCH_ALWAYS_INLINE const uint8_t *gray8_u64_word_ptr(
    const uint8_t *gray8_out,
    uint32_t pair,
    uint32_t word)
{
    const uint32_t seg = word / PC_U64_WORDS_PER_SEGMENT;
    const uint32_t word_in_seg = word - seg * PC_U64_WORDS_PER_SEGMENT;
    return gray8_out +
           (seg * BENCH_PAIR_COUNT + pair) * PC_GRAY8_OUT_STRIDE_BYTES +
           word_in_seg * 8U;
}

static inline BENCH_ALWAYS_INLINE const uint8_t *gray8_u32_word_ptr(
    const uint8_t *gray8_out,
    uint32_t pair,
    uint32_t word)
{
    const uint32_t seg = word / PC_U32_WORDS_PER_SEGMENT;
    const uint32_t word_in_seg = word - seg * PC_U32_WORDS_PER_SEGMENT;
    return gray8_out +
           (seg * BENCH_PAIR_COUNT + pair) * PC_GRAY8_OUT_STRIDE_BYTES +
           word_in_seg * 4U;
}

static bool IRAM_ATTR emit_u64_token_mixed_gray8(
    const uint8_t *gray8_out,
    uint32_t pair,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    uint32_t *token_count,
    bool *has_raw,
    bool *has_run,
    uint64_t *loads)
{
    uint32_t offset = 0U;
    uint32_t word = 0U;
    uint32_t tokens = 0U;
    uint64_t local_loads = 0U;
    bool local_raw = false;
    bool local_run = false;

    while (word < PC_U64_WORD_COUNT) {
        const uint64_t current =
            load_u64_direct(gray8_u64_word_ptr(gray8_out, pair, word));
        uint32_t run = 1U;
        local_loads++;

        while (word + run < PC_U64_WORD_COUNT &&
               run < BENCH_TOKEN_LEN_MASK) {
            const uint64_t next = load_u64_direct(
                gray8_u64_word_ptr(gray8_out, pair, word + run));
            local_loads++;
            if (next != current) {
                break;
            }
            run++;
        }

        if (run >= 2U) {
            if (offset + 10U > capacity) {
                return false;
            }
            put_u16_local(dst + offset,
                          (uint16_t)(BENCH_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u64_local(dst + offset, current);
            offset += 8U;
            tokens++;
            local_run = true;
            word += run;
            continue;
        }

        const uint32_t header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        tokens++;
        local_raw = true;

        while (word < PC_U64_WORD_COUNT && raw_len < BENCH_TOKEN_LEN_MASK) {
            const uint64_t value =
                load_u64_direct(gray8_u64_word_ptr(gray8_out, pair, word));
            local_loads++;
            if (word + 1U < PC_U64_WORD_COUNT) {
                const uint64_t next = load_u64_direct(
                    gray8_u64_word_ptr(gray8_out, pair, word + 1U));
                local_loads++;
                if (next == value) {
                    break;
                }
            }
            if (offset + 8U > capacity) {
                return false;
            }
            put_u64_local(dst + offset, value);
            offset += 8U;
            raw_len++;
            word++;
        }
        put_u16_local(dst + header, (uint16_t)raw_len);
    }

    *encoded_len = offset;
    *token_count = tokens;
    *has_raw = local_raw;
    *has_run = local_run;
    *loads += local_loads;
    return offset != 0U;
}

static bool IRAM_ATTR emit_u32_token_mixed_gray8(
    const uint8_t *gray8_out,
    uint32_t pair,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    uint32_t *token_count,
    bool *has_raw,
    bool *has_run,
    uint64_t *loads)
{
    uint32_t offset = 0U;
    uint32_t word = 0U;
    uint32_t tokens = 0U;
    uint64_t local_loads = 0U;
    bool local_raw = false;
    bool local_run = false;

    while (word < PC_U32_WORD_COUNT) {
        const uint32_t current =
            load_u32_direct(gray8_u32_word_ptr(gray8_out, pair, word));
        uint32_t run = 1U;
        local_loads++;

        while (word + run < PC_U32_WORD_COUNT &&
               run < BENCH_TOKEN_LEN_MASK) {
            const uint32_t next = load_u32_direct(
                gray8_u32_word_ptr(gray8_out, pair, word + run));
            local_loads++;
            if (next != current) {
                break;
            }
            run++;
        }

        if (run >= 2U) {
            if (offset + 6U > capacity) {
                return false;
            }
            put_u16_local(dst + offset,
                          (uint16_t)(BENCH_TOKEN_RUN_FLAG | run));
            offset += 2U;
            put_u32_local(dst + offset, current);
            offset += 4U;
            tokens++;
            local_run = true;
            word += run;
            continue;
        }

        const uint32_t header = offset;
        uint32_t raw_len = 0U;
        if (offset + 2U > capacity) {
            return false;
        }
        offset += 2U;
        tokens++;
        local_raw = true;

        while (word < PC_U32_WORD_COUNT && raw_len < BENCH_TOKEN_LEN_MASK) {
            const uint32_t value =
                load_u32_direct(gray8_u32_word_ptr(gray8_out, pair, word));
            local_loads++;
            if (word + 1U < PC_U32_WORD_COUNT) {
                const uint32_t next = load_u32_direct(
                    gray8_u32_word_ptr(gray8_out, pair, word + 1U));
                local_loads++;
                if (next == value) {
                    break;
                }
            }
            if (offset + 4U > capacity) {
                return false;
            }
            put_u32_local(dst + offset, value);
            offset += 4U;
            raw_len++;
            word++;
        }
        put_u16_local(dst + header, (uint16_t)raw_len);
    }

    *encoded_len = offset;
    *token_count = tokens;
    *has_raw = local_raw;
    *has_run = local_run;
    *loads += local_loads;
    return offset != 0U;
}

static bool IRAM_ATTR encode_assumed_gray8_frame(
    const uint8_t *gray8_out,
    bool unit32,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t sequence,
    uint32_t *frame_len,
    uint32_t *raw_stream_mask,
    uint32_t *run_stream_mask,
    uint64_t *loads)
{
    uint32_t off = PC_FRAME_HEADER_BYTES;
    uint32_t raw_mask = 0U;
    uint32_t run_mask = 0U;
    const uint32_t unit_bytes = unit32 ? 4U : 8U;
    const uint32_t word_count = unit32 ? PC_U32_WORD_COUNT : PC_U64_WORD_COUNT;

    if (capacity < PC_FRAME_HEADER_BYTES) {
        return false;
    }

    for (uint32_t pair = 0U; pair < PC_STREAM_COUNT; pair++) {
        uint32_t encoded_len = 0U;
        uint32_t token_count = 0U;
        bool has_raw = false;
        bool has_run = false;
        const uint32_t header = off;

        if (off + PC_STREAM_HEADER_BYTES > capacity) {
            return false;
        }
        off += PC_STREAM_HEADER_BYTES;

        const bool ok =
            unit32 ?
                emit_u32_token_mixed_gray8(gray8_out, pair, dst + off,
                                           capacity - off, &encoded_len,
                                           &token_count, &has_raw, &has_run,
                                           loads) :
                emit_u64_token_mixed_gray8(gray8_out, pair, dst + off,
                                           capacity - off, &encoded_len,
                                           &token_count, &has_raw, &has_run,
                                           loads);
        if (!ok) {
            return false;
        }
        put_u16_local(dst + header + 0U, (uint16_t)pair);
        put_u16_local(dst + header + 2U, (uint16_t)unit_bytes);
        put_u16_local(dst + header + 4U, (uint16_t)word_count);
        put_u16_local(dst + header + 6U, (uint16_t)token_count);
        put_u32_local(dst + header + 8U, encoded_len);
        off += encoded_len;
        if (has_raw) {
            raw_mask |= (1UL << pair);
        }
        if (has_run) {
            run_mask |= (1UL << pair);
        }
    }

    put_u32_local(dst + 0U, BENCH_FRAME_MAGIC);
    put_u16_local(dst + 4U, 1U);
    put_u16_local(dst + 6U, PC_FRAME_HEADER_BYTES);
    put_u32_local(dst + 8U, sequence);
    put_u32_local(dst + 12U, 40000000U);
    put_u32_local(dst + 16U, 0xFFFFU);
    put_u32_local(dst + 20U, BENCH_SAMPLE_COUNT);
    put_u32_local(dst + 24U, off - PC_FRAME_HEADER_BYTES);
    put_u32_local(dst + 28U,
                  PC_FRAME_FLAG_ASSUMED_GRAY8_FOLDED |
                      (unit32 ? PC_FRAME_FLAG_U32_UNIT :
                                PC_FRAME_FLAG_U64_UNIT));
    put_u32_local(dst + 32U, BENCH_DMA_BLOCK_BYTES);
    put_u32_local(dst + 36U, unit_bytes);
    put_u64_local(dst + 40U, (uint64_t)sequence * BENCH_DMA_BLOCK_BYTES);

    *frame_len = off;
    *raw_stream_mask = raw_mask;
    *run_stream_mask = run_mask;
    return true;
}

static uint32_t avg_milli_us(uint64_t total_us, uint32_t frames)
{
    if (frames == 0U) {
        return 0U;
    }
    return (uint32_t)((total_us * 1000ULL + frames / 2U) / frames);
}

static esp_err_t run_1s_assumed_gray8_encode_only(
    const char *name,
    const uint8_t *assumed_gray8_blocks,
    uint32_t gray8_block_count,
    bool unit32,
    uint8_t *stage,
    bench_result_t *result)
{
    if (assumed_gray8_blocks == NULL || gray8_block_count == 0U ||
        stage == NULL || result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = name;

    const int64_t start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint8_t *gray8 =
            assumed_gray8_blocks +
            (frame % gray8_block_count) * BENCH_DMA_BLOCK_BYTES;
        uint32_t frame_len = 0U;
        uint32_t raw_mask = 0U;
        uint32_t run_mask = 0U;
        const bool ok = encode_assumed_gray8_frame(
            gray8, unit32, stage, BENCH_STAGE_BYTES, frame + 1U, &frame_len,
            &raw_mask, &run_mask, &result->loads);
        if (!ok) {
            result->verify_failed = 1U;
            return ESP_FAIL;
        }
        result->frames++;
        result->bytes_written += frame_len;
        result->last_raw_mask = raw_mask;
        result->last_rle_mask = run_mask;
        s_sink ^= (uint64_t)frame_len << (frame & 31U);
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - start);
    result->encode_us = result->total_us;
    result->checksum = checksum32(stage, BENCH_STAGE_BYTES);
    return ESP_OK;
}

static esp_err_t run_1s_rgb565_ppa_assumed_gray8_encode(
    const char *name,
    ppa_client_handle_t client,
    const bench_ppa_transpose_result_t *ppa_config,
    const uint8_t *raw_input_blocks,
    const uint8_t *assumed_gray8_blocks,
    uint32_t input_count,
    uint8_t *folded_input,
    uint8_t *rgb565_output,
    bool unit32,
    uint8_t *stage,
    bench_result_t *result)
{
    if (client == NULL || ppa_config == NULL || !ppa_config->valid ||
        raw_input_blocks == NULL || assumed_gray8_blocks == NULL ||
        input_count == 0U || folded_input == NULL || rgb565_output == NULL ||
        stage == NULL || result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(result, 0, sizeof(*result));
    result->name = name;
    esp_err_t ret = ESP_OK;
    const uint8_t *last_raw = raw_input_blocks;

    const int64_t total_start = esp_timer_get_time();
    for (uint32_t frame = 0U; frame < BENCH_TEST_FRAME_COUNT; frame++) {
        const uint32_t block = frame % input_count;
        const uint8_t *raw =
            raw_input_blocks + block * BENCH_DMA_BLOCK_BYTES;
        const uint8_t *gray8 =
            assumed_gray8_blocks + block * BENCH_DMA_BLOCK_BYTES;

        int64_t phase_start = esp_timer_get_time();
        build_folded_rgb565_input_from_native(raw, folded_input);
        result->dma_us += (uint64_t)(esp_timer_get_time() - phase_start);

        uint64_t ppa_us = 0U;
        ret = ppa_rgb565_folded_transpose(client, folded_input,
                                          rgb565_output, ppa_config,
                                          &ppa_us);
        result->ppa_us += ppa_us;
        if (ret != ESP_OK) {
            printf("folded_ppa_frame_failed frame=%" PRIu32 " ret=0x%x\n",
                   frame, (unsigned)ret);
            return ret;
        }

        uint32_t frame_len = 0U;
        uint32_t raw_mask = 0U;
        uint32_t run_mask = 0U;
        phase_start = esp_timer_get_time();
        const bool ok = encode_assumed_gray8_frame(
            gray8, unit32, stage, BENCH_STAGE_BYTES, frame + 1U, &frame_len,
            &raw_mask, &run_mask, &result->loads);
        result->encode_us += (uint64_t)(esp_timer_get_time() - phase_start);
        if (!ok) {
            result->verify_failed = 1U;
            return ESP_FAIL;
        }

        last_raw = raw;
        result->frames++;
        result->bytes_written += frame_len;
        result->last_raw_mask = raw_mask;
        result->last_rle_mask = run_mask;
        s_sink ^= (uint64_t)frame_len << (frame & 31U);
    }
    result->total_us = (uint64_t)(esp_timer_get_time() - total_start);
    result->checksum = checksum32(stage, BENCH_STAGE_BYTES);

    uint32_t bad_seg = 0U;
    uint32_t bad_pair2 = 0U;
    uint32_t bad_y = 0U;
    uint16_t actual = 0U;
    uint16_t expected = 0U;
    result->verify_failed =
        verify_rgb565_folded_transpose_layout(last_raw, rgb565_output,
                                              &bad_seg, &bad_pair2, &bad_y,
                                              &actual, &expected) ?
            result->verify_failed :
            1U;
    if (result->verify_failed != 0U) {
        printf("folded_ppa_verify_failed bad_seg=%" PRIu32
               " bad_pair2=%" PRIu32 " bad_y=%" PRIu32
               " actual=0x%04x expected=0x%04x\n",
               bad_seg, bad_pair2, bad_y, actual, expected);
    }
    return ret;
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
    uint8_t *assumed_gray8_blocks =
        heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                BENCH_DMA_BLOCK_BYTES *
                                    PC_ASSUMED_GRAY8_BLOCK_COUNT,
                                MALLOC_CAP_INTERNAL |
                                    MALLOC_CAP_DMA |
                                    MALLOC_CAP_8BIT);
    uint8_t *stage = heap_caps_aligned_alloc(BENCH_CACHE_LINE_SIZE,
                                             BENCH_STAGE_BYTES,
                                             MALLOC_CAP_INTERNAL |
                                                 MALLOC_CAP_8BIT);

    printf("la_encoder_p4_rgb565_folded_assumed_gray8 duration_us=%u"
           " frame_count=%u block_bytes=%u raw_blocks=%u"
           " raw_input_slots=%u timed_blocks=%u"
           " groups=%u samples=%u fold=%u segment_groups=%u"
           " gray8_in_bytes=%ux%u rgb565_in=%ux%u rgb565_out=%ux%u"
           " assumed_gray8_out=%ux%u streams=%u"
           " u64_words_per_segment=%u u64_words_per_stream=%u"
           " u32_words_per_segment=%u u32_words_per_stream=%u"
           " input=%s seed=0x%08x"
           " route=rgb565_folded_ppa_assumed_gray8_encoder"
           " gray8_ppa_estimate=rgb565_ppa_x2\n",
           (unsigned)BENCH_TEST_DURATION_US,
           (unsigned)BENCH_TEST_FRAME_COUNT, BENCH_DMA_BLOCK_BYTES,
           BENCH_RAW_SAMPLE_BLOCK_COUNT, BENCH_PPA_INPUT_BLOCK_COUNT,
           PC_ASSUMED_GRAY8_BLOCK_COUNT,
           BENCH_GROUP_COUNT, BENCH_SAMPLE_COUNT, PC_FOLD,
           PC_SEGMENT_GROUP_COUNT, PC_GRAY8_IN_WIDTH_BYTES,
           PC_GRAY8_IN_HEIGHT, PC_RGB565_IN_WIDTH_PIXELS,
           PC_RGB565_IN_HEIGHT, PC_RGB565_OUT_WIDTH,
           PC_RGB565_OUT_HEIGHT, PC_GRAY8_OUT_WIDTH, PC_GRAY8_OUT_HEIGHT,
           PC_STREAM_COUNT, PC_U64_WORDS_PER_SEGMENT, PC_U64_WORD_COUNT,
           PC_U32_WORDS_PER_SEGMENT, PC_U32_WORD_COUNT,
           BENCH_INPUT_RANDOM ? "random16" : "counter16",
           BENCH_INPUT_RANDOM ? BENCH_RANDOM_SEED : 0U);
    printf("heap internal_free=%u psram_free=%u psram_largest=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM |
                                             MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM |
                                                      MALLOC_CAP_8BIT));

    if (raw_sample_blocks == NULL || assumed_gray8_blocks == NULL ||
        stage == NULL) {
        printf("alloc_failed raw_blocks=%p assumed_gray8=%p stage=%p\n",
               raw_sample_blocks, assumed_gray8_blocks, stage);
        heap_caps_free(stage);
        heap_caps_free(assumed_gray8_blocks);
        heap_caps_free(raw_sample_blocks);
        return;
    }
    memset(stage, 0, BENCH_STAGE_BYTES);

    uint8_t *raw_input_blocks = raw_sample_blocks;
    uint8_t *folded_input =
        raw_sample_blocks + BENCH_PPA_OUTPUT0_BLOCK_INDEX *
                                BENCH_DMA_BLOCK_BYTES;
    uint8_t *rgb565_output =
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
    build_assumed_gray8_output_from_native(raw_input_blocks,
                                           assumed_gray8_blocks);

    build_folded_rgb565_input_from_native(raw_input_blocks, folded_input);
    uint32_t bad_group = 0U;
    uint64_t actual64 = 0U;
    uint64_t expected64 = 0U;
    const bool folded_ok = verify_folded_rgb565_input_layout(
        raw_input_blocks, folded_input, &bad_group, &actual64, &expected64);
    printf("folded_input_probe verify=%s bad_group=%" PRIu32
           " actual=0x%016" PRIx64 " expected=0x%016" PRIx64 "\n",
           folded_ok ? "ok" : "fail", bad_group, actual64, expected64);
    if (!folded_ok) {
        heap_caps_free(stage);
        heap_caps_free(assumed_gray8_blocks);
        heap_caps_free(raw_sample_blocks);
        return;
    }

    uint32_t bad_seg = 0U;
    uint32_t bad_pair = 0U;
    uint32_t bad_y = 0U;
    uint8_t actual8 = 0U;
    uint8_t expected8 = 0U;
    const bool gray8_ok = verify_assumed_gray8_output_layout(
        raw_input_blocks, assumed_gray8_blocks, &bad_seg, &bad_pair, &bad_y,
        &actual8, &expected8);
    printf("assumed_gray8_probe verify=%s bad_seg=%" PRIu32
           " bad_pair=%" PRIu32 " bad_y=%" PRIu32
           " actual=0x%02x expected=0x%02x\n",
           gray8_ok ? "ok" : "fail", bad_seg, bad_pair, bad_y, actual8,
           expected8);
    if (!gray8_ok) {
        heap_caps_free(stage);
        heap_caps_free(assumed_gray8_blocks);
        heap_caps_free(raw_sample_blocks);
        return;
    }

    bench_result_t u64_encode;
    esp_err_t ret = run_1s_assumed_gray8_encode_only(
        "assumed_gray8_fold252_u64_encode_only", assumed_gray8_blocks,
        PC_ASSUMED_GRAY8_BLOCK_COUNT, false, stage, &u64_encode);
    printf("run_done name=assumed_gray8_fold252_u64_encode_only err=0x%x\n",
           (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&u64_encode);
    }

    bench_result_t u32_encode;
    ret = run_1s_assumed_gray8_encode_only(
        "assumed_gray8_fold252_u32_encode_only", assumed_gray8_blocks,
        PC_ASSUMED_GRAY8_BLOCK_COUNT, true, stage, &u32_encode);
    printf("run_done name=assumed_gray8_fold252_u32_encode_only err=0x%x\n",
           (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&u32_encode);
    }

    bench_ppa_transpose_result_t ppa_config;
    ret = ppa_rgb565_probe_folded_transpose(raw_input_blocks, folded_input,
                                            rgb565_output, &ppa_config);
    printf("ppa_rgb565_folded_selected ret=0x%x valid=%u rotation=%s"
           " mirror_x=%u mirror_y=%u ppa_us=%" PRIu64 "\n",
           (unsigned)ret, ppa_config.valid,
           ppa_rotation_name(ppa_config.rotation), ppa_config.mirror_x,
           ppa_config.mirror_y, ppa_config.ppa_us);
    if (ret != ESP_OK || !ppa_config.valid) {
        printf("ppa_rgb565_folded_failed\n");
        heap_caps_free(stage);
        heap_caps_free(assumed_gray8_blocks);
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
        heap_caps_free(stage);
        heap_caps_free(assumed_gray8_blocks);
        heap_caps_free(raw_sample_blocks);
        return;
    }

    bench_result_t u64_pipeline;
    ret = run_1s_rgb565_ppa_assumed_gray8_encode(
        "rgb565_folded_ppa_assumed_gray8_u64", ppa_client, &ppa_config,
        raw_input_blocks, assumed_gray8_blocks, PC_ASSUMED_GRAY8_BLOCK_COUNT,
        folded_input, rgb565_output, false, stage, &u64_pipeline);
    printf("run_done name=rgb565_folded_ppa_assumed_gray8_u64 err=0x%x\n",
           (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&u64_pipeline);
        printf("phase_avg_us name=rgb565_folded_ppa_assumed_gray8_u64"
               " reshape_milli=%" PRIu32
               " ppa_rgb565_milli=%" PRIu32
               " ppa_gray8_x2_est_milli=%" PRIu32
               " encode_milli=%" PRIu32
               " total_rgb565_milli=%" PRIu32
               " total_gray8_x2_est_milli=%" PRIu32 "\n",
               avg_milli_us(u64_pipeline.dma_us, u64_pipeline.frames),
               avg_milli_us(u64_pipeline.ppa_us, u64_pipeline.frames),
               avg_milli_us(u64_pipeline.ppa_us * 2ULL,
                            u64_pipeline.frames),
               avg_milli_us(u64_pipeline.encode_us, u64_pipeline.frames),
               avg_milli_us(u64_pipeline.total_us, u64_pipeline.frames),
               avg_milli_us(u64_pipeline.total_us + u64_pipeline.ppa_us,
                            u64_pipeline.frames));
    }

    bench_result_t u32_pipeline;
    ret = run_1s_rgb565_ppa_assumed_gray8_encode(
        "rgb565_folded_ppa_assumed_gray8_u32", ppa_client, &ppa_config,
        raw_input_blocks, assumed_gray8_blocks, PC_ASSUMED_GRAY8_BLOCK_COUNT,
        folded_input, rgb565_output, true, stage, &u32_pipeline);
    printf("run_done name=rgb565_folded_ppa_assumed_gray8_u32 err=0x%x\n",
           (unsigned)ret);
    if (ret == ESP_OK) {
        print_result(&u32_pipeline);
        printf("phase_avg_us name=rgb565_folded_ppa_assumed_gray8_u32"
               " reshape_milli=%" PRIu32
               " ppa_rgb565_milli=%" PRIu32
               " ppa_gray8_x2_est_milli=%" PRIu32
               " encode_milli=%" PRIu32
               " total_rgb565_milli=%" PRIu32
               " total_gray8_x2_est_milli=%" PRIu32 "\n",
               avg_milli_us(u32_pipeline.dma_us, u32_pipeline.frames),
               avg_milli_us(u32_pipeline.ppa_us, u32_pipeline.frames),
               avg_milli_us(u32_pipeline.ppa_us * 2ULL,
                            u32_pipeline.frames),
               avg_milli_us(u32_pipeline.encode_us, u32_pipeline.frames),
               avg_milli_us(u32_pipeline.total_us, u32_pipeline.frames),
               avg_milli_us(u32_pipeline.total_us + u32_pipeline.ppa_us,
                            u32_pipeline.frames));
    }

    printf("complete=%s u64_verify=%" PRIu32 " u32_verify=%" PRIu32
           " sink=0x%016" PRIx64 "\n",
           (u64_pipeline.verify_failed == 0U &&
            u32_pipeline.verify_failed == 0U) ?
               "ok" :
               "fail",
           u64_pipeline.verify_failed, u32_pipeline.verify_failed, s_sink);

    (void)ppa_unregister_client(ppa_client);
    heap_caps_free(stage);
    heap_caps_free(assumed_gray8_blocks);
    heap_caps_free(raw_sample_blocks);
}
