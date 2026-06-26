#include "parallel_tx.h"

#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio_instructions.h"
#include "pico/stdlib.h"

static parallel_tx_t *irq_ctx;

#ifndef PARALLEL_TX_DRIVE_STRENGTH
#define PARALLEL_TX_DRIVE_STRENGTH GPIO_DRIVE_STRENGTH_2MA
#endif

#ifndef PARALLEL_TX_SLEW_RATE
#define PARALLEL_TX_SLEW_RATE GPIO_SLEW_RATE_SLOW
#endif

static uint16_t rising_instructions[2];
static uint16_t falling_instructions[2];
static uint32_t tx_buffer[PARALLEL_TX_DMA_CHUNK_COUNT][PARALLEL_TX_DMA_CHUNK_WORDS]
    __attribute__((aligned(1u << PARALLEL_TX_DMA_CHUNK_ADDR_BITS)));

static const struct pio_program rising_program = {
    .instructions = rising_instructions,
    .length = 2,
    .origin = -1,
};

static const struct pio_program falling_program = {
    .instructions = falling_instructions,
    .length = 2,
    .origin = -1,
};

uint32_t parallel_tx_random_next(uint32_t state) {
    if (state == 0) {
        state = 1;
    }
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static uint32_t sanitize_clk_hz(uint32_t clk_hz) {
    if (clk_hz == 0) {
        return PARALLEL_TX_DEFAULT_CLK_HZ;
    }
    if (clk_hz > PARALLEL_TX_MAX_CLK_HZ) {
        return PARALLEL_TX_MAX_CLK_HZ;
    }
    return clk_hz;
}

static void select_clock_plan(uint32_t tx_clk_hz,
                              uint32_t *sys_clk_hz,
                              uint16_t *pio_clkdiv,
                              uint32_t *actual_clk_hz) {
    uint32_t best_sys_hz = 0;
    uint32_t best_div = 1;
    uint32_t best_error_hz = UINT32_MAX;
    uint32_t best_actual_hz = tx_clk_hz;

    if (tx_clk_hz == 0) {
        tx_clk_hz = PARALLEL_TX_DEFAULT_CLK_HZ;
    }

    const uint32_t max_div = PARALLEL_TX_MAX_SYS_CLK_HZ / (2u * tx_clk_hz);
    for (uint32_t div = 1; div <= max_div; ++div) {
        const uint32_t candidate_sys_hz = 2u * tx_clk_hz * div;
        const uint32_t error_hz =
            candidate_sys_hz > PARALLEL_TX_TARGET_SYS_CLK_HZ
                ? candidate_sys_hz - PARALLEL_TX_TARGET_SYS_CLK_HZ
                : PARALLEL_TX_TARGET_SYS_CLK_HZ - candidate_sys_hz;

        if (best_sys_hz == 0 ||
            error_hz < best_error_hz ||
            (error_hz == best_error_hz && candidate_sys_hz > best_sys_hz)) {
            best_sys_hz = candidate_sys_hz;
            best_div = div;
            best_error_hz = error_hz;
            best_actual_hz = tx_clk_hz;
        }
    }

    if (best_sys_hz == 0) {
        best_sys_hz = PARALLEL_TX_MAX_SYS_CLK_HZ;
        best_div = 1;
        best_actual_hz = best_sys_hz / 2u;
    }

    *sys_clk_hz = best_sys_hz;
    *pio_clkdiv = (uint16_t)best_div;
    *actual_clk_hz = best_actual_hz;
}

static void apply_clock_plan(parallel_tx_t *ctx) {
    uint32_t sys_clk_hz;
    uint16_t pio_clkdiv;
    uint32_t actual_clk_hz;

    select_clock_plan(ctx->config.clk_hz, &sys_clk_hz, &pio_clkdiv, &actual_clk_hz);
    if (clock_get_hz(clk_sys) != sys_clk_hz) {
        set_sys_clock_khz(sys_clk_hz / 1000u, true);
    }

    ctx->sys_clk_hz = clock_get_hz(clk_sys);
    ctx->pio_clkdiv = pio_clkdiv;
    ctx->actual_clk_hz = ctx->sys_clk_hz / (2u * (uint32_t)ctx->pio_clkdiv);
}

static void normalize_config(parallel_tx_config_t *config) {
    if (config->mode != PARALLEL_TX_MODE_RANDOM16 &&
        config->mode != PARALLEL_TX_MODE_WAVEFORM16) {
        config->mode = PARALLEL_TX_MODE_COUNTER16;
    }
    if (config->edge != PARALLEL_TX_EDGE_FALLING) {
        config->edge = PARALLEL_TX_EDGE_RISING;
    }
    config->clk_hz = sanitize_clk_hz(config->clk_hz);
    if (config->seed == 0) {
        config->seed = 1;
    }
    if (config->burst_words == 0) {
        config->burst_words = PARALLEL_TX_BUFFER_WORDS;
    }
    if (config->mode == PARALLEL_TX_MODE_RANDOM16 &&
        config->burst_words > PARALLEL_TX_BUFFER_WORDS) {
        config->burst_words = PARALLEL_TX_BUFFER_WORDS;
    }
}

static void build_programs(void) {
    rising_instructions[0] = pio_encode_pull(false, true) | pio_encode_sideset(1, 0);
    rising_instructions[1] = pio_encode_out(pio_pins, 16) | pio_encode_sideset(1, 1);

    falling_instructions[0] = pio_encode_pull(false, true) | pio_encode_sideset(1, 1);
    falling_instructions[1] = pio_encode_out(pio_pins, 16) | pio_encode_sideset(1, 0);
}

static void fill_buffer(parallel_tx_t *ctx, uint buffer_index, uint32_t word_count) {
    (void)buffer_index;

    if (ctx->config.mode == PARALLEL_TX_MODE_WAVEFORM16) {
        ctx->samples_loaded = PARALLEL_TX_BUFFER_WORDS;
        return;
    }

    if (ctx->config.mode == PARALLEL_TX_MODE_RANDOM16) {
        for (uint32_t i = 0; i < word_count; ++i) {
            ctx->rng_state = parallel_tx_random_next(ctx->rng_state);
            ctx->buffer[i / PARALLEL_TX_DMA_CHUNK_WORDS][i % PARALLEL_TX_DMA_CHUNK_WORDS] =
                ctx->rng_state & 0xffffu;
        }
    } else {
        for (uint32_t i = 0; i < word_count; ++i) {
            ctx->buffer[i / PARALLEL_TX_DMA_CHUNK_WORDS][i % PARALLEL_TX_DMA_CHUNK_WORDS] =
                ctx->counter_value;
            ctx->counter_value++;
        }
    }
    ctx->samples_loaded += word_count;
}

bool parallel_tx_write_buffer(parallel_tx_t *ctx, uint32_t offset, const uint16_t *samples, uint32_t count) {
    if (ctx->running || count == 0u || offset >= PARALLEL_TX_BUFFER_WORDS ||
        count > PARALLEL_TX_BUFFER_WORDS - offset) {
        return false;
    }

    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t index = offset + i;
        ctx->buffer[index / PARALLEL_TX_DMA_CHUNK_WORDS][index % PARALLEL_TX_DMA_CHUNK_WORDS] =
            samples[i];
    }
    return true;
}

void parallel_tx_clear_buffer(parallel_tx_t *ctx, uint16_t value) {
    if (ctx->running) {
        return;
    }
    for (uint32_t i = 0; i < PARALLEL_TX_BUFFER_WORDS; ++i) {
        ctx->buffer[i / PARALLEL_TX_DMA_CHUNK_WORDS][i % PARALLEL_TX_DMA_CHUNK_WORDS] = value;
    }
}

static void init_pins_for_pio(PIO pio) {
    for (uint pin = PARALLEL_TX_DATA_BASE_PIN;
         pin < PARALLEL_TX_DATA_BASE_PIN + PARALLEL_TX_DATA_PIN_COUNT;
         ++pin) {
        pio_gpio_init(pio, pin);
        gpio_set_drive_strength(pin, PARALLEL_TX_DRIVE_STRENGTH);
        gpio_set_slew_rate(pin, PARALLEL_TX_SLEW_RATE);
    }
    pio_gpio_init(pio, PARALLEL_TX_CLK_PIN);
    gpio_set_drive_strength(PARALLEL_TX_CLK_PIN, PARALLEL_TX_DRIVE_STRENGTH);
    gpio_set_slew_rate(PARALLEL_TX_CLK_PIN, PARALLEL_TX_SLEW_RATE);
}

void parallel_tx_all_gpio_inputs_pulldown(void) {
    for (uint pin = 0; pin < NUM_BANK0_GPIOS; ++pin) {
        gpio_init(pin);
        gpio_pull_down(pin);
        gpio_set_drive_strength(pin, PARALLEL_TX_DRIVE_STRENGTH);
        gpio_set_slew_rate(pin, PARALLEL_TX_SLEW_RATE);
        gpio_put(pin, 0);
        gpio_set_dir(pin, GPIO_IN);
    }
}

static void init_marker_pin(void) {
    gpio_init(PARALLEL_TX_MARKER_PIN);
    gpio_put(PARALLEL_TX_MARKER_PIN, 0);
    gpio_set_dir(PARALLEL_TX_MARKER_PIN, GPIO_OUT);
    gpio_set_drive_strength(PARALLEL_TX_MARKER_PIN, PARALLEL_TX_DRIVE_STRENGTH);
    gpio_set_slew_rate(PARALLEL_TX_MARKER_PIN, PARALLEL_TX_SLEW_RATE);
}

static void configure_sm(parallel_tx_t *ctx) {
    const uint offset =
        ctx->config.edge == PARALLEL_TX_EDGE_RISING ? ctx->offset_rising : ctx->offset_falling;

    pio_sm_set_enabled(ctx->pio, ctx->sm, false);
    pio_sm_clear_fifos(ctx->pio, ctx->sm);
    pio_sm_restart(ctx->pio, ctx->sm);

    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_out_pins(&c, PARALLEL_TX_DATA_BASE_PIN, PARALLEL_TX_DATA_PIN_COUNT);
    sm_config_set_sideset(&c, 1, false, false);
    sm_config_set_sideset_pins(&c, PARALLEL_TX_CLK_PIN);
    sm_config_set_out_shift(&c, true, false, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&c, (float)ctx->pio_clkdiv);
    sm_config_set_wrap(&c, offset, offset + 1u);

    pio_sm_init(ctx->pio, ctx->sm, offset, &c);
    pio_sm_set_consecutive_pindirs(
        ctx->pio, ctx->sm, PARALLEL_TX_DATA_BASE_PIN, PARALLEL_TX_DATA_PIN_COUNT, true);
    pio_sm_set_consecutive_pindirs(ctx->pio, ctx->sm, PARALLEL_TX_CLK_PIN, 1, true);
    pio_sm_set_pins_with_mask(
        ctx->pio,
        ctx->sm,
        0,
        (((1u << PARALLEL_TX_DATA_PIN_COUNT) - 1u) << PARALLEL_TX_DATA_BASE_PIN) |
            (1u << PARALLEL_TX_CLK_PIN));
}

static uint32_t dma_block_count(uint32_t word_count) {
    return (word_count + PARALLEL_TX_DMA_CHUNK_WORDS - 1u) / PARALLEL_TX_DMA_CHUNK_WORDS;
}

static uint32_t dma_block_words(uint32_t total_words, uint32_t block_index) {
    const uint32_t consumed = block_index * PARALLEL_TX_DMA_CHUNK_WORDS;
    uint32_t remaining = total_words - consumed;
    if (remaining > PARALLEL_TX_DMA_CHUNK_WORDS) {
        remaining = PARALLEL_TX_DMA_CHUNK_WORDS;
    }
    return remaining;
}

static uint dma_chunk_index(uint32_t block_index) {
    return block_index % PARALLEL_TX_DMA_CHUNK_COUNT;
}

static dma_channel_config data_dma_config(parallel_tx_t *ctx, uint chunk, bool chain_to_next) {
    const uint chan = (uint)ctx->dma_chan[chunk];
    dma_channel_config cfg = dma_channel_get_default_config(chan);
    channel_config_set_transfer_data_size(&cfg, DMA_SIZE_32);
    channel_config_set_read_increment(&cfg, true);
    channel_config_set_write_increment(&cfg, false);
    channel_config_set_dreq(&cfg, pio_get_dreq(ctx->pio, ctx->sm, true));
    channel_config_set_ring(&cfg, false, PARALLEL_TX_DMA_CHUNK_ADDR_BITS);
    channel_config_set_high_priority(&cfg, true);
    if (chain_to_next) {
        channel_config_set_chain_to(&cfg, (uint)ctx->dma_chan[(chunk + 1u) % PARALLEL_TX_DMA_CHUNK_COUNT]);
    } else {
        channel_config_set_chain_to(&cfg, chan);
    }
    return cfg;
}

static void configure_dma_chunk(parallel_tx_t *ctx, uint32_t block_index, bool chain_to_next, bool start) {
    const uint chunk = dma_chunk_index(block_index);
    const uint chan = (uint)ctx->dma_chan[chunk];
    dma_channel_config cfg = data_dma_config(ctx, chunk, chain_to_next);
    const uint32_t words = dma_block_words(ctx->config.burst_words, block_index);
    dma_channel_configure(
        chan,
        &cfg,
        &ctx->pio->txf[ctx->sm],
        ctx->buffer[chunk],
        dma_encode_transfer_count(words),
        start);
    ctx->active_dma_words[chunk] = words;
}

static void configure_all_dma_chunks(parallel_tx_t *ctx) {
    const bool finite_within_first_cycle = ctx->total_dma_blocks <= PARALLEL_TX_DMA_CHUNK_COUNT;
    for (uint chunk = 0; chunk < PARALLEL_TX_DMA_CHUNK_COUNT; ++chunk) {
        bool chain_to_next = true;
        uint32_t block_index = chunk;
        if (finite_within_first_cycle && block_index >= ctx->total_dma_blocks) {
            block_index = ctx->total_dma_blocks - 1u;
            chain_to_next = false;
        } else if (finite_within_first_cycle && block_index == ctx->total_dma_blocks - 1u) {
            chain_to_next = false;
        }
        configure_dma_chunk(ctx, block_index, chain_to_next, false);
    }
}

static void arm_final_dma_chunk(parallel_tx_t *ctx) {
    if (ctx->total_dma_blocks == 0) {
        return;
    }
    const uint32_t final_block = ctx->total_dma_blocks - 1u;
    configure_dma_chunk(ctx, final_block, false, false);
}

static void finish_from_irq(parallel_tx_t *ctx) {
    ctx->running = false;
    ctx->finishing = true;
}

static void dma_irq0_handler(void) {
    parallel_tx_t *ctx = irq_ctx;
    if (ctx == NULL || ctx->dma_chan[0] < 0) {
        return;
    }

    for (uint chunk = 0; chunk < PARALLEL_TX_DMA_CHUNK_COUNT; ++chunk) {
        const uint chan = (uint)ctx->dma_chan[chunk];
        const uint32_t mask = 1u << chan;
        if ((dma_hw->ints0 & mask) == 0) {
            continue;
        }
        dma_hw->ints0 = mask;

        if (!ctx->running) {
            continue;
        }

        const uint32_t block_index = ctx->dma_blocks;
        ctx->dma_blocks++;
        ctx->samples_sent += dma_block_words(ctx->config.burst_words, block_index);

        if (ctx->total_dma_blocks > PARALLEL_TX_DMA_CHUNK_COUNT &&
            ctx->dma_blocks == ctx->total_dma_blocks - 2u) {
            arm_final_dma_chunk(ctx);
        }

        if (ctx->dma_blocks >= ctx->total_dma_blocks) {
            ctx->active_dma_channels = 0;
            finish_from_irq(ctx);
        }
    }
}

void parallel_tx_init(parallel_tx_t *ctx, PIO pio, uint sm) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->buffer = tx_buffer;
    ctx->pio = pio;
    ctx->sm = sm;
    for (uint chunk = 0; chunk < PARALLEL_TX_DMA_CHUNK_COUNT; ++chunk) {
        ctx->dma_chan[chunk] = dma_claim_unused_channel(true);
    }
    ctx->config.mode = PARALLEL_TX_MODE_COUNTER16;
    ctx->config.edge = PARALLEL_TX_EDGE_RISING;
    ctx->config.clk_hz = PARALLEL_TX_DEFAULT_CLK_HZ;
    ctx->config.seed = 1;
    ctx->config.burst_words = PARALLEL_TX_BUFFER_WORDS;
    apply_clock_plan(ctx);

    build_programs();
    init_marker_pin();
    ctx->offset_rising = pio_add_program(pio, &rising_program);
    ctx->offset_falling = pio_add_program(pio, &falling_program);

    irq_ctx = ctx;
    for (uint chunk = 0; chunk < PARALLEL_TX_DMA_CHUNK_COUNT; ++chunk) {
        dma_channel_set_irq0_enabled((uint)ctx->dma_chan[chunk], true);
    }
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq0_handler);
    irq_set_enabled(DMA_IRQ_0, true);

    parallel_tx_all_gpio_inputs_pulldown();
}

void parallel_tx_set_config(parallel_tx_t *ctx, const parallel_tx_config_t *config) {
    const bool restart = ctx->running;
    if (restart) {
        parallel_tx_stop(ctx);
    }

    ctx->config = *config;
    normalize_config(&ctx->config);
    apply_clock_plan(ctx);

    if (restart) {
        parallel_tx_start(ctx);
    }
}

void parallel_tx_start(parallel_tx_t *ctx) {
    parallel_tx_config_t config = ctx->config;
    normalize_config(&config);
    ctx->config = config;
    apply_clock_plan(ctx);
    ctx->rng_state = ctx->config.seed;
    ctx->counter_value = ctx->config.counter_start;
    ctx->samples_loaded = 0;
    ctx->samples_sent = 0;
    ctx->samples_remaining = ctx->config.burst_words;
    for (uint chunk = 0; chunk < PARALLEL_TX_DMA_CHUNK_COUNT; ++chunk) {
        ctx->active_dma_words[chunk] = 0;
    }
    ctx->active_dma_channels = 0;
    ctx->total_dma_blocks = dma_block_count(ctx->config.burst_words);
    ctx->final_dma_block_words = dma_block_words(ctx->config.burst_words, ctx->total_dma_blocks - 1u);
    ctx->finishing = false;
    ctx->marker_active = true;
    ctx->dma_blocks = 0;

    const uint32_t preload_words =
        ctx->config.burst_words > PARALLEL_TX_BUFFER_WORDS ? PARALLEL_TX_BUFFER_WORDS : ctx->config.burst_words;
    if (preload_words == 0) {
        return;
    }
    fill_buffer(ctx, 0, preload_words);
    ctx->samples_remaining = 0;
    ctx->active_dma_channels = 1;
    configure_all_dma_chunks(ctx);

    init_marker_pin();
    configure_sm(ctx);
    init_pins_for_pio(ctx->pio);
    ctx->running = true;
    gpio_put(PARALLEL_TX_MARKER_PIN, 1);
    pio_sm_set_enabled(ctx->pio, ctx->sm, true);
    dma_channel_start((uint)ctx->dma_chan[0]);
}

void parallel_tx_stop(parallel_tx_t *ctx) {
    ctx->running = false;
    for (uint i = 0; i < PARALLEL_TX_DMA_CHUNK_COUNT; ++i) {
        if (ctx->dma_chan[i] >= 0) {
            dma_channel_abort((uint)ctx->dma_chan[i]);
            dma_hw->ints0 = 1u << (uint)ctx->dma_chan[i];
        }
    }
    pio_sm_set_enabled(ctx->pio, ctx->sm, false);
    pio_sm_clear_fifos(ctx->pio, ctx->sm);
    pio_sm_restart(ctx->pio, ctx->sm);
    gpio_put(PARALLEL_TX_MARKER_PIN, 0);
    ctx->finishing = false;
    ctx->marker_active = false;
    parallel_tx_all_gpio_inputs_pulldown();
}

void parallel_tx_task(parallel_tx_t *ctx) {
    if (!ctx->finishing) {
        return;
    }
    for (uint chunk = 0; chunk < PARALLEL_TX_DMA_CHUNK_COUNT; ++chunk) {
        if (ctx->dma_chan[chunk] >= 0 && dma_channel_is_busy((uint)ctx->dma_chan[chunk])) {
            return;
        }
    }
    if (!pio_sm_is_tx_fifo_empty(ctx->pio, ctx->sm)) {
        return;
    }
    pio_sm_set_enabled(ctx->pio, ctx->sm, false);
    pio_sm_restart(ctx->pio, ctx->sm);
    gpio_put(PARALLEL_TX_MARKER_PIN, 0);
    ctx->finishing = false;
    ctx->marker_active = false;
    parallel_tx_all_gpio_inputs_pulldown();
}

void parallel_tx_get_status(parallel_tx_t *ctx, parallel_tx_status_t *status) {
    status->running = ctx->running;
    status->config = ctx->config;
    status->rng_state = ctx->rng_state;
    status->counter_value = ctx->counter_value;
    status->samples_loaded = ctx->samples_loaded;
    status->samples_sent = ctx->samples_sent;
    status->samples_remaining = ctx->samples_remaining;
    status->dma_blocks = ctx->dma_blocks;
    status->sys_clk_hz = ctx->sys_clk_hz;
    status->actual_clk_hz = ctx->actual_clk_hz;
    status->pio_clkdiv = ctx->pio_clkdiv;
    status->dma_busy = false;
    for (uint chunk = 0; chunk < PARALLEL_TX_DMA_CHUNK_COUNT; ++chunk) {
        status->dma_busy |=
            ctx->dma_chan[chunk] >= 0 && dma_channel_is_busy((uint)ctx->dma_chan[chunk]);
    }
    status->pio_fifo_empty = pio_sm_is_tx_fifo_empty(ctx->pio, ctx->sm);
}
