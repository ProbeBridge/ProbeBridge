// Standalone host diagnostic for HB LA 16ch/4s PRLE entropy/RLE decisions.
// The hot helpers below intentionally mirror hbprobe_la.c so gcc can run the
// same policy against generated patterns or captured raw-buffer files.

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define HBPROBE_LA_CHANNEL_COUNT 16U
#define HBPROBE_LA_PAIR_COUNT (HBPROBE_LA_CHANNEL_COUNT / 2U)
#define HBPROBE_LA_WORD_RLE_UNIT_BYTES 8U
#define HBPROBE_LA_PRLE_ENTROPY_SAMPLE_WORDS 64U
#define HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_NUM 3U
#define HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_DEN 4U
#define HBPROBE_LA_PRLE_DEFAULT_BLOCK_BYTES 32256U

typedef enum {
    SRC_GRAY16,
    SRC_COUNTER16,
    SRC_COUNTER8CLK,
    SRC_SPI_DENSE,
    SRC_RAW_FILE,
} source_kind_t;

typedef struct {
    uint32_t logical_pair;
    uint32_t raw_pair;
    uint32_t sample_words;
    uint32_t transitions;
    bool entropy_force_raw;
    bool rle_ok;
    bool rle_aborted;
    size_t rle_len;
    uint32_t run_count;
    bool final_raw;
    size_t final_len;
    uint8_t initial_level;
} pair_diag_t;

typedef struct {
    uint32_t rle_mask;
    uint32_t raw_mask;
    uint32_t entropy_raw_mask;
    uint32_t frame_count;
    size_t payload_len;
    bool group_raw_direct;
    pair_diag_t pair[HBPROBE_LA_PAIR_COUNT];
} block_diag_t;

static void put_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static bool varint_put(uint8_t *dst, size_t capacity, size_t *offset,
                       uint32_t value)
{
    do {
        if (*offset >= capacity) {
            return false;
        }
        uint8_t byte = (uint8_t)(value & 0x7FU);
        value >>= 7;
        if (value != 0U) {
            byte |= 0x80U;
        }
        dst[(*offset)++] = byte;
    } while (value != 0U);
    return true;
}

static bool word_rle_put_u64_run(uint8_t *dst, size_t capacity,
                                 size_t *offset, uint32_t lo, uint32_t hi,
                                 uint32_t run)
{
    if (*offset + HBPROBE_LA_WORD_RLE_UNIT_BYTES > capacity) {
        return false;
    }
    put_u32(dst + *offset, lo);
    put_u32(dst + *offset + 4U, hi);
    *offset += HBPROBE_LA_WORD_RLE_UNIT_BYTES;
    return varint_put(dst, capacity, offset, run);
}

static inline uint32_t direct_raw_pair(uint32_t logical_pair)
{
    return (logical_pair + (HBPROBE_LA_PAIR_COUNT - 1U)) &
           (HBPROBE_LA_PAIR_COUNT - 1U);
}

static uint64_t pair_word_at(const uint8_t *raw, uint32_t pair,
                             uint32_t word)
{
    const uint8_t *p = raw + pair + word * 64U;
    return (uint64_t)p[0U] |
           ((uint64_t)p[8U] << 8U) |
           ((uint64_t)p[16U] << 16U) |
           ((uint64_t)p[24U] << 24U) |
           ((uint64_t)p[32U] << 32U) |
           ((uint64_t)p[40U] << 40U) |
           ((uint64_t)p[48U] << 48U) |
           ((uint64_t)p[56U] << 56U);
}

static bool pair_entropy_raw_precheck(const uint8_t *raw, uint32_t group_count,
                                      uint32_t pair, uint32_t *sample_words_out,
                                      uint32_t *transitions_out)
{
    if ((group_count & 7U) != 0U || group_count == 0U ||
        pair >= HBPROBE_LA_PAIR_COUNT) {
        return false;
    }

    const uint32_t word_count = group_count / 8U;
    if (word_count < 2U) {
        return false;
    }

    uint32_t sample_words = word_count;
    if (sample_words > HBPROBE_LA_PRLE_ENTROPY_SAMPLE_WORDS) {
        sample_words = HBPROBE_LA_PRLE_ENTROPY_SAMPLE_WORDS;
    }
    if (sample_words < 8U) {
        return false;
    }

    uint64_t current = pair_word_at(raw, pair, 0);
    uint32_t transitions = 0U;
    for (uint32_t word = 1U; word < sample_words; word++) {
        const uint64_t value = pair_word_at(raw, pair, word);
        if (value != current) {
            transitions++;
            current = value;
        }
    }

    if (sample_words_out != NULL) {
        *sample_words_out = sample_words;
    }
    if (transitions_out != NULL) {
        *transitions_out = transitions;
    }
    const uint32_t possible_transitions = sample_words - 1U;
    return transitions * HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_DEN >=
           possible_transitions * HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_NUM;
}

static bool word_rle_emit_16x4_pair_u64(const uint8_t *raw,
                                        uint32_t group_count, uint32_t pair,
                                        uint8_t *dst, size_t capacity,
                                        size_t *encoded_len,
                                        uint8_t *initial_level,
                                        uint32_t *run_count, bool *aborted)
{
    if ((group_count & 7U) != 0U || group_count == 0U ||
        pair >= HBPROBE_LA_PAIR_COUNT) {
        return false;
    }

    const uint32_t raw_pair_len = group_count;
    const uint32_t word_count = group_count / 8U;
    size_t offset = 0U;
    uint32_t run = 1U;
    uint32_t runs = 0U;
    uint64_t current = pair_word_at(raw, pair, 0);

    *encoded_len = 0U;
    *initial_level = raw[pair] & 1U;
    *run_count = 0U;
    *aborted = false;

    for (uint32_t word = 1U; word < word_count; word++) {
        const uint64_t value = pair_word_at(raw, pair, word);
        if (value == current && run < UINT32_MAX) {
            run++;
        } else {
            if (!word_rle_put_u64_run(dst, capacity, &offset,
                                      (uint32_t)current,
                                      (uint32_t)(current >> 32U), run)) {
                return false;
            }
            runs++;
            if (offset >= raw_pair_len) {
                *aborted = true;
                *encoded_len = offset;
                *run_count = runs;
                return true;
            }
            current = value;
            run = 1U;
        }
    }

    if (!word_rle_put_u64_run(dst, capacity, &offset, (uint32_t)current,
                              (uint32_t)(current >> 32U), run)) {
        return false;
    }
    runs++;

    *encoded_len = offset;
    *run_count = runs;
    if (offset >= raw_pair_len) {
        *aborted = true;
    }
    return true;
}

static bool emit_16x4_pair_raw(const uint8_t *raw, uint32_t group_count,
                               uint32_t pair, uint8_t *dst, size_t capacity,
                               size_t *encoded_len, uint8_t *initial_level)
{
    if (raw == NULL || dst == NULL || encoded_len == NULL ||
        initial_level == NULL || group_count == 0U ||
        pair >= HBPROBE_LA_PAIR_COUNT || capacity < group_count) {
        return false;
    }

    const uint8_t *src = raw + pair;
    *initial_level = src[0] & 1U;
    for (uint32_t group = 0U; group < group_count; group++) {
        dst[group] = src[group * HBPROBE_LA_PAIR_COUNT];
    }
    *encoded_len = group_count;
    return true;
}

static void store_pair_byte(uint8_t *raw, uint32_t group, uint32_t logical_pair,
                            uint8_t value)
{
    const uint32_t raw_pair = direct_raw_pair(logical_pair);
    raw[group * HBPROBE_LA_PAIR_COUNT + raw_pair] = value;
}

static void generate_block(uint8_t *raw, uint32_t raw_len, source_kind_t kind,
                           uint64_t sample_base)
{
    memset(raw, 0, raw_len);
    const uint32_t group_count = raw_len / HBPROBE_LA_PAIR_COUNT;
    for (uint32_t group = 0U; group < group_count; group++) {
        uint8_t pair_byte[HBPROBE_LA_PAIR_COUNT] = { 0 };
        for (uint32_t s = 0U; s < 4U; s++) {
            const uint64_t sample = sample_base + (uint64_t)group * 4U + s;
            uint16_t word = 0U;
            switch (kind) {
            case SRC_GRAY16: {
                uint16_t v = (uint16_t)sample;
                word = (uint16_t)(v ^ (v >> 1U));
                break;
            }
            case SRC_COUNTER16:
                word = (uint16_t)sample;
                break;
            case SRC_COUNTER8CLK: {
                uint8_t v = (uint8_t)sample;
                word = (uint16_t)v;
                word |= (uint16_t)(((sample & 1U) != 0U) ? 1U : 0U) << 8U;
                break;
            }
            case SRC_SPI_DENSE: {
                const uint32_t bit = (uint32_t)(sample & 7U);
                const bool active = ((sample >> 3U) & 0x3FU) != 0x3FU;
                const uint8_t mosi = (uint8_t)((0xA5U >> bit) & 1U);
                const uint8_t miso = (uint8_t)((0x3CU >> bit) & 1U);
                word = 0U;
                word |= active ? 0U : 1U;                  // CS
                word |= (uint16_t)(sample & 1U) << 1U;     // SCK
                word |= (uint16_t)mosi << 2U;
                word |= (uint16_t)miso << 3U;
                break;
            }
            default:
                break;
            }
            for (uint32_t pair = 0U; pair < HBPROBE_LA_PAIR_COUNT; pair++) {
                const uint32_t even_ch = pair * 2U;
                const uint32_t odd_ch = even_ch + 1U;
                const uint8_t even = (uint8_t)((word >> even_ch) & 1U);
                const uint8_t odd = (uint8_t)((word >> odd_ch) & 1U);
                pair_byte[pair] |= (uint8_t)(even << s);
                pair_byte[pair] |= (uint8_t)(odd << (4U + s));
            }
        }
        for (uint32_t pair = 0U; pair < HBPROBE_LA_PAIR_COUNT; pair++) {
            store_pair_byte(raw, group, pair, pair_byte[pair]);
        }
    }
}

static bool analyze_block(const uint8_t *raw, uint32_t raw_len,
                          uint8_t *scratch, size_t scratch_len,
                          block_diag_t *diag)
{
    if (raw == NULL || scratch == NULL || diag == NULL ||
        (raw_len & 63U) != 0U) {
        return false;
    }
    memset(diag, 0, sizeof(*diag));
    const uint32_t group_count = raw_len / HBPROBE_LA_PAIR_COUNT;
    const uint32_t all_pairs_mask = (1U << HBPROBE_LA_PAIR_COUNT) - 1U;
    uint32_t entropy_mask = 0U;

    for (uint32_t logical_pair = 0U; logical_pair < HBPROBE_LA_PAIR_COUNT;
         logical_pair++) {
        pair_diag_t *pd = &diag->pair[logical_pair];
        pd->logical_pair = logical_pair;
        pd->raw_pair = direct_raw_pair(logical_pair);
        pd->entropy_force_raw =
            pair_entropy_raw_precheck(raw, group_count, pd->raw_pair,
                                      &pd->sample_words, &pd->transitions);
        if (pd->entropy_force_raw) {
            entropy_mask |= (1U << logical_pair);
        }
    }
    diag->entropy_raw_mask = entropy_mask;
    if (entropy_mask == all_pairs_mask) {
        diag->raw_mask = all_pairs_mask;
        diag->payload_len = raw_len;
        diag->group_raw_direct = true;
        return true;
    }

    for (uint32_t logical_pair = 0U; logical_pair < HBPROBE_LA_PAIR_COUNT;
         logical_pair++) {
        pair_diag_t *pd = &diag->pair[logical_pair];
        bool use_raw = pd->entropy_force_raw;
        if (!use_raw) {
            pd->rle_ok = word_rle_emit_16x4_pair_u64(
                raw, group_count, pd->raw_pair, scratch, scratch_len,
                &pd->rle_len, &pd->initial_level, &pd->run_count,
                &pd->rle_aborted);
            if (!pd->rle_ok || pd->rle_aborted || pd->rle_len >= group_count) {
                use_raw = true;
            }
        }
        if (use_raw) {
            pd->final_raw = true;
            if (!emit_16x4_pair_raw(raw, group_count, pd->raw_pair, scratch,
                                    scratch_len, &pd->final_len,
                                    &pd->initial_level)) {
                return false;
            }
            diag->raw_mask |= (1U << logical_pair);
        } else {
            pd->final_len = pd->rle_len;
            diag->rle_mask |= (1U << logical_pair);
        }
        diag->payload_len += pd->final_len;
    }
    return true;
}

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static const char *source_name(source_kind_t kind)
{
    switch (kind) {
    case SRC_GRAY16: return "gray16";
    case SRC_COUNTER16: return "counter16";
    case SRC_COUNTER8CLK: return "counter8clk";
    case SRC_SPI_DENSE: return "spi-dense";
    case SRC_RAW_FILE: return "raw-file";
    default: return "unknown";
    }
}

static bool parse_source(const char *s, source_kind_t *kind)
{
    if (strcmp(s, "gray16") == 0) {
        *kind = SRC_GRAY16;
    } else if (strcmp(s, "counter16") == 0) {
        *kind = SRC_COUNTER16;
    } else if (strcmp(s, "counter8clk") == 0) {
        *kind = SRC_COUNTER8CLK;
    } else if (strcmp(s, "spi-dense") == 0) {
        *kind = SRC_SPI_DENSE;
    } else {
        return false;
    }
    return true;
}

static uint8_t *read_file_prefix(const char *path, uint32_t len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "open %s failed: %s\n", path, strerror(errno));
        return NULL;
    }
    uint8_t *buf = malloc(len);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, len, f);
    fclose(f);
    if (got < len) {
        fprintf(stderr, "short file %s: need %lu got %zu\n", path,
                (unsigned long)len, got);
        free(buf);
        return NULL;
    }
    return buf;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--source gray16|counter16|counter8clk|spi-dense]\n"
            "          [--raw-file path] [--block-bytes N] [--offset-samples N]\n"
            "          [--repeat N] [--quiet]\n", argv0);
}

int main(int argc, char **argv)
{
    source_kind_t source = SRC_GRAY16;
    const char *raw_file = NULL;
    uint32_t block_bytes = HBPROBE_LA_PRLE_DEFAULT_BLOCK_BYTES;
    uint64_t offset_samples = 0U;
    uint32_t repeat = 1U;
    bool quiet = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--source") == 0 && i + 1 < argc) {
            if (!parse_source(argv[++i], &source)) {
                usage(argv[0]);
                return 2;
            }
        } else if (strcmp(argv[i], "--raw-file") == 0 && i + 1 < argc) {
            raw_file = argv[++i];
            source = SRC_RAW_FILE;
        } else if (strcmp(argv[i], "--block-bytes") == 0 && i + 1 < argc) {
            block_bytes = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--offset-samples") == 0 && i + 1 < argc) {
            offset_samples = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--repeat") == 0 && i + 1 < argc) {
            repeat = (uint32_t)strtoul(argv[++i], NULL, 0);
            if (repeat == 0U) {
                repeat = 1U;
            }
        } else if (strcmp(argv[i], "--quiet") == 0) {
            quiet = true;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if ((block_bytes & 63U) != 0U || block_bytes == 0U) {
        fprintf(stderr, "--block-bytes must be a positive multiple of 64\n");
        return 2;
    }

    uint8_t *raw = NULL;
    if (source == SRC_RAW_FILE) {
        if (raw_file == NULL) {
            usage(argv[0]);
            return 2;
        }
        raw = read_file_prefix(raw_file, block_bytes);
    } else {
        raw = malloc(block_bytes);
        if (raw != NULL) {
            generate_block(raw, block_bytes, source, offset_samples);
        }
    }
    uint8_t *scratch = malloc(block_bytes * 2U);
    if (raw == NULL || scratch == NULL) {
        fprintf(stderr, "allocation failed\n");
        free(raw);
        free(scratch);
        return 1;
    }

    block_diag_t diag;
    const uint64_t start = monotonic_ns();
    bool ok = true;
    for (uint32_t i = 0; i < repeat; i++) {
        ok = analyze_block(raw, block_bytes, scratch, block_bytes * 2U, &diag);
        if (!ok) {
            break;
        }
    }
    const uint64_t end = monotonic_ns();
    const double avg_us = (double)(end - start) / 1000.0 / (double)repeat;

    if (!ok) {
        fprintf(stderr, "analysis failed\n");
        free(raw);
        free(scratch);
        return 1;
    }

    const uint32_t group_count = block_bytes / HBPROBE_LA_PAIR_COUNT;
    const uint32_t sample_count = group_count * 4U;
    printf("source=%s", source_name(source));
    if (raw_file != NULL) {
        printf(" file=%s", raw_file);
    }
    printf(" block_bytes=%lu groups=%lu samples=%lu repeat=%lu avg_us=%.3f\n",
           (unsigned long)block_bytes, (unsigned long)group_count,
           (unsigned long)sample_count, (unsigned long)repeat, avg_us);
    printf("summary entropy_raw_mask=0x%02lx rle_mask=0x%02lx raw_mask=0x%02lx "
           "group_raw_direct=%u payload_len=%zu ratio_x1000=%.1f\n",
           (unsigned long)diag.entropy_raw_mask,
           (unsigned long)diag.rle_mask, (unsigned long)diag.raw_mask,
           diag.group_raw_direct ? 1U : 0U, diag.payload_len,
           diag.payload_len ? (double)block_bytes * 1000.0 /
                              (double)diag.payload_len : 0.0);
    if (!quiet) {
        printf("pair logical raw_pair transitions/sample force_raw final "
               "rle_len runs aborted final_len ratio_x1000\n");
        for (uint32_t pair = 0U; pair < HBPROBE_LA_PAIR_COUNT; pair++) {
            const pair_diag_t *pd = &diag.pair[pair];
            const double ratio = pd->final_len ?
                (double)group_count * 1000.0 / (double)pd->final_len : 0.0;
            printf("pair %lu %lu %lu/%lu %u %s %zu %lu %u %zu %.1f\n",
                   (unsigned long)pd->logical_pair,
                   (unsigned long)pd->raw_pair,
                   (unsigned long)pd->transitions,
                   (unsigned long)(pd->sample_words ?
                                   pd->sample_words - 1U : 0U),
                   pd->entropy_force_raw ? 1U : 0U,
                   pd->final_raw ? "RAW" : "RLE",
                   pd->rle_len, (unsigned long)pd->run_count,
                   pd->rle_aborted ? 1U : 0U, pd->final_len, ratio);
        }
    }

    free(raw);
    free(scratch);
    return 0;
}
