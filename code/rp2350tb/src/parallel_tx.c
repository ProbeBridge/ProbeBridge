#include "parallel_tx.h"

#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio_instructions.h"
#include "pico/stdlib.h"

static parallel_tx_t *irq_ctx;

static uint16_t rising_instructions[4];
static uint16_t falling_instructions[4];

static const struct pio_program rising_program = {
    .instructions = rising_instructions,
    .length = 4,
    .origin = -1,
};

static const struct pio_program falling_program = {
    .instructions = falling_instructions,
    .length = 4,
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
    return clk_hz;
}

static void normalize_config(parallel_tx_config_t *config) {
    if (config->mode != PARALLEL_TX_MODE_RANDOM16) {
        config->mode = PARALLEL_TX_MODE_COUNTER16;
    }
    if (config->edge != PARALLEL_TX_EDGE_FALLING) {
        config->edge = PARALLEL_TX_EDGE_RISING;
    }
    config->clk_hz = sanitize_clk_hz(config->clk_hz);
    if (config->seed == 0) {
        config->seed = 1;
    }
}

static void build_programs(void) {
    rising_instructions[0] = pio_encode_pull(false, true) | pio_encode_sideset(1, 0);
    rising_instructions[1] = pio_encode_out(pio_pins, 16) | pio_encode_sideset(1, 1);
    rising_instructions[2] = pio_encode_nop() | pio_encode_sideset(1, 1);
    rising_instructions[3] = pio_encode_nop() | pio_encode_sideset(1, 0);

    falling_instructions[0] = pio_encode_pull(false, true) | pio_encode_sideset(1, 1);
    falling_instructions[1] = pio_encode_out(pio_pins, 16) | pio_encode_sideset(1, 0);
    falling_instructions[2] = pio_encode_nop() | pio_encode_sideset(1, 0);
    falling_instructions[3] = pio_encode_nop() | pio_encode_sideset(1, 1);
}

static void fill_buffer(parallel_tx_t *ctx, uint buffer_index) {
    uint32_t *buffer = ctx->buffer[buffer_index];

    if (ctx->config.mode == PARALLEL_TX_MODE_RANDOM16) {
        for (uint32_t i = 0; i < PARALLEL_TX_BUFFER_WORDS; ++i) {
            ctx->rng_state = parallel_tx_random_next(ctx->rng_state);
            buffer[i] = ctx->rng_state & 0xffffu;
        }
    } else {
        for (uint32_t i = 0; i < PARALLEL_TX_BUFFER_WORDS; ++i) {
            buffer[i] = ctx->counter_value;
            ctx->counter_value++;
        }
    }
    ctx->samples_loaded += PARALLEL_TX_BUFFER_WORDS;
}

static float compute_clkdiv(uint32_t clk_hz) {
    const float sys_hz = (float)clock_get_hz(clk_sys);
    float clkdiv = sys_hz / ((float)clk_hz * 4.0f);
    if (clkdiv < 1.0f) {
        clkdiv = 1.0f;
    }
    if (clkdiv > 65535.0f) {
        clkdiv = 65535.0f;
    }
    return clkdiv;
}

static void init_pins_for_pio(PIO pio) {
    for (uint pin = PARALLEL_TX_DATA_BASE_PIN;
         pin < PARALLEL_TX_DATA_BASE_PIN + PARALLEL_TX_DATA_PIN_COUNT;
         ++pin) {
        pio_gpio_init(pio, pin);
    }
    pio_gpio_init(pio, PARALLEL_TX_CLK_PIN);
}

static void release_pins_to_sio(void) {
    for (uint pin = PARALLEL_TX_DATA_BASE_PIN;
         pin < PARALLEL_TX_DATA_BASE_PIN + PARALLEL_TX_DATA_PIN_COUNT;
         ++pin) {
        gpio_init(pin);
        gpio_put(pin, 0);
        gpio_set_dir(pin, GPIO_OUT);
    }
    gpio_init(PARALLEL_TX_CLK_PIN);
    gpio_put(PARALLEL_TX_CLK_PIN, 0);
    gpio_set_dir(PARALLEL_TX_CLK_PIN, GPIO_OUT);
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
    sm_config_set_clkdiv(&c, compute_clkdiv(ctx->config.clk_hz));
    sm_config_set_wrap(&c, offset, offset + 3u);

    pio_sm_init(ctx->pio, ctx->sm, offset, &c);
    pio_sm_set_consecutive_pindirs(
        ctx->pio, ctx->sm, PARALLEL_TX_DATA_BASE_PIN, PARALLEL_TX_DATA_PIN_COUNT, true);
    pio_sm_set_consecutive_pindirs(ctx->pio, ctx->sm, PARALLEL_TX_CLK_PIN, 1, true);
    pio_sm_set_pins_with_mask(
        ctx->pio,
        ctx->sm,
        0,
        ((1u << PARALLEL_TX_DATA_PIN_COUNT) - 1u) << PARALLEL_TX_DATA_BASE_PIN);
}

static void configure_dma_channel(parallel_tx_t *ctx, uint index, bool start) {
    const uint chan = (uint)ctx->dma_chan[index];
    const uint next = (uint)ctx->dma_chan[index ^ 1u];
    dma_channel_config cfg = dma_channel_get_default_config(chan);
    channel_config_set_transfer_data_size(&cfg, DMA_SIZE_32);
    channel_config_set_read_increment(&cfg, true);
    channel_config_set_write_increment(&cfg, false);
    channel_config_set_dreq(&cfg, pio_get_dreq(ctx->pio, ctx->sm, true));
    channel_config_set_chain_to(&cfg, next);
    dma_channel_configure(
        chan,
        &cfg,
        &ctx->pio->txf[ctx->sm],
        ctx->buffer[index],
        PARALLEL_TX_BUFFER_WORDS,
        start);
}

static void dma_irq0_handler(void) {
    parallel_tx_t *ctx = irq_ctx;
    if (ctx == NULL || ctx->dma_chan[0] < 0 || ctx->dma_chan[1] < 0) {
        return;
    }

    for (uint i = 0; i < 2u; ++i) {
        const uint chan = (uint)ctx->dma_chan[i];
        const uint32_t mask = 1u << chan;
        if ((dma_hw->ints0 & mask) == 0) {
            continue;
        }
        dma_hw->ints0 = mask;

        if (!ctx->running) {
            continue;
        }

        ctx->dma_blocks++;
        fill_buffer(ctx, i);
        dma_channel_set_read_addr(chan, ctx->buffer[i], false);
        dma_channel_set_trans_count(chan, PARALLEL_TX_BUFFER_WORDS, false);
    }
}

void parallel_tx_init(parallel_tx_t *ctx, PIO pio, uint sm) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->pio = pio;
    ctx->sm = sm;
    ctx->dma_chan[0] = dma_claim_unused_channel(true);
    ctx->dma_chan[1] = dma_claim_unused_channel(true);
    ctx->config.mode = PARALLEL_TX_MODE_COUNTER16;
    ctx->config.edge = PARALLEL_TX_EDGE_RISING;
    ctx->config.clk_hz = PARALLEL_TX_DEFAULT_CLK_HZ;
    ctx->config.seed = 1;

    build_programs();
    init_pins_for_pio(pio);
    ctx->offset_rising = pio_add_program(pio, &rising_program);
    ctx->offset_falling = pio_add_program(pio, &falling_program);

    irq_ctx = ctx;
    dma_channel_set_irq0_enabled((uint)ctx->dma_chan[0], true);
    dma_channel_set_irq0_enabled((uint)ctx->dma_chan[1], true);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq0_handler);
    irq_set_enabled(DMA_IRQ_0, true);

    release_pins_to_sio();
}

void parallel_tx_set_config(parallel_tx_t *ctx, const parallel_tx_config_t *config) {
    const bool restart = ctx->running;
    if (restart) {
        parallel_tx_stop(ctx);
    }

    ctx->config = *config;
    normalize_config(&ctx->config);

    if (restart) {
        parallel_tx_start(ctx);
    }
}

void parallel_tx_start(parallel_tx_t *ctx) {
    parallel_tx_config_t config = ctx->config;
    normalize_config(&config);
    ctx->config = config;
    ctx->rng_state = ctx->config.seed;
    ctx->counter_value = ctx->config.counter_start;
    ctx->samples_loaded = 0;
    ctx->dma_blocks = 0;

    init_pins_for_pio(ctx->pio);
    configure_sm(ctx);
    fill_buffer(ctx, 0);
    fill_buffer(ctx, 1);
    configure_dma_channel(ctx, 0, false);
    configure_dma_channel(ctx, 1, false);
    ctx->running = true;
    pio_sm_set_enabled(ctx->pio, ctx->sm, true);
    dma_channel_start((uint)ctx->dma_chan[0]);
}

void parallel_tx_stop(parallel_tx_t *ctx) {
    ctx->running = false;
    for (uint i = 0; i < 2u; ++i) {
        if (ctx->dma_chan[i] >= 0) {
            dma_channel_abort((uint)ctx->dma_chan[i]);
            dma_hw->ints0 = 1u << (uint)ctx->dma_chan[i];
        }
    }
    pio_sm_set_enabled(ctx->pio, ctx->sm, false);
    pio_sm_clear_fifos(ctx->pio, ctx->sm);
    pio_sm_restart(ctx->pio, ctx->sm);
    release_pins_to_sio();
}

void parallel_tx_get_status(parallel_tx_t *ctx, parallel_tx_status_t *status) {
    status->running = ctx->running;
    status->config = ctx->config;
    status->rng_state = ctx->rng_state;
    status->counter_value = ctx->counter_value;
    status->samples_loaded = ctx->samples_loaded;
    status->dma_blocks = ctx->dma_blocks;
    status->dma_busy =
        (ctx->dma_chan[0] >= 0 && dma_channel_is_busy((uint)ctx->dma_chan[0])) ||
        (ctx->dma_chan[1] >= 0 && dma_channel_is_busy((uint)ctx->dma_chan[1]));
    status->pio_fifo_empty = pio_sm_is_tx_fifo_empty(ctx->pio, ctx->sm);
}
