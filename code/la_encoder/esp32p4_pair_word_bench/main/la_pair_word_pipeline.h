#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LA_PAIR_WORD_TOKEN_RUN_FLAG 0x8000U
#define LA_PAIR_WORD_TOKEN_LEN_MASK 0x7FFFU
#define LA_PAIR_WORD_BYTES 8U
#define LA_PAIR_WORD_GROUPS 8U
#define LA_PAIR_COUNT_16CH 8U

typedef struct {
    uint32_t pair_count;
    uint32_t group_count;
    uint32_t word_count;
} la_pair_word_shape_t;

typedef struct {
    uint32_t token_count;
    uint32_t raw_token_count;
    uint32_t run_token_count;
    uint32_t raw_word_count;
    uint32_t run_word_count;
} la_pair_word_encode_stats_t;

typedef struct {
    uint8_t *raw_repack_inplace;
    uint8_t *encoded;
    uint32_t encoded_capacity;
    la_pair_word_shape_t shape;
    uint32_t loader_core;
    uint32_t encoder_core;
    uint32_t loader_priority;
    uint32_t encoder_priority;
    uint32_t loader_stack_words;
    uint32_t encoder_stack_words;
} la_pair_word_pipeline_config_t;

typedef struct {
    uint32_t encoded_len;
    uint32_t pair_mask;
    la_pair_word_encode_stats_t stats;
    uint64_t reorder_us;
    uint64_t encode_us;
    uint64_t total_us;
} la_pair_word_pipeline_result_t;

uint64_t la_pair_word_load_strided_from_repack(const uint8_t *p);
uint64_t la_pair_word_load_contiguous(const uint8_t *p);

void la_pair_word_reorder_inplace(uint8_t *raw_repack,
                                  const la_pair_word_shape_t *shape);

bool la_pair_word_encode_token_mixed_contiguous(
    const uint8_t *pair_major_words,
    uint32_t word_count,
    uint8_t *dst,
    uint32_t capacity,
    uint32_t *encoded_len,
    la_pair_word_encode_stats_t *stats);

esp_err_t la_pair_word_pipeline_run_dual_core(
    const la_pair_word_pipeline_config_t *config,
    la_pair_word_pipeline_result_t *result);

esp_err_t la_pair_word_pipeline_run_strided_encode(
    const la_pair_word_pipeline_config_t *config,
    la_pair_word_pipeline_result_t *result);

esp_err_t la_pair_word_pipeline_run_two_full_blocks(
    const la_pair_word_pipeline_config_t *config,
    la_pair_word_pipeline_result_t results[2]);

#ifdef __cplusplus
}
#endif
