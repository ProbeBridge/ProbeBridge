#ifndef PARALLEL_TX_H
#define PARALLEL_TX_H

#include <stdbool.h>
#include <stdint.h>

#include "hardware/pio.h"

#define PARALLEL_TX_DATA_BASE_PIN 0u
#define PARALLEL_TX_DATA_PIN_COUNT 16u
#define PARALLEL_TX_CLK_PIN 22u
#define PARALLEL_TX_MARKER_PIN 28u
#define PARALLEL_TX_DEFAULT_CLK_HZ 1000000u
#define PARALLEL_TX_MAX_CLK_HZ 40000000u
#define PARALLEL_TX_TARGET_SYS_CLK_HZ 150000000u
#define PARALLEL_TX_MAX_SYS_CLK_HZ 160000000u
#define PARALLEL_TX_BUFFER_WORDS 65536u
#define PARALLEL_TX_DMA_CHUNK_WORDS 8192u
#define PARALLEL_TX_DMA_CHUNK_COUNT (PARALLEL_TX_BUFFER_WORDS / PARALLEL_TX_DMA_CHUNK_WORDS)
#define PARALLEL_TX_DMA_CHUNK_ADDR_BITS 15u

typedef enum {
    PARALLEL_TX_MODE_COUNTER16 = 0,
    PARALLEL_TX_MODE_RANDOM16 = 1,
    PARALLEL_TX_MODE_WAVEFORM16 = 2,
} parallel_tx_mode_t;

typedef enum {
    PARALLEL_TX_EDGE_RISING = 0,
    PARALLEL_TX_EDGE_FALLING = 1,
} parallel_tx_edge_t;

typedef struct {
    parallel_tx_mode_t mode;
    parallel_tx_edge_t edge;
    uint32_t clk_hz;
    uint32_t seed;
    uint16_t counter_start;
    uint32_t burst_words;
} parallel_tx_config_t;

typedef struct {
    bool running;
    parallel_tx_config_t config;
    uint32_t rng_state;
    uint16_t counter_value;
    uint32_t samples_loaded;
    uint32_t samples_sent;
    uint32_t samples_remaining;
    uint32_t dma_blocks;
    uint32_t sys_clk_hz;
    uint32_t actual_clk_hz;
    uint16_t pio_clkdiv;
    bool dma_busy;
    bool pio_fifo_empty;
} parallel_tx_status_t;

typedef struct {
    uint32_t (*buffer)[PARALLEL_TX_DMA_CHUNK_WORDS];
    PIO pio;
    uint sm;
    uint offset_rising;
    uint offset_falling;
    int dma_chan[PARALLEL_TX_DMA_CHUNK_COUNT];
    volatile bool running;
    parallel_tx_config_t config;
    uint32_t rng_state;
    uint16_t counter_value;
    uint32_t samples_loaded;
    uint32_t sys_clk_hz;
    uint32_t actual_clk_hz;
    uint16_t pio_clkdiv;
    volatile uint32_t samples_sent;
    volatile uint32_t samples_remaining;
    volatile uint32_t active_dma_words[PARALLEL_TX_DMA_CHUNK_COUNT];
    volatile uint32_t active_dma_channels;
    volatile bool finishing;
    volatile bool marker_active;
    uint32_t dma_blocks;
    uint32_t total_dma_blocks;
    uint32_t final_dma_block_words;
} parallel_tx_t;

void parallel_tx_init(parallel_tx_t *ctx, PIO pio, uint sm);
void parallel_tx_set_config(parallel_tx_t *ctx, const parallel_tx_config_t *config);
void parallel_tx_start(parallel_tx_t *ctx);
void parallel_tx_stop(parallel_tx_t *ctx);
void parallel_tx_task(parallel_tx_t *ctx);
void parallel_tx_get_status(parallel_tx_t *ctx, parallel_tx_status_t *status);
void parallel_tx_all_gpio_inputs_pulldown(void);
bool parallel_tx_write_buffer(parallel_tx_t *ctx, uint32_t offset, const uint16_t *samples, uint32_t count);
void parallel_tx_clear_buffer(parallel_tx_t *ctx, uint16_t value);

uint32_t parallel_tx_random_next(uint32_t state);

#endif
