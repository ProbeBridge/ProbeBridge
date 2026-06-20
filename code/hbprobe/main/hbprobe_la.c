#include "hbprobe_la.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/bitscrambler.h"
#include "driver/bitscrambler_loopback.h"
#include "driver/dedic_gpio.h"
#include "driver/ledc.h"
#include "driver/parlio_rx.h"
#include "driver/parlio_tx.h"
#include "driver/rmt_tx.h"
#include "driver/spi_master.h"
#include "hbprobe_dedicated_io.h"
#include "hbprobe_dap.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_ipc.h"
#include "esp_private/esp_clk.h"
#include "esp_rom_gpio.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_private/dma2d.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/gpio_types.h"
#include "hal/bitscrambler_peri_select.h"
#include "hal/dma2d_types.h"
#include "hal/dedic_gpio_cpu_ll.h"
#include "soc/gpio_struct.h"
#include "soc/gpio_sig_map.h"
#include "soc/dma2d_channel.h"
#include "soc/cache_struct.h"
#include "soc/soc_caps.h"
#include "tusb.h"
#include "device/usbd_pvt.h"

static const char *TAG = "hbprobe_la";

BITSCRAMBLER_PROGRAM(s_la_rx_chmajor_4s_16ch_program, "la_rx_chmajor_4s_16ch");
BITSCRAMBLER_PROGRAM(s_la_rx_chmajor_8s_8ch_program, "la_rx_chmajor_8s_8ch");

#define HBPROBE_LA_VERSION 1U
#define HBPROBE_LA_CHANNEL_COUNT 16U
#define HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ (10U * 1000U * 1000U)
#define HBPROBE_LA_DEFAULT_CHANNEL_MASK 0x0000FFFFU
#define HBPROBE_LA_RAW_BLOCK_SIZE 4096U
#define HBPROBE_LA_RAW_BLOCK_COUNT 4U
#define HBPROBE_LA_COMP_BLOCK_SIZE 65536U
#define HBPROBE_LA_COMP_BLOCK_COUNT 32U
#define HBPROBE_LA_USB_BLOCK_SIZE 8192U
#define HBPROBE_LA_USB_BLOCK_COUNT 3U
#define HBPROBE_LA_USB_START_PREALLOC_COUNT 1U
#define HBPROBE_LA_ENCODE_TASK_PRIORITY 12U
#define HBPROBE_LA_SYNC_TASK_PRIORITY 10U
#define HBPROBE_LA_USB_TASK_PRIORITY 9U
#define HBPROBE_LA_USB_AGGREGATE_MAX_FRAMES 8U
#define HBPROBE_LA_USB_AGGREGATE_WAIT_TICKS pdMS_TO_TICKS(2)
#define HBPROBE_LA_USB_DMA_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT)
#define HBPROBE_LA_EP_IN_BENCH_DEFAULT_BUFFER_BYTES (4U * 1024U * 1024U)
#define HBPROBE_LA_EP_IN_BENCH_DEFAULT_BLOCK_BYTES 65024U
#define HBPROBE_LA_EP_IN_BENCH_MIN_BLOCK_BYTES 512U
#define HBPROBE_LA_EP_IN_BENCH_MAX_BLOCK_BYTES 65024U
#define HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_DIRECT 0U
#define HBPROBE_LA_EP_IN_BENCH_SOURCE_INTERNAL_DMA 1U
#define HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_RING 2U
#define HBPROBE_LA_EP_IN_BENCH_MAX_EPS 2U
#define HBPROBE_LA_EP_IN_BENCH_BLOCK_FREE 0U
#define HBPROBE_LA_EP_IN_BENCH_BLOCK_SYNCING 1U
#define HBPROBE_LA_EP_IN_BENCH_BLOCK_READY 2U
#define HBPROBE_LA_EP_IN_BENCH_BLOCK_IN_FLIGHT 3U
#define HBPROBE_LA_EP_IN_BENCH_BLOCK_MAGIC 0x42495045U
#define HBPROBE_LA_EP_IN_BENCH_BLOCK_HEADER_BYTES 32U

#define HBPROBE_LA_PIN_PROFILE_PRODUCT_16CH 0U
#define HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_8CH_DEBUG 1U
#ifndef HBPROBE_LA_PIN_PROFILE
#define HBPROBE_LA_PIN_PROFILE HBPROBE_LA_PIN_PROFILE_PRODUCT_16CH
#endif

#define HBPROBE_LA_RX_CLK_OUT_GPIO GPIO_NUM_23
#if HBPROBE_LA_PIN_PROFILE == HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_8CH_DEBUG
#define HBPROBE_LA_RAW_MEM_DEFAULT_RX_CLK_IN_GPIO GPIO_NUM_36
#define HBPROBE_LA_HW_PATTERN_TX_CLK_OUT_GPIO GPIO_NUM_23
#define HBPROBE_LA_PATTERN_GPIO_MASK ((1UL << 20) | (1UL << 21) | (1UL << 22) | (1UL << 2))
#else
#define HBPROBE_LA_RAW_MEM_DEFAULT_RX_CLK_IN_GPIO GPIO_NUM_16
#define HBPROBE_LA_HW_PATTERN_TX_CLK_OUT_GPIO GPIO_NUM_17
#define HBPROBE_LA_PATTERN_GPIO_MASK ((1UL << 26) | (1UL << 27) | (1UL << 28) | (1UL << 29))
#endif
#define HBPROBE_LA_PATTERN_CLOCK_COUNT 4U
#define HBPROBE_LA_PATTERN_CLOCK_BASE_HZ (20U * 1000U * 1000U)
#define HBPROBE_LA_AUTO_RAW_SAFE_BYTES_PER_SEC (20U * 1024U * 1024U)
#define HBPROBE_LA_COMP_RLE_QUEUE_ATTEMPT_THRESHOLD_PCT 50U
#define HBPROBE_LA_COMP_QUEUE_FORCE_THRESHOLD_PCT 75U
#define HBPROBE_LA_COMP_AUTO_FORCE_RAW_BLOCKS 128U
#define HBPROBE_LA_COMP_RLE_EARLY_ABORT_PCT 90U
#define HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE HBPROBE_LA_RAW_BLOCK_SIZE
#define HBPROBE_LA_CACHE_LINE_SIZE 64U
#define HBPROBE_LA_FRAME_MAGIC 0x314C4248U
#define HBPROBE_LA_FRAME_HEADER_SIZE 48U
#define HBPROBE_LA_CHANNEL_HEADER_SIZE 12U
#define HBPROBE_LA_WORD_RLE_UNIT_BYTES 8U
#define HBPROBE_LA_WORD_RLE_MAX_VARINT_BYTES 5U
#define HBPROBE_LA_WORD_RLE_MAX_ENTRY_BYTES \
    (HBPROBE_LA_WORD_RLE_UNIT_BYTES + HBPROBE_LA_WORD_RLE_MAX_VARINT_BYTES)
#define HBPROBE_LA_RAW_PACK_IMPL_REFERENCE 0U
#define HBPROBE_LA_RAW_PACK_IMPL_DIRECT 1U
#define HBPROBE_LA_RAW_PACK_IMPL_LUT 2U
#define HBPROBE_LA_RAW_PAIR_LUT_ENTRIES 65536U
#define HBPROBE_LA_RAW_PAIR_LUT_BYTES (HBPROBE_LA_RAW_PAIR_LUT_ENTRIES * sizeof(uint16_t))
#define HBPROBE_LA_RAW_PACK_SELFTEST_RAW_LEN 256U
#define HBPROBE_LA_PACK_BENCH_DEFAULT_ITERATIONS 200U
#define HBPROBE_LA_PACK_BENCH_MAX_ITERATIONS 5000U
#define HBPROBE_LA_RLE_BENCH_DEFAULT_ITERATIONS 500U
#define HBPROBE_LA_RLE_BENCH_MAX_ITERATIONS 5000U
#define HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ (40U * 1000U * 1000U)
#define HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_CLOCK_HZ (10U * 1000U * 1000U)
#define HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_BURST_BYTES 64U
#define HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_GAP_BITS 8U
#define HBPROBE_LA_RLE_BENCH_DEFAULT_PSRAM_BYTES (1024U * 1024U)
#define HBPROBE_LA_RLE_BENCH_FRAME_BYTES 8192U
#define HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S 1U
#define HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S 2U
#define HBPROBE_LA_RLE_BENCH_SCENARIO_SPI_DENSE 1U
#define HBPROBE_LA_RLE_BENCH_CODEC_BITWISE 0U
#define HBPROBE_LA_RLE_BENCH_CODEC_ENTROPY_FAST 1U
#define HBPROBE_LA_RLE_BENCH_ENTROPY_SAMPLE_UNITS 128U
#define HBPROBE_LA_RLE_BENCH_ENTROPY_RAW_RATIO_NUM 3U
#define HBPROBE_LA_RLE_BENCH_ENTROPY_RAW_RATIO_DEN 4U
#define HBPROBE_LA_RAW_MEM_DEFAULT_BUFFER_BYTES (4U * 1024U * 1024U)
#define HBPROBE_LA_RAW_MEM_DEFAULT_RX_BYTES HBPROBE_LA_RAW_BLOCK_SIZE
#define HBPROBE_LA_RAW_MEM_MAX_RX_BYTES 32768U
#define HBPROBE_LA_RAW_MEM_DIRECT_DEFAULT_BUFFER_BYTES (64U * 1024U)
#define HBPROBE_LA_RAW_MEM_DIRECT_MAX_INTERNAL_BYTES (128U * 1024U)
#define HBPROBE_LA_RAW_MEM_DIRECT_SETUP_DESC_GUARD 4096U
#define HBPROBE_LA_RAW_MEM_DIRECT_SEGMENT_MAX 4096U
#define HBPROBE_LA_RAW_MEM_DATA_WIDTH_DEFAULT HBPROBE_LA_CHANNEL_COUNT
#define HBPROBE_LA_RAW_MEM_BITSCRAMBLER_LAYOUT_DEFAULT HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S
#define HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS 10U
#define HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS 100U
#define HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_WORD_BITS 64U
#define HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES (32U * 1024U)
#define HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES (128U * 1024U)
#define HBPROBE_LA_WORD_RLE_PATH_CHANNEL_MAJOR_DIRECT 0U
#define HBPROBE_LA_WORD_RLE_PATH_CPU_DEINTERLEAVE_BS 1U
#define HBPROBE_LA_WORD_RLE_PATH_DMA2D_4BPP_GATHER 2U
#define HBPROBE_LA_WORD_RLE_PATH_DMA2D_PAIR_GATHER 3U
#define HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT 4U
#define HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT_DUAL 5U
#define HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT_DUAL_ENTROPY 6U
#define HBPROBE_LA_WORD_RLE_PATH_PAIR_WORD_DIRECT 7U
#define HBPROBE_LA_WORD_RLE_PATH_PAIR_WORD_DIRECT_DUAL_ENTROPY 8U
#define HBPROBE_LA_WORD_RLE_PATH_CPU_CHANNEL_MAJOR_PACK 9U
#define HBPROBE_LA_WORD_RLE_PATH_PRLE_PAIR_FRAME_AB 10U
#define HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT 11U
#define HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT_DUAL_ENTROPY 12U
#define HBPROBE_LA_WORD_RLE_PATH_MAX HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT_DUAL_ENTROPY
#define HBPROBE_LA_WORD_RLE_ENTROPY_SAMPLE_WORDS 8U
#define HBPROBE_LA_WORD_RLE_DMA2D_DESC_COUNT HBPROBE_LA_CHANNEL_COUNT
#define HBPROBE_LA_PRLE_BENCH_DEFAULT_PSRAM_BYTES (4U * 1024U * 1024U)
#define HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES HBPROBE_LA_RAW_BLOCK_SIZE
#define HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT 8U
#define HBPROBE_LA_PRLE_BENCH_FRAME_BYTES 8192U
#define HBPROBE_LA_PRLE_ZC_BLOCK_BYTES 32256U
#define HBPROBE_LA_PRLE_ZC_PAIR_RAW_FRAME_BYTES \
    (HBPROBE_LA_FRAME_HEADER_SIZE + \
     ((HBPROBE_LA_CHANNEL_COUNT / 2U) * \
      (HBPROBE_LA_CHANNEL_HEADER_SIZE + \
       (HBPROBE_LA_PRLE_ZC_BLOCK_BYTES / (HBPROBE_LA_CHANNEL_COUNT / 2U)))))
#define HBPROBE_LA_PRLE_ZC_FRAME_BYTES HBPROBE_LA_PRLE_ZC_PAIR_RAW_FRAME_BYTES
#define HBPROBE_LA_PRLE_ZC_DEFAULT_BLOCK_COUNT 6U
#define HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_TARGET_COUNT 5U
#define HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_MIN_COUNT 2U
#define HBPROBE_LA_PRLE_ZC_DEFAULT_PAYLOAD_BYTES \
    (HBPROBE_LA_PRLE_ZC_BLOCK_BYTES * HBPROBE_LA_PRLE_ZC_DEFAULT_BLOCK_COUNT)
#define HBPROBE_LA_PRLE_ZC_MAX_PAYLOAD_BYTES HBPROBE_LA_PRLE_ZC_DEFAULT_PAYLOAD_BYTES
#define HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE 0U
#define HBPROBE_LA_PRLE_BLOCK_SCRATCH_ENCODE 0U
#define HBPROBE_LA_PRLE_ZC_COMPACT_STAGE_BYTES (11U * 1024U)
#define HBPROBE_LA_PRLE_ZC_STAGE_BYTES \
    (HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE ? \
     HBPROBE_LA_PRLE_ZC_COMPACT_STAGE_BYTES : \
     (HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + HBPROBE_LA_PRLE_ZC_FRAME_BYTES))
#define HBPROBE_LA_PRLE_USB_STREAM_DMA_BUF_BYTES \
    (HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + HBPROBE_LA_PRLE_ZC_FRAME_BYTES)
#define HBPROBE_LA_PRLE_USB_STREAM_BOUNCE 0U
#define HBPROBE_LA_PRLE_DIRECT_WARMUP_RINGS 2ULL
#define HBPROBE_LA_PRLE_DMA2D_MIN_BYTES 4096U
#define HBPROBE_LA_PRLE_MODE_COPY_PARTIAL 0U
#define HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_PAIR 1U
#define HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK 2U
#define HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT 2U
#define HBPROBE_LA_PRLE_BLOCK_ACTIVE_WORKER_COUNT 2U
#define HBPROBE_LA_PRLE_BLOCK_WORKER_CORE 1U
#define HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT 0U
#define HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE 0U
#define HBPROBE_LA_PRLE_BLOCK_NONBLOCK_STAGE_ACQUIRE 0U
#define HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS 1U
#define HBPROBE_LA_PRLE_ENCODER_OWNED_DMA2D 1U
#define HBPROBE_LA_PRLE_WORKER_BYTE_RING 1U
#define HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT 2U
#define HBPROBE_LA_PRLE_MARKER_CH2_DMA_SLOT_WAIT 1U
#define HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT \
    (HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT ? 1U : HBPROBE_LA_PRLE_BLOCK_ACTIVE_WORKER_COUNT)
#define HBPROBE_LA_PRLE_BACKLOG_WATERMARK_FREE_BLOCKS 3U
#define HBPROBE_LA_PRLE_PAIR_FRAME_MAGIC 0x3150525AU
#define HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT 0x00000002U
#define HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S 0x00000004U
#define HBPROBE_LA_PRLE_ENCODE_TASK_PRIORITY 12U
#define HBPROBE_LA_PRLE_PSRAM_WRITER_TASK_PRIORITY 14U
#define HBPROBE_LA_PRLE_PAIR_TASK_PRIORITY 13U
#define HBPROBE_LA_PRLE_STOP_TASK_PRIORITY 15U
#define HBPROBE_LA_PRLE_USB_STREAM_TASK_PRIORITY 14U
#define HBPROBE_LA_PRLE_PSRAM_STAGE_BYTES (32U * 1024U)
#define HBPROBE_LA_PRLE_BENCH_PSRAM_SEGMENT_BYTES HBPROBE_LA_PRLE_PSRAM_STAGE_BYTES
#define HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS 2U
#define HBPROBE_LA_PRLE_BENCH_MAX_ACTIVE_CHANNELS 16U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_MAGIC 0x424C5250U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES 64U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_BYTES HBPROBE_LA_EP_IN_BENCH_DEFAULT_BLOCK_BYTES
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE 0U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING 1U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_READY 2U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT 3U
#define HBPROBE_LA_PRLE_PSRAM_STATIC_STAGING_BLOCK_COUNT 2U
#define HBPROBE_LA_PRLE_PSRAM_LEGACY_STAGING_BLOCK_COUNT 4U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_ACTIVE_STAGE_COUNT \
    (HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE ? 6U : 4U)
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_STAGING_BLOCK_COUNT 9U
#define HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT \
    HBPROBE_LA_PRLE_PSRAM_BLOCK_STAGING_BLOCK_COUNT
#define HBPROBE_LA_PRLE_PSRAM_FULL_STOP_MIN_FREE_BLOCKS 4U
#define HBPROBE_LA_PRLE_PSRAM_FULL_STOP_MAX_FREE_BLOCKS 16U
#define HBPROBE_LA_PRLE_PSRAM_FULL_STOP_DIVISOR 16U
#define HBPROBE_LA_PRLE_FULL_STOP_REASON_NONE 0U
#define HBPROBE_LA_PRLE_FULL_STOP_REASON_HIGH_WATER 1U
#define HBPROBE_LA_PRLE_FULL_STOP_REASON_NO_FREE_BLOCK 2U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_FINAL 0x00000001U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_STOP 0x00000002U
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP 0x00000004U
#define HBPROBE_LA_PRLE_HOT_TICK_RING_COUNT 16U
#define HBPROBE_LA_PRLE_ENTROPY_SAMPLE_WORDS 64U
#define HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_NUM 3U
#define HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_DEN 4U
#define HBPROBE_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES 120U
#define HBPROBE_LA_PRLE_BS_IN_LOW 94U
#define HBPROBE_LA_PRLE_BS_READ_NONE 0U
#define HBPROBE_LA_PRLE_BS_READ_32 3U
#define HBPROBE_LA_PRLE_BS_WRITE_NONE 0U
#define HBPROBE_LA_PRLE_BS_WRITE_32 3U
#define HBPROBE_LA_PRLE_BS_OPCODE_NOP 0x00C00000UL
#define HBPROBE_LA_PRLE_BS_OPCODE_JMP_LOOP 0x0001005FUL
#define HBPROBE_LA_RAW_MEM_CLOCK_INTERNAL 0U
#define HBPROBE_LA_RAW_MEM_CLOCK_EXTERNAL 1U
#if HBPROBE_LA_PIN_PROFILE == HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_8CH_DEBUG
#define HBPROBE_LA_MARKER_CALLBACK_GPIO GPIO_NUM_26
#define HBPROBE_LA_MARKER_SEGMENT_GPIO GPIO_NUM_27
#define HBPROBE_LA_MARKER_STOP_LATENCY_GPIO GPIO_NUM_32
#define HBPROBE_LA_MARKER_STOP_BODY_GPIO GPIO_NUM_33
#define HBPROBE_LA_START_TRIGGER_GPIO GPIO_NUM_48
#else
#define HBPROBE_LA_MARKER_CALLBACK_GPIO GPIO_NUM_0
#define HBPROBE_LA_MARKER_SEGMENT_GPIO GPIO_NUM_1
#define HBPROBE_LA_MARKER_STOP_LATENCY_GPIO GPIO_NUM_10
#define HBPROBE_LA_MARKER_STOP_BODY_GPIO GPIO_NUM_18
#define HBPROBE_LA_START_TRIGGER_GPIO GPIO_NUM_19
#endif
#define HBPROBE_LA_HW_PATTERN_KIND_NONE 0U
#define HBPROBE_LA_HW_PATTERN_KIND_SPI 1U
#define HBPROBE_LA_HW_PATTERN_KIND_UART 2U
#define HBPROBE_LA_HW_PATTERN_KIND_PWM 3U
#define HBPROBE_LA_HW_PATTERN_KIND_COUNTER 4U
#define HBPROBE_LA_HW_PATTERN_KIND_COUNTER12 5U
#define HBPROBE_LA_HW_PATTERN_KIND_I2C 6U
#define HBPROBE_LA_HW_PATTERN_KIND_WALKING16 7U
#define HBPROBE_LA_HW_PATTERN_KIND_COUNTER16 8U
#define HBPROBE_LA_HW_PATTERN_KIND_GRAY16 9U
#define HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK 10U
#define HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK 11U
#define HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK 12U
#define HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK 13U
#define HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK 14U
#define HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK 15U
#define HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK 16U
#define HBPROBE_LA_HW_PATTERN_KIND_COUNTER8CLK 17U
#define HBPROBE_LA_HW_PATTERN_DEFAULT_SPI_CLOCK_HZ (1U * 1000U * 1000U)
#define HBPROBE_LA_HW_PATTERN_DEFAULT_I2C_CLOCK_HZ (100U * 1000U)
#define HBPROBE_LA_HW_PATTERN_DEFAULT_UART_BAUD 115200U
#define HBPROBE_LA_HW_PATTERN_SPI_HOST SPI3_HOST
#define HBPROBE_LA_HW_PATTERN_UART_RMT_RESOLUTION_HZ (10U * 1000U * 1000U)
#define HBPROBE_LA_HW_PATTERN_UART_PAYLOAD_BYTES 16U
#define HBPROBE_LA_HW_PATTERN_UART_SYMBOLS (HBPROBE_LA_HW_PATTERN_UART_PAYLOAD_BYTES * 5U)
#define HBPROBE_LA_HW_PATTERN_COUNTER4_BYTES 256U
#define HBPROBE_LA_HW_PATTERN_COUNTER12_BITS 12U
#define HBPROBE_LA_HW_PATTERN_COUNTER12_SAMPLES (1U << HBPROBE_LA_HW_PATTERN_COUNTER12_BITS)
#define HBPROBE_LA_HW_PATTERN_COUNTER12_BYTES (HBPROBE_LA_HW_PATTERN_COUNTER12_SAMPLES * 2U)
#define HBPROBE_LA_HW_PATTERN_COUNTER16_SAMPLES (1U << 16)
#define HBPROBE_LA_HW_PATTERN_COUNTER16_BYTES (HBPROBE_LA_HW_PATTERN_COUNTER16_SAMPLES * 2U)
#define HBPROBE_LA_HW_PATTERN_COUNTER15_BITS 15U
#define HBPROBE_LA_HW_PATTERN_COUNTER15_SAMPLES (1U << HBPROBE_LA_HW_PATTERN_COUNTER15_BITS)
#define HBPROBE_LA_HW_PATTERN_COUNTER15_BYTES (HBPROBE_LA_HW_PATTERN_COUNTER15_SAMPLES * 2U)
#define HBPROBE_LA_HW_PATTERN_COUNTER14_BITS 14U
#define HBPROBE_LA_HW_PATTERN_DENSITY_SAMPLES 1024U
#define HBPROBE_LA_HW_PATTERN_DENSITY_BYTES (HBPROBE_LA_HW_PATTERN_DENSITY_SAMPLES * 2U)
#define HBPROBE_LA_HW_PATTERN_WALKING16_SAMPLES 16U
#define HBPROBE_LA_HW_PATTERN_WALKING16_BYTES (HBPROBE_LA_HW_PATTERN_WALKING16_SAMPLES * 2U)
#define HBPROBE_LA_HW_PATTERN_I2C_DATA_BYTES 4U
#define HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE 0xFFFFFFFFU
#define HBPROBE_LA_HOT_ATTR FORCE_IRAM_ATTR __attribute__((optimize("O3")))
#define HBPROBE_LA_PRLE_HOT_ATTR HBPROBE_LA_HOT_ATTR

#ifndef HBPROBE_LA_USE_REFERENCE_RAW_PACK
#define HBPROBE_LA_USE_REFERENCE_RAW_PACK 0
#endif

typedef enum {
    HBPROBE_LA_BLOCK_FREE = 0,
    HBPROBE_LA_BLOCK_FILLING,
    HBPROBE_LA_BLOCK_READY_UNSYNCED,
    HBPROBE_LA_BLOCK_SYNCING,
    HBPROBE_LA_BLOCK_READY_SYNCED,
    HBPROBE_LA_BLOCK_USB_IN_FLIGHT,
} hbprobe_la_block_state_t;

typedef enum {
    HBPROBE_LA_ENCODING_RAW = 0,
    HBPROBE_LA_ENCODING_RLE = 1,
    HBPROBE_LA_ENCODING_WORD_RLE = 2,
} hbprobe_la_encoding_t;

typedef enum {
    HBPROBE_LA_COMP_AUTO = 0,
    HBPROBE_LA_COMP_RAW = 1,
    HBPROBE_LA_COMP_RLE = 2,
} hbprobe_la_comp_policy_t;

typedef enum {
    HBPROBE_LA_BENCH_OFF = 0,
    HBPROBE_LA_BENCH_RX_COUNT_ONLY = 1,
    HBPROBE_LA_BENCH_RX_MEMCPY_ONLY = 2,
    HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY = 3,
    HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM = 4,
    HBPROBE_LA_BENCH_RAW_MEM_DIRECT_INTERNAL_DMA = 5,
    HBPROBE_LA_BENCH_RAW_MEM_DIRECT_PSRAM_DMA = 6,
    HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM = 7,
} hbprobe_la_bench_mode_t;

typedef enum {
    HBPROBE_LA_GPIO_TRIGGER_MODE_IDLE = 0,
    HBPROBE_LA_GPIO_TRIGGER_MODE_CAPTURE = 1,
} hbprobe_la_gpio_trigger_mode_t;

typedef enum {
    HBPROBE_LA_GPIO_TRIGGER_EDGE_RISING = 0,
    HBPROBE_LA_GPIO_TRIGGER_EDGE_FALLING = 1,
    HBPROBE_LA_GPIO_TRIGGER_EDGE_EITHER = 2,
} hbprobe_la_gpio_trigger_edge_t;

typedef enum {
    HBPROBE_LA_RAW_MEM_DIRECT_OFF = 0,
    HBPROBE_LA_RAW_MEM_DIRECT_INTERNAL = 1,
    HBPROBE_LA_RAW_MEM_DIRECT_PSRAM = 2,
} hbprobe_la_raw_mem_direct_mode_t;

typedef enum {
    HBPROBE_LA_RAW_MEM_STOP_NONE = 0,
    HBPROBE_LA_RAW_MEM_STOP_TARGET = 1,
    HBPROBE_LA_RAW_MEM_STOP_BUFFER_FULL = 2,
    HBPROBE_LA_RAW_MEM_STOP_GPIO_TRIGGER = 3,
} hbprobe_la_raw_mem_stop_reason_t;

typedef enum {
    HBPROBE_LA_RAW_MEM_SETUP_IDLE = 0,
    HBPROBE_LA_RAW_MEM_SETUP_ALLOC_REQUESTED = 1,
    HBPROBE_LA_RAW_MEM_SETUP_ALLOC_OK = 2,
    HBPROBE_LA_RAW_MEM_SETUP_POINTER_OK = 3,
    HBPROBE_LA_RAW_MEM_SETUP_PARLIO_READY = 4,
    HBPROBE_LA_RAW_MEM_SETUP_RECEIVE_ENTERED = 5,
    HBPROBE_LA_RAW_MEM_SETUP_RECEIVE_OK = 6,
    HBPROBE_LA_RAW_MEM_SETUP_STARTED = 7,
    HBPROBE_LA_RAW_MEM_SETUP_FIRST_CALLBACK = 8,
    HBPROBE_LA_RAW_MEM_SETUP_RUNNING = 9,
    HBPROBE_LA_RAW_MEM_SETUP_AUTO_STOP_REQUESTED = 10,
    HBPROBE_LA_RAW_MEM_SETUP_STOP_DONE = 11,
} hbprobe_la_raw_mem_setup_stage_t;

typedef enum {
    HBPROBE_LA_START_STAGE_IDLE = 0,
    HBPROBE_LA_START_STAGE_WAIT_USB_IDLE = 1,
    HBPROBE_LA_START_STAGE_CREATE_PARLIO = 2,
    HBPROBE_LA_START_STAGE_START_BITSCRAMBLER = 3,
    HBPROBE_LA_START_STAGE_PREALLOC_USB = 4,
    HBPROBE_LA_START_STAGE_ALLOC_CAPTURE = 5,
    HBPROBE_LA_START_STAGE_RESET_QUEUES = 6,
    HBPROBE_LA_START_STAGE_ENABLE_RX = 7,
    HBPROBE_LA_START_STAGE_START_DELIMITER = 8,
    HBPROBE_LA_START_STAGE_RECEIVE = 9,
    HBPROBE_LA_START_STAGE_ALLOC_REMAINING_USB = 10,
    HBPROBE_LA_START_STAGE_STARTED = 11,
} hbprobe_la_start_stage_t;

typedef enum {
    HBPROBE_LA_MARKER_CALLBACK = 0,
    HBPROBE_LA_MARKER_SEGMENT = 1,
    HBPROBE_LA_MARKER_STOP_LATENCY = 2,
    HBPROBE_LA_MARKER_STOP_BODY = 3,
    HBPROBE_LA_MARKER_COUNT = 4,
} hbprobe_la_marker_t;

typedef struct {
    uint8_t *data;
    size_t len;
} hbprobe_la_raw_block_t;

typedef struct {
    uint32_t offset;
    uint32_t len;
} hbprobe_la_raw_mem_direct_segment_t;

typedef struct {
    uint8_t *data;
    size_t len;
    uint32_t sequence;
    volatile hbprobe_la_block_state_t state;
} hbprobe_la_comp_block_t;

typedef struct {
    uint8_t *data;
    size_t len;
    uint32_t frames;
    uint32_t generation;
    volatile hbprobe_la_block_state_t state;
} hbprobe_la_usb_block_t;

typedef struct {
    uint32_t channel;
    uint32_t encoding;
    uint32_t initial_level;
    uint32_t encoded_len;
    uint32_t run_count;
    uint32_t header_off;
    uint32_t payload_off;
    uint32_t payload_capacity;
    bool fallback_raw;
    bool ok;
} hbprobe_la_word_rle_channel_record_t;

typedef struct {
    const uint8_t *raw;
    uint32_t group_count;
    uint32_t pair_begin;
    uint32_t pair_end;
    uint32_t channel_mask;
    hbprobe_la_word_rle_channel_record_t *records;
    uint8_t *dst;
    TaskHandle_t owner;
    volatile bool stop;
    esp_err_t result;
} hbprobe_la_word_rle_prod_ctx_t;

typedef struct {
    uint64_t raw_bytes;
    uint64_t compressed_bytes;
    uint64_t usb_bytes;
    uint32_t frames;
    uint32_t rx_overflow;
    uint32_t comp_overflow;
    uint32_t usb_overflow;
    uint32_t last_error;
    uint32_t usb_transfers;
    uint32_t usb_aggregate_frames;
    uint32_t usb_aggregate_max_frames;
    uint32_t usb_aggregate_max_bytes;
    uint32_t usb_submit_count;
    uint32_t usb_complete_count;
    uint32_t usb_stale_complete_count;
    uint32_t usb_double_free_detected;
    uint32_t usb_inflight_high_watermark;
    uint32_t partial_callback_count;
    uint32_t partial_min_bytes;
    uint32_t partial_max_bytes;
    uint64_t partial_total_bytes;
    uint64_t isr_memcpy_bytes;
    uint32_t raw_ring_high_watermark;
    uint32_t comp_ring_high_watermark;
    uint32_t encode_max_us;
    uint32_t encode_avg_us;
    uint64_t encode_total_us;
    uint32_t encode_count;
    uint32_t comp_policy_current;
    uint32_t comp_raw_frame_count;
    uint32_t comp_rle_frame_count;
    uint32_t comp_auto_raw_forced_count;
    uint32_t comp_auto_rle_attempt_count;
    uint32_t comp_rle_rejected_count;
    uint32_t estimated_raw_bytes_per_sec;
    uint32_t auto_raw_safe_limit_bytes_per_sec;
    uint32_t comp_auto_raw_bandwidth_forced_count;
    uint32_t comp_auto_raw_pressure_forced_count;
    uint32_t comp_auto_raw_cooldown_count;
    uint32_t comp_rle_attempt_count;
    uint32_t comp_rle_early_abort_count;
    uint32_t raw_path_avg_us;
    uint32_t raw_path_max_us;
    uint64_t raw_path_total_us;
    uint32_t raw_path_count;
    uint32_t rle_path_avg_us;
    uint32_t rle_path_max_us;
    uint64_t rle_path_total_us;
    uint32_t rle_path_count;
    uint64_t compressed_payload_bytes;
    uint32_t rle_useful_count;
    uint32_t rle_raw_fallback_count;
    uint32_t word_rle_frame_count;
    uint32_t word_rle_last_rle_mask;
    uint32_t word_rle_last_raw_mask;
    uint32_t word_rle_fallback_count;
    uint32_t word_rle_worker_timeout_count;
    uint32_t word_rle_slot_bytes;
    uint32_t raw_pack_impl;
    uint32_t raw_pack_validated;
    uint32_t raw_direct_pack_count;
    uint64_t raw_direct_pack_total_us;
    uint32_t raw_direct_pack_avg_us;
    uint32_t raw_direct_pack_max_us;
    uint32_t raw_lut_pack_count;
    uint64_t raw_lut_pack_total_us;
    uint32_t raw_lut_pack_avg_us;
    uint32_t raw_lut_pack_max_us;
    uint32_t usb_aggregate_min_frames;
    uint64_t usb_aggregate_total_frames;
    uint32_t usb_aggregate_min_bytes;
    uint64_t usb_aggregate_total_bytes;
    uint32_t capture_elapsed_us;
    uint32_t bench_mode;
    uint32_t benchmark_raw_overflow;
    uint64_t callback_total_cycles;
    uint32_t callback_max_cycles;
    uint32_t raw_mem_bench_mode;
    uint32_t raw_mem_target_sample_rate_hz;
    uint64_t raw_mem_bytes_captured;
    uint32_t raw_mem_buffer_bytes;
    uint32_t raw_mem_buffer_overflow;
    uint64_t raw_mem_copy_bytes_total;
    uint32_t raw_mem_checksum;
    uint32_t raw_mem_elapsed_us;
    uint64_t raw_mem_target_bytes;
    uint32_t raw_mem_auto_stop;
    uint32_t raw_mem_auto_stop_reason;
    uint32_t raw_mem_late_callbacks_after_full;
    uint32_t raw_mem_stop_requested_from_isr;
    uint32_t raw_mem_stop_completed_by_task;
    uint32_t raw_mem_capture_done;
    uint32_t raw_mem_capture_duration_us;
    uint32_t raw_mem_rx_bytes;
    uint32_t raw_mem_direct_mode;
    uint32_t raw_mem_indirect_mount;
    uint32_t raw_mem_payload_addr;
    uint32_t raw_mem_payload_size;
    uint32_t raw_mem_payload_caps;
    uint32_t raw_mem_edata_addr_min;
    uint32_t raw_mem_edata_addr_max;
    uint32_t raw_mem_edata_out_of_range_count;
    uint32_t raw_mem_descriptor_wrap_count;
    uint64_t raw_mem_bytes_observed;
    uint64_t raw_mem_start_call_us;
    uint64_t raw_mem_first_callback_us;
    uint64_t raw_mem_last_callback_us;
    uint64_t raw_mem_stop_request_us;
    uint64_t raw_mem_stop_done_us;
    uint64_t raw_mem_bytes_at_first_callback;
    uint64_t raw_mem_bytes_at_last_callback;
} hbprobe_la_counters_t;

#if HBPROBE_LA_PIN_PROFILE == HBPROBE_LA_PIN_PROFILE_J1_LOOPBACK_8CH_DEBUG
static const gpio_num_t s_la_data_gpios[HBPROBE_LA_CHANNEL_COUNT] = {
    GPIO_NUM_46, GPIO_NUM_47, GPIO_NUM_53, GPIO_NUM_54,
    GPIO_NUM_37, GPIO_NUM_24, GPIO_NUM_25, GPIO_NUM_7,
    GPIO_NUM_39, GPIO_NUM_40, GPIO_NUM_41, GPIO_NUM_42,
    GPIO_NUM_43, GPIO_NUM_44, GPIO_NUM_45, GPIO_NUM_11,
};

static const gpio_num_t s_la_loopback_gpios[4] = {
    GPIO_NUM_20, GPIO_NUM_21, GPIO_NUM_22, GPIO_NUM_2,
};

static const gpio_num_t s_la_counter12_gpios[16] = {
    GPIO_NUM_20, GPIO_NUM_21, GPIO_NUM_22, GPIO_NUM_2,
    GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_5, GPIO_NUM_6,
    GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC,
    GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC,
};
#else
static const gpio_num_t s_la_data_gpios[HBPROBE_LA_CHANNEL_COUNT] = {
    GPIO_NUM_39, GPIO_NUM_40, GPIO_NUM_41, GPIO_NUM_42,
    GPIO_NUM_43, GPIO_NUM_44, GPIO_NUM_45, GPIO_NUM_46,
    GPIO_NUM_47, GPIO_NUM_48, GPIO_NUM_49, GPIO_NUM_50,
    GPIO_NUM_52, GPIO_NUM_53, GPIO_NUM_54, GPIO_NUM_11,
};

static const gpio_num_t s_la_loopback_gpios[4] = {
    GPIO_NUM_26, GPIO_NUM_27, GPIO_NUM_28, GPIO_NUM_29,
};

static const gpio_num_t s_la_counter12_gpios[16] = {
    GPIO_NUM_26, GPIO_NUM_27, GPIO_NUM_28, GPIO_NUM_29,
    GPIO_NUM_30, GPIO_NUM_31, GPIO_NUM_32, GPIO_NUM_33,
    GPIO_NUM_20, GPIO_NUM_21, GPIO_NUM_22, GPIO_NUM_6,
    GPIO_NUM_13, GPIO_NUM_14, GPIO_NUM_15, GPIO_NUM_12,
};
#endif

static const ledc_timer_t s_pattern_clock_timers[HBPROBE_LA_PATTERN_CLOCK_COUNT] = {
    LEDC_TIMER_0, LEDC_TIMER_1, LEDC_TIMER_2, LEDC_TIMER_3,
};

static const ledc_channel_t s_pattern_clock_channels[HBPROBE_LA_PATTERN_CLOCK_COUNT] = {
    LEDC_CHANNEL_0, LEDC_CHANNEL_1, LEDC_CHANNEL_2, LEDC_CHANNEL_3,
};

static QueueHandle_t s_raw_free_q;
static QueueHandle_t s_raw_ready_q;
static QueueHandle_t s_comp_free_q;
static QueueHandle_t s_comp_unsynced_q;
static QueueHandle_t s_comp_synced_q;
static QueueHandle_t s_usb_free_q;
static TaskHandle_t s_encode_task;
static TaskHandle_t s_sync_task;
static TaskHandle_t s_usb_task;
static TaskHandle_t s_word_rle_prod_worker0;
static TaskHandle_t s_word_rle_prod_worker1;
static hbprobe_la_word_rle_prod_ctx_t s_word_rle_prod_ctx0;
static hbprobe_la_word_rle_prod_ctx_t s_word_rle_prod_ctx1;
static volatile bool s_word_rle_prod_busy;
static TaskHandle_t s_raw_mem_stop_task;
static TaskHandle_t s_gpio_trigger_task;
static hbprobe_la_raw_block_t s_raw_blocks[HBPROBE_LA_RAW_BLOCK_COUNT];
static hbprobe_la_comp_block_t s_comp_blocks[HBPROBE_LA_COMP_BLOCK_COUNT];
static hbprobe_la_usb_block_t s_usb_blocks[HBPROBE_LA_USB_BLOCK_COUNT];
static parlio_rx_unit_handle_t s_rx_unit;
static parlio_rx_delimiter_handle_t s_rx_delimiter;
static bitscrambler_handle_t s_rx_bitscrambler;
static uint8_t *s_parlio_payload;
static uint32_t s_parlio_payload_bytes;
static uint8_t *s_debug_capture;
static volatile bool s_initialized;
static volatile bool s_active;
static volatile bool s_debug_capture_active;
static volatile bool s_debug_capture_done;
static volatile bool s_usb_open;
static volatile bool s_usb_inflight;
static volatile int s_usb_inflight_idx = -1;
static volatile uint32_t s_usb_inflight_generation;
static volatile uint32_t s_usb_aggregate_frames;
static uint32_t s_usb_stream_generation;
static portMUX_TYPE s_la_state_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_raw_blocks_in_use;
static volatile uint32_t s_comp_blocks_in_use;
static volatile uint32_t s_usb_blocks_in_use;
static volatile uint32_t s_la_start_stage = HBPROBE_LA_START_STAGE_IDLE;
static volatile uint32_t s_la_start_error;
static volatile uint32_t s_la_start_error_line;
static volatile uint32_t s_la_start_result;
static dedic_gpio_bundle_handle_t s_la_marker_bundle;
static volatile bool s_la_marker_ready;
static volatile uint32_t s_la_marker_masks[HBPROBE_LA_MARKER_COUNT];
static int s_la_marker_core_id = -1;
static bool s_la_marker_released_swd_dedicated;
static esp_err_t s_la_marker_init_err = ESP_ERR_INVALID_STATE;
static bool s_la_marker_split_worker_pins;
static dedic_gpio_bundle_handle_t s_la_worker_marker_bundle[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
static volatile uint32_t s_la_worker_marker_masks[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
static int s_la_worker_marker_core_id[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT] = { -1, -1 };
static esp_err_t s_la_worker_marker_init_err[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT] = {
    ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_STATE
};
static volatile bool s_la_dma_marker_ready;
static volatile uint32_t s_la_dma_marker_active_count;
static bool s_la_start_trigger_active;
static hbprobe_la_comp_policy_t s_comp_policy = HBPROBE_LA_COMP_AUTO;
static uint32_t s_auto_force_raw_blocks;
static uint32_t s_sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
static uint32_t s_channel_mask = HBPROBE_LA_DEFAULT_CHANNEL_MASK;
static uint32_t s_sequence;
static uint32_t s_debug_capture_sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
static uint32_t s_debug_capture_requested_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
static uint32_t s_debug_capture_len;
static uint32_t s_debug_capture_overflow;
static uint32_t s_debug_capture_last_error;
static uint32_t s_loopback_value_mask;
static bool s_loopback_enabled;
static esp_timer_handle_t s_pattern_timer;
static uint32_t s_pattern_mode;
static uint32_t s_pattern_frequency_hz;
static uint32_t s_pattern_value_mask;
static uint32_t s_pattern_step;
static bool s_pattern_enabled;
static bool s_pattern_clock_enabled;
static uint32_t s_pattern_clock_base_hz;
static dedic_gpio_bundle_handle_t s_pattern_dedicated_bundle;
static uint32_t s_pattern_dedicated_out_mask;
static uint32_t s_pattern_dedicated_out_offset;
static esp_err_t s_pattern_dedicated_init_err = ESP_ERR_INVALID_STATE;
static bool s_pattern_dedicated_ready;
static TaskHandle_t s_pattern_task;
static volatile bool s_pattern_task_stop;
static uint32_t s_hw_pattern_requested_kind = HBPROBE_LA_HW_PATTERN_KIND_PWM;
static uint32_t s_hw_pattern_requested_spi_clock_hz =
    HBPROBE_LA_HW_PATTERN_DEFAULT_SPI_CLOCK_HZ;
static uint32_t s_hw_pattern_requested_uart_baud =
    HBPROBE_LA_HW_PATTERN_DEFAULT_UART_BAUD;
static volatile bool s_hw_pattern_enabled;
static volatile bool s_hw_pattern_task_stop;
static TaskHandle_t s_hw_pattern_task;
static spi_device_handle_t s_hw_pattern_spi_device;
static parlio_tx_unit_handle_t s_hw_pattern_counter_tx_unit;
static rmt_channel_handle_t s_hw_pattern_rmt_channel;
static rmt_encoder_handle_t s_hw_pattern_rmt_encoder;
static bool s_hw_pattern_spi_bus_ready;
static uint32_t s_hw_pattern_kind;
static uint32_t s_hw_pattern_spi_clock_hz;
static uint32_t s_hw_pattern_uart_baud;
static volatile uint32_t s_hw_pattern_tx_bytes;
static volatile uint32_t s_hw_pattern_error_count;
static uint32_t s_hw_pattern_last_error;
static uint8_t *s_hw_pattern_dynamic_payload;
static uint32_t s_hw_pattern_dynamic_payload_bytes;
static uint32_t s_hw_pattern_dynamic_payload_caps;
static rmt_symbol_word_t s_hw_pattern_uart_symbols[HBPROBE_LA_HW_PATTERN_UART_SYMBOLS]
    __attribute__((aligned(4)));
static uint8_t s_hw_pattern_counter_payload[HBPROBE_LA_HW_PATTERN_COUNTER12_BYTES]
    __attribute__((aligned(HBPROBE_LA_CACHE_LINE_SIZE)));
static int64_t s_capture_start_us;
static hbprobe_la_counters_t s_counters;
static uint16_t *s_raw_pair_lut;
static bool s_raw_pair_lut_ready;
static esp_err_t s_raw_pack_selftest_result = ESP_ERR_INVALID_STATE;
static uint32_t s_raw_pack_selected_impl = HBPROBE_LA_RAW_PACK_IMPL_REFERENCE;
static bool s_raw_pack_validated;
static uint32_t s_rle_bench_sample_rate_hz = HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
static uint32_t s_rle_bench_spi_clock_hz = HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_CLOCK_HZ;
static uint32_t s_rle_bench_active_channels = HBPROBE_LA_CHANNEL_COUNT;
static uint32_t s_rle_bench_iterations = HBPROBE_LA_RLE_BENCH_DEFAULT_ITERATIONS;
static uint32_t s_rle_bench_spi_burst_bytes = HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_BURST_BYTES;
static uint32_t s_rle_bench_spi_gap_bits = HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_GAP_BITS;
static uint32_t s_rle_bench_psram_bytes = HBPROBE_LA_RLE_BENCH_DEFAULT_PSRAM_BYTES;
static uint32_t s_rle_bench_codec_impl = HBPROBE_LA_RLE_BENCH_CODEC_BITWISE;
static volatile hbprobe_la_bench_mode_t s_bench_mode;
static uint32_t s_bench_raw_write_idx;
static uint32_t s_bench_raw_blocks_seen;
static uint8_t *s_raw_mem_buffer;
static uint32_t s_raw_mem_buffer_bytes;
static uint32_t s_raw_mem_write_offset;
static uint32_t s_raw_mem_requested_buffer_bytes;
static uint8_t *s_raw_mem_direct_payload;
static uint32_t s_raw_mem_direct_payload_bytes;
static uint32_t s_raw_mem_requested_direct_payload_bytes;
static uint32_t s_raw_mem_direct_payload_caps;
static uintptr_t s_raw_mem_last_edata_addr;
static hbprobe_la_raw_mem_direct_segment_t
    s_raw_mem_direct_segments[HBPROBE_LA_RAW_MEM_DIRECT_SEGMENT_MAX];
static volatile uint32_t s_raw_mem_direct_segment_count;
static volatile uint64_t s_raw_mem_direct_segment_bytes;
static uint64_t s_raw_mem_target_bytes;
static uint32_t s_raw_mem_rx_bytes = HBPROBE_LA_RAW_MEM_DEFAULT_RX_BYTES;
static uint32_t s_raw_mem_data_width = HBPROBE_LA_RAW_MEM_DATA_WIDTH_DEFAULT;
static uint32_t s_raw_mem_bitscrambler_layout = HBPROBE_LA_RAW_MEM_BITSCRAMBLER_LAYOUT_DEFAULT;
static uint32_t s_raw_mem_captured_data_width = HBPROBE_LA_RAW_MEM_DATA_WIDTH_DEFAULT;
static uint32_t s_raw_mem_captured_bitscrambler_layout = HBPROBE_LA_RAW_MEM_BITSCRAMBLER_LAYOUT_DEFAULT;
static uint32_t s_raw_mem_clock_mode = HBPROBE_LA_RAW_MEM_CLOCK_INTERNAL;
static gpio_num_t s_raw_mem_rx_clk_in_gpio = HBPROBE_LA_RAW_MEM_DEFAULT_RX_CLK_IN_GPIO;
static parlio_sample_edge_t s_raw_mem_sample_edge = PARLIO_SAMPLE_EDGE_POS;
static bool s_raw_mem_auto_stop;
static volatile bool s_raw_mem_stop_requested;
static volatile bool s_raw_mem_stop_completed;
static volatile int64_t s_raw_mem_stop_request_us;
static bool s_raw_mem_setup_only;
static volatile uint32_t s_raw_mem_setup_stage;
static uint32_t s_raw_mem_setup_error;
static uint32_t s_raw_mem_setup_error_line;
static uint32_t s_raw_mem_payload_alloc_ok;
static uint32_t s_raw_mem_psram_free_before;
static uint32_t s_raw_mem_psram_largest_before;
static uint32_t s_raw_mem_psram_free_after_alloc;
static uint32_t s_raw_mem_psram_largest_after_alloc;
static uint32_t s_raw_mem_receive_call_entered;
static uint32_t s_raw_mem_receive_call_result;
static volatile uint32_t s_raw_mem_first_callback_seen;
static uint32_t s_raw_mem_est_descriptor_count;
static uint32_t s_raw_mem_est_descriptor_max_len;
static uint8_t s_raw_mem_read_bounce[1024];
static uint32_t s_word_rle_bench_word_bits = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_WORD_BITS;
static uint32_t s_word_rle_bench_iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
static uint32_t s_word_rle_bench_internal_bytes = HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
static uint32_t s_word_rle_bench_path = HBPROBE_LA_WORD_RLE_PATH_CHANNEL_MAJOR_DIRECT;
static EXT_RAM_BSS_ATTR uint8_t s_prle_static_direct_payload[HBPROBE_LA_PRLE_ZC_MAX_PAYLOAD_BYTES]
    __attribute__((aligned(HBPROBE_LA_CACHE_LINE_SIZE)));
static EXT_RAM_BSS_ATTR uint8_t s_prle_static_frame[HBPROBE_LA_PRLE_ZC_FRAME_BYTES]
    __attribute__((aligned(HBPROBE_LA_CACHE_LINE_SIZE)));
static EXT_RAM_BSS_ATTR uint8_t s_prle_static_output_stages[HBPROBE_LA_PRLE_PSRAM_STATIC_STAGING_BLOCK_COUNT]
                                         [HBPROBE_LA_PRLE_PSRAM_STAGE_BYTES]
    __attribute__((aligned(HBPROBE_LA_CACHE_LINE_SIZE)));

static uint8_t *hbprobe_la_prle_static_output_stage_ptr(uint32_t idx)
{
    return idx < HBPROBE_LA_PRLE_PSRAM_STATIC_STAGING_BLOCK_COUNT ?
        s_prle_static_output_stages[idx] : NULL;
}

static bool hbprobe_la_prle_output_stage_ptr_is_static(const uint8_t *ptr)
{
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_PSRAM_STATIC_STAGING_BLOCK_COUNT; i++) {
        if (ptr == s_prle_static_output_stages[i]) {
            return true;
        }
    }
    return false;
}

typedef struct {
    uint32_t payload_off;
    uint32_t encoded_len;
    uint32_t run_count;
    uint8_t initial_level;
    uint8_t encoding;
    uint8_t aux;
    bool aborted;
    bool ok;
} hbprobe_la_prle_pair_record_t;

typedef struct {
    const uint8_t *raw;
    uint32_t group_count;
    uint32_t pair_begin;
    uint32_t pair_end;
    uint32_t pair_stride;
    uint8_t *dst;
    size_t slot_capacity;
    hbprobe_la_prle_pair_record_t *records;
    uint32_t entropy_checked_mask;
    uint32_t entropy_raw_force_mask;
    TaskHandle_t owner;
    volatile bool stop;
    esp_err_t result;
} hbprobe_la_prle_pair_prod_ctx_t;

typedef struct {
    uint8_t *data;
    uint32_t block_idx;
    uint32_t payload_bytes;
    uint32_t frame_count;
    uint32_t flags;
    uint32_t write_offset;
    uint32_t write_len;
    uint64_t sequence;
    bool final_chunk;
} hbprobe_la_prle_output_stage_t;

typedef struct {
    bool seen;
    uint32_t count;
    uint64_t first;
    uint64_t last;
    uint64_t max_seen;
    uint64_t expected;
    uint32_t missing_count;
    uint32_t error_count;
    uint32_t duplicate_count;
} hbprobe_la_prle_sequence_diag_t;

typedef struct {
    bool valid;
    uint32_t stage_idx;
    uint64_t sequence;
} hbprobe_la_prle_writer_pending_t;

typedef struct {
    bool open;
    uint32_t block_idx;
    uint32_t payload_bytes;
    uint32_t frame_count;
    uint32_t flags;
    uint64_t block_sequence;
} hbprobe_la_prle_writer_block_t;

typedef struct {
    uint32_t idx;
    uint64_t sequence;
} hbprobe_la_prle_block_work_item_t;

typedef enum {
    HBPROBE_LA_PRLE_HOT_ISR_DIRECT_QUEUE = 0,
    HBPROBE_LA_PRLE_HOT_RAW_MSYNC,
    HBPROBE_LA_PRLE_HOT_PAIR_ENCODE,
    HBPROBE_LA_PRLE_HOT_PAIR_LOCAL,
    HBPROBE_LA_PRLE_HOT_PAIR_WAIT,
    HBPROBE_LA_PRLE_HOT_FRAME_COMPACT,
    HBPROBE_LA_PRLE_HOT_APPEND,
    HBPROBE_LA_PRLE_HOT_STAGE_ACQUIRE,
    HBPROBE_LA_PRLE_HOT_STAGE_COPY,
    HBPROBE_LA_PRLE_HOT_STAGE_FINALIZE,
    HBPROBE_LA_PRLE_HOT_PSRAM_WRITER,
    HBPROBE_LA_PRLE_HOT_USB_SUBMIT,
    HBPROBE_LA_PRLE_HOT_PAIR_ENTROPY_PRECHECK,
    HBPROBE_LA_PRLE_HOT_PAIR_RLE_EMIT,
    HBPROBE_LA_PRLE_HOT_PAIR_RAW_EMIT,
    HBPROBE_LA_PRLE_HOT_COUNT,
} hbprobe_la_prle_hot_accum_id_t;

typedef enum {
    HBPROBE_LA_PRLE_CACHE_ENTROPY = 0,
    HBPROBE_LA_PRLE_CACHE_RLE_EMIT,
    HBPROBE_LA_PRLE_CACHE_RAW_EMIT,
    HBPROBE_LA_PRLE_CACHE_STAGE_COPY,
    HBPROBE_LA_PRLE_CACHE_PSRAM_WRITER,
    HBPROBE_LA_PRLE_CACHE_FINAL_MSYNC,
    HBPROBE_LA_PRLE_CACHE_GROUP_RAW_APPEND,
    HBPROBE_LA_PRLE_CACHE_COUNT,
} hbprobe_la_prle_cache_scope_t;

typedef struct {
    uint64_t total_cycles;
    uint32_t max_cycles;
    uint32_t count;
} hbprobe_la_prle_hot_accum_t;

typedef struct {
    uint32_t l1_hit;
    uint32_t l1_miss;
    uint32_t l2_hit;
    uint32_t l2_miss;
    uint32_t l2_rd;
    uint32_t l2_wr;
} hbprobe_la_prle_cache_sample_t;

typedef struct {
    uint32_t count;
    uint32_t l1_hit;
    uint32_t l1_miss;
    uint32_t l2_hit;
    uint32_t l2_miss;
    uint32_t l2_rd;
    uint32_t l2_wr;
} hbprobe_la_prle_cache_accum_t;

typedef struct {
    uint32_t sequence;
    uint32_t raw_len;
    uint32_t frame_len;
    uint32_t t_queue_pop;
    uint32_t t_msync_done;
    uint32_t t_encode_start;
    uint32_t t_encode_done;
    uint32_t t_append_done;
    uint32_t t_total_done;
    uint32_t rle_mask;
    uint32_t raw_mask;
} hbprobe_la_prle_hot_tick_record_t;

typedef struct {
    QueueHandle_t raw_free_q;
    QueueHandle_t raw_ready_q;
    QueueHandle_t output_stage_free_q;
    QueueHandle_t output_stage_ready_q;
    QueueHandle_t block_ready_q[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    TaskHandle_t encode_task;
    TaskHandle_t stop_task;
    TaskHandle_t psram_writer_task;
    TaskHandle_t pair_worker0;
    TaskHandle_t pair_worker1;
    TaskHandle_t block_workers[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    hbprobe_la_raw_block_t raw_blocks[HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT];
    uint8_t *frame;
    uint32_t frame_bytes;
    uint8_t *psram;
    uint32_t psram_bytes;
    uint8_t *psram_block_state;
    uint8_t *psram_block_header;
    uint8_t *psram_block_staging;
    hbprobe_la_prle_output_stage_t output_stages[HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT];
    uint8_t *block_worker_scratch[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t block_worker_scratch_bytes;
    uint32_t output_stage_bytes;
    uint32_t psram_block_staging_index;
    uint32_t psram_block_staging_count;
    uint32_t psram_block_output_stage_indices[HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT];
    uint32_t psram_block_bytes;
    uint32_t psram_block_payload_bytes;
    uint32_t psram_block_count;
    uint32_t psram_block_write_index;
    uint32_t psram_worker_block_start[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_worker_block_count[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_worker_write_index[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_worker_free_count[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_worker_open_block[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_worker_payload_offset[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_worker_frame_count[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_worker_flags[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint64_t psram_worker_block_sequence[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    bool psram_worker_block_open[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t psram_block_payload_offset;
    uint32_t psram_block_frames;
    uint32_t psram_block_ready_count;
    uint32_t psram_block_free_count;
    uint32_t psram_block_finalized_count;
    uint32_t psram_block_header_write_count;
    uint32_t psram_block_header_error_count;
    uint32_t psram_block_frame_split_count;
    uint32_t psram_block_padding_bytes;
    uint32_t psram_block_overflow_count;
    uint64_t psram_block_next_sequence;
    bool psram_block_open;
    uint8_t *direct_payload;
    uint32_t direct_payload_bytes;
    bool direct_payload_heap;
    uint32_t requested_mode;
    uint32_t requested_direct_payload_bytes;
    uint32_t direct_block_bytes;
    uint32_t direct_block_count;
    uint64_t direct_warmup_bytes;
    volatile uint64_t direct_next_block_byte;
    uint32_t direct_next_block_idx;
    uint32_t direct_origin_offset;
    bool direct_origin_valid;
    volatile uint32_t direct_completed_blocks;
    volatile uint32_t direct_encoded_blocks;
    dma2d_pool_handle_t dma2d_pool;
    uint8_t *dma2d_tx_desc;
    uint8_t *dma2d_rx_desc;
    uint32_t requested_psram_bytes;
    uint32_t requested_active_channels;
    uint32_t requested_target_bytes;
    uint32_t requested_cache_counters;
    uint32_t requested_force_rle_validation;
    uint32_t requested_force_group_raw_validation;
    uint32_t requested_pair_raw_mask;
    uint32_t requested_physical_config_valid;
    uint32_t requested_physical_enabled_mask;
    uint32_t requested_physical_raw_mask;
    uint32_t resolved_map_valid;
    uint32_t resolved_map_version;
    uint32_t resolved_map_error;
    uint32_t resolved_physical_enabled_mask;
    uint32_t resolved_physical_raw_mask;
    uint32_t resolved_valid_logical_mask;
    uint32_t resolved_padding_logical_mask;
    uint32_t resolved_active_channels;
    uint32_t resolved_pair_raw_mask;
    uint8_t resolved_logical_to_physical[HBPROBE_LA_CHANNEL_COUNT];
    uint8_t resolved_physical_to_logical[HBPROBE_LA_CHANNEL_COUNT];
    uint8_t runtime_bs_program[HBPROBE_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES];
    uint32_t runtime_bs_program_valid;
    volatile bool stop_requested;
    volatile bool stop_completed;
    volatile bool encode_task_stop;
    volatile bool psram_writer_stop;
    volatile uint32_t raw_blocks_in_use;
    uint64_t start_us;
    uint64_t stop_us;
    hbprobe_la_prle_bench_info_t info;
    hbprobe_la_prle_hot_accum_t hot_accum[HBPROBE_LA_PRLE_HOT_COUNT];
    hbprobe_la_prle_cache_accum_t cache_accum[HBPROBE_LA_PRLE_CACHE_COUNT];
    hbprobe_la_prle_hot_tick_record_t hot_ticks[HBPROBE_LA_PRLE_HOT_TICK_RING_COUNT];
    volatile uint32_t hot_tick_write_index;
    volatile uint32_t hot_tick_count;
    volatile uint32_t cache_counter_enabled;
    volatile uint32_t cache_counter_overflow_count;
    volatile uint32_t hot_pair_worker_used;
    volatile uint32_t hot_pair_worker_timeout_count;
    volatile uint32_t hot_stage_acquire_fail_count;
    volatile uint32_t entropy_precheck_count;
    volatile uint32_t entropy_precheck_raw_forced_count;
    volatile uint32_t entropy_precheck_rle_allowed_count;
    volatile uint32_t profile_pair_rle_emit_count;
    volatile uint32_t profile_pair_rle_abort_count;
    volatile uint32_t profile_pair_raw_emit_count;
    volatile uint32_t profile_pair_raw_entropy_count;
    volatile uint32_t profile_group_raw_fast_count;
    volatile uint32_t profile_compact_memmove_count;
    volatile uint32_t profile_compact_memmove_bytes;
    volatile bool block_worker_stop;
    volatile uint32_t block_worker_active_count;
    volatile uint32_t block_direct_alloc_fail_count;
    volatile uint32_t block_direct_frame_count;
    volatile uint32_t block_worker_route_count[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    volatile uint32_t block_worker_consumed_count[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    volatile uint32_t block_worker_queue_high_watermark[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t block_worker_blocks[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint64_t block_worker_total_us[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t block_worker_max_us[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint64_t block_worker_encode_us[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint32_t block_worker_encode_max_us[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
    uint64_t block_direct_psram_us;
    uint32_t block_direct_psram_max_us;
    uint64_t block_direct_msync_us;
    uint32_t block_direct_msync_max_us;
} hbprobe_la_prle_state_t;

static hbprobe_la_prle_state_t s_prle_state;
static hbprobe_la_prle_pair_prod_ctx_t s_prle_pair_ctx0;
static hbprobe_la_prle_pair_prod_ctx_t s_prle_pair_ctx1;
#define s_prle_raw_free_q (s_prle_state.raw_free_q)
#define s_prle_raw_ready_q (s_prle_state.raw_ready_q)
#define s_prle_output_stage_free_q (s_prle_state.output_stage_free_q)
#define s_prle_output_stage_ready_q (s_prle_state.output_stage_ready_q)
#define s_prle_block_ready_q (s_prle_state.block_ready_q)
#define s_prle_encode_task (s_prle_state.encode_task)
#define s_prle_stop_task (s_prle_state.stop_task)
#define s_prle_psram_writer_task (s_prle_state.psram_writer_task)
#define s_prle_pair_worker0 (s_prle_state.pair_worker0)
#define s_prle_pair_worker1 (s_prle_state.pair_worker1)
#define s_prle_block_workers (s_prle_state.block_workers)
#define s_prle_raw_blocks (s_prle_state.raw_blocks)
#define s_prle_frame (s_prle_state.frame)
#define s_prle_frame_bytes (s_prle_state.frame_bytes)
#define s_prle_psram (s_prle_state.psram)
#define s_prle_psram_bytes (s_prle_state.psram_bytes)
#define s_prle_psram_block_state (s_prle_state.psram_block_state)
#define s_prle_psram_block_header (s_prle_state.psram_block_header)
#define s_prle_psram_block_staging (s_prle_state.psram_block_staging)
#define s_prle_output_stages (s_prle_state.output_stages)
#define s_prle_block_worker_scratch (s_prle_state.block_worker_scratch)
#define s_prle_block_worker_scratch_bytes (s_prle_state.block_worker_scratch_bytes)
#define s_prle_output_stage_bytes (s_prle_state.output_stage_bytes)
#define s_prle_psram_block_staging_index (s_prle_state.psram_block_staging_index)
#define s_prle_psram_block_staging_count (s_prle_state.psram_block_staging_count)
#define s_prle_psram_block_output_stage_indices (s_prle_state.psram_block_output_stage_indices)
#define s_prle_psram_block_bytes (s_prle_state.psram_block_bytes)
#define s_prle_psram_block_payload_bytes (s_prle_state.psram_block_payload_bytes)
#define s_prle_psram_block_count (s_prle_state.psram_block_count)
#define s_prle_psram_block_write_index (s_prle_state.psram_block_write_index)
#define s_prle_psram_worker_block_start (s_prle_state.psram_worker_block_start)
#define s_prle_psram_worker_block_count (s_prle_state.psram_worker_block_count)
#define s_prle_psram_worker_write_index (s_prle_state.psram_worker_write_index)
#define s_prle_psram_worker_free_count (s_prle_state.psram_worker_free_count)
#define s_prle_psram_worker_open_block (s_prle_state.psram_worker_open_block)
#define s_prle_psram_worker_payload_offset (s_prle_state.psram_worker_payload_offset)
#define s_prle_psram_worker_frame_count (s_prle_state.psram_worker_frame_count)
#define s_prle_psram_worker_flags (s_prle_state.psram_worker_flags)
#define s_prle_psram_worker_block_sequence (s_prle_state.psram_worker_block_sequence)
#define s_prle_psram_worker_block_open (s_prle_state.psram_worker_block_open)
#define s_prle_psram_block_payload_offset (s_prle_state.psram_block_payload_offset)
#define s_prle_psram_block_frames (s_prle_state.psram_block_frames)
#define s_prle_psram_block_ready_count (s_prle_state.psram_block_ready_count)
#define s_prle_psram_block_free_count (s_prle_state.psram_block_free_count)
#define s_prle_psram_block_finalized_count (s_prle_state.psram_block_finalized_count)
#define s_prle_psram_block_header_write_count (s_prle_state.psram_block_header_write_count)
#define s_prle_psram_block_header_error_count (s_prle_state.psram_block_header_error_count)
#define s_prle_psram_block_frame_split_count (s_prle_state.psram_block_frame_split_count)
#define s_prle_psram_block_padding_bytes (s_prle_state.psram_block_padding_bytes)
#define s_prle_psram_block_overflow_count (s_prle_state.psram_block_overflow_count)
#define s_prle_psram_block_next_sequence (s_prle_state.psram_block_next_sequence)
#define s_prle_psram_block_open (s_prle_state.psram_block_open)
#define s_prle_direct_payload (s_prle_state.direct_payload)
#define s_prle_direct_payload_bytes (s_prle_state.direct_payload_bytes)
#define s_prle_direct_payload_heap (s_prle_state.direct_payload_heap)
#define s_prle_requested_mode (s_prle_state.requested_mode)
#define s_prle_requested_direct_payload_bytes (s_prle_state.requested_direct_payload_bytes)
#define s_prle_direct_block_bytes (s_prle_state.direct_block_bytes)
#define s_prle_direct_block_count (s_prle_state.direct_block_count)
#define s_prle_direct_warmup_bytes (s_prle_state.direct_warmup_bytes)
#define s_prle_direct_next_block_byte (s_prle_state.direct_next_block_byte)
#define s_prle_direct_next_block_idx (s_prle_state.direct_next_block_idx)
#define s_prle_direct_origin_offset (s_prle_state.direct_origin_offset)
#define s_prle_direct_origin_valid (s_prle_state.direct_origin_valid)
#define s_prle_direct_completed_blocks (s_prle_state.direct_completed_blocks)
#define s_prle_direct_encoded_blocks (s_prle_state.direct_encoded_blocks)
#define s_prle_dma2d_pool (s_prle_state.dma2d_pool)
#define s_prle_dma2d_tx_desc (s_prle_state.dma2d_tx_desc)
#define s_prle_dma2d_rx_desc (s_prle_state.dma2d_rx_desc)
#define s_prle_requested_psram_bytes (s_prle_state.requested_psram_bytes)
#define s_prle_requested_active_channels (s_prle_state.requested_active_channels)
#define s_prle_requested_target_bytes (s_prle_state.requested_target_bytes)
#define s_prle_requested_cache_counters (s_prle_state.requested_cache_counters)
#define s_prle_requested_force_rle_validation (s_prle_state.requested_force_rle_validation)
#define s_prle_requested_force_group_raw_validation (s_prle_state.requested_force_group_raw_validation)
#define s_prle_requested_pair_raw_mask (s_prle_state.requested_pair_raw_mask)
#define s_prle_requested_physical_config_valid (s_prle_state.requested_physical_config_valid)
#define s_prle_requested_physical_enabled_mask (s_prle_state.requested_physical_enabled_mask)
#define s_prle_requested_physical_raw_mask (s_prle_state.requested_physical_raw_mask)
#define s_prle_resolved_map_valid (s_prle_state.resolved_map_valid)
#define s_prle_resolved_map_version (s_prle_state.resolved_map_version)
#define s_prle_resolved_map_error (s_prle_state.resolved_map_error)
#define s_prle_resolved_physical_enabled_mask (s_prle_state.resolved_physical_enabled_mask)
#define s_prle_resolved_physical_raw_mask (s_prle_state.resolved_physical_raw_mask)
#define s_prle_resolved_valid_logical_mask (s_prle_state.resolved_valid_logical_mask)
#define s_prle_resolved_padding_logical_mask (s_prle_state.resolved_padding_logical_mask)
#define s_prle_resolved_active_channels (s_prle_state.resolved_active_channels)
#define s_prle_resolved_pair_raw_mask (s_prle_state.resolved_pair_raw_mask)
#define s_prle_resolved_logical_to_physical (s_prle_state.resolved_logical_to_physical)
#define s_prle_resolved_physical_to_logical (s_prle_state.resolved_physical_to_logical)
#define s_prle_runtime_bs_program (s_prle_state.runtime_bs_program)
#define s_prle_runtime_bs_program_valid (s_prle_state.runtime_bs_program_valid)
#define s_prle_stop_requested (s_prle_state.stop_requested)
#define s_prle_stop_completed (s_prle_state.stop_completed)
#define s_prle_encode_task_stop (s_prle_state.encode_task_stop)
#define s_prle_psram_writer_stop (s_prle_state.psram_writer_stop)
#define s_prle_raw_blocks_in_use (s_prle_state.raw_blocks_in_use)
#define s_prle_start_us (s_prle_state.start_us)
#define s_prle_stop_us (s_prle_state.stop_us)
#define s_prle_info (s_prle_state.info)
#define s_prle_hot_accum (s_prle_state.hot_accum)
#define s_prle_cache_accum (s_prle_state.cache_accum)
#define s_prle_hot_ticks (s_prle_state.hot_ticks)
#define s_prle_hot_tick_write_index (s_prle_state.hot_tick_write_index)
#define s_prle_hot_tick_count (s_prle_state.hot_tick_count)
#define s_prle_cache_counter_enabled (s_prle_state.cache_counter_enabled)
#define s_prle_cache_counter_overflow_count (s_prle_state.cache_counter_overflow_count)
#define s_prle_hot_pair_worker_used (s_prle_state.hot_pair_worker_used)
#define s_prle_hot_pair_worker_timeout_count (s_prle_state.hot_pair_worker_timeout_count)
#define s_prle_hot_stage_acquire_fail_count (s_prle_state.hot_stage_acquire_fail_count)
#define s_prle_entropy_precheck_count (s_prle_state.entropy_precheck_count)
#define s_prle_entropy_precheck_raw_forced_count (s_prle_state.entropy_precheck_raw_forced_count)
#define s_prle_entropy_precheck_rle_allowed_count (s_prle_state.entropy_precheck_rle_allowed_count)
#define s_prle_profile_pair_rle_emit_count (s_prle_state.profile_pair_rle_emit_count)
#define s_prle_profile_pair_rle_abort_count (s_prle_state.profile_pair_rle_abort_count)
#define s_prle_profile_pair_raw_emit_count (s_prle_state.profile_pair_raw_emit_count)
#define s_prle_profile_pair_raw_entropy_count (s_prle_state.profile_pair_raw_entropy_count)
#define s_prle_profile_group_raw_fast_count (s_prle_state.profile_group_raw_fast_count)
#define s_prle_profile_compact_memmove_count (s_prle_state.profile_compact_memmove_count)
#define s_prle_profile_compact_memmove_bytes (s_prle_state.profile_compact_memmove_bytes)
#define s_prle_block_worker_stop (s_prle_state.block_worker_stop)
#define s_prle_block_worker_active_count (s_prle_state.block_worker_active_count)
#define s_prle_block_direct_alloc_fail_count (s_prle_state.block_direct_alloc_fail_count)
#define s_prle_block_direct_frame_count (s_prle_state.block_direct_frame_count)
#define s_prle_block_worker_route_count (s_prle_state.block_worker_route_count)
#define s_prle_block_worker_consumed_count (s_prle_state.block_worker_consumed_count)
#define s_prle_block_worker_queue_high_watermark (s_prle_state.block_worker_queue_high_watermark)
#define s_prle_block_worker_blocks (s_prle_state.block_worker_blocks)
#define s_prle_block_worker_total_us (s_prle_state.block_worker_total_us)
#define s_prle_block_worker_max_us (s_prle_state.block_worker_max_us)
#define s_prle_block_worker_encode_us (s_prle_state.block_worker_encode_us)
#define s_prle_block_worker_encode_max_us (s_prle_state.block_worker_encode_max_us)
#define s_prle_block_direct_psram_us (s_prle_state.block_direct_psram_us)
#define s_prle_block_direct_psram_max_us (s_prle_state.block_direct_psram_max_us)
#define s_prle_block_direct_msync_us (s_prle_state.block_direct_msync_us)
#define s_prle_block_direct_msync_max_us (s_prle_state.block_direct_msync_max_us)
static volatile bool s_gpio_trigger_enabled;
static volatile bool s_gpio_trigger_isr_installed;
static volatile uint32_t s_gpio_trigger_mode;
static volatile uint32_t s_gpio_trigger_same_pad;
static volatile uint32_t s_gpio_trigger_channel;
static volatile uint32_t s_gpio_trigger_gpio = HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE;
static volatile uint32_t s_gpio_trigger_edge;
static volatile uint32_t s_gpio_trigger_count;
static volatile uint32_t s_gpio_trigger_oneshot_disabled;
static volatile uint64_t s_gpio_trigger_first_us;
static volatile uint64_t s_gpio_trigger_last_us;
static volatile uint64_t s_gpio_trigger_bytes_snapshot;
static volatile uint32_t s_gpio_trigger_descriptor_wrap_snapshot;
static volatile uint32_t s_gpio_trigger_task_notified;
static volatile uint32_t s_gpio_trigger_stop_requested;
static volatile uint32_t s_gpio_trigger_stop_completed;
static volatile uint64_t s_gpio_trigger_arm_us;
static volatile uint64_t s_gpio_trigger_isr_us;
static volatile uint64_t s_gpio_trigger_task_us;
static volatile uint64_t s_gpio_trigger_stop_request_us;
static volatile uint64_t s_gpio_trigger_stop_done_us;
static volatile uint64_t s_gpio_trigger_post_bytes;
static volatile uint32_t s_gpio_trigger_debug_toggle_gpio = HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE;
static volatile uint32_t s_gpio_trigger_debug_level;
static uint32_t s_gpio_trigger_error;

static uint8_t *s_ep_in_bench_buffer;
static uint8_t *s_ep_in_bench_internal_block;
static uint8_t *s_ep_in_bench_block_state;
static uint32_t s_ep_in_bench_requested_buffer_bytes = HBPROBE_LA_EP_IN_BENCH_DEFAULT_BUFFER_BYTES;
static uint32_t s_ep_in_bench_requested_block_bytes = HBPROBE_LA_EP_IN_BENCH_DEFAULT_BLOCK_BYTES;
static uint32_t s_ep_in_bench_requested_source_mode = HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_DIRECT;
static uint32_t s_ep_in_bench_requested_ep_count = 1U;
static uint32_t s_ep_in_bench_buffer_bytes;
static uint32_t s_ep_in_bench_block_bytes;
static uint32_t s_ep_in_bench_block_count;
static uint32_t s_ep_in_bench_source_mode;
static uint32_t s_ep_in_bench_ep_count = 1U;
static uint32_t s_ep_in_bench_internal_alloc_ok;
static volatile bool s_ep_in_bench_active;
static volatile bool s_ep_in_bench_syncing;
static volatile bool s_ep_in_bench_in_flight;
static volatile uint32_t s_ep_in_bench_synced_blocks;
static volatile uint32_t s_ep_in_bench_current_block;
static volatile bool s_ep_in_bench_ep_in_flight[HBPROBE_LA_EP_IN_BENCH_MAX_EPS];
static volatile uint32_t s_ep_in_bench_inflight_block[HBPROBE_LA_EP_IN_BENCH_MAX_EPS];
static volatile uint32_t s_ep_in_bench_submit_count;
static volatile uint32_t s_ep_in_bench_complete_count;
static volatile uint32_t s_ep_in_bench_claim_fail_count;
static volatile uint32_t s_ep_in_bench_xfer_fail_count;
static volatile uint32_t s_ep_in_bench_stale_complete_count;
static volatile uint64_t s_ep_in_bench_bytes_submitted;
static volatile uint64_t s_ep_in_bench_bytes_completed;
static volatile uint64_t s_ep_in_bench_sequence;
static uint64_t s_ep_in_bench_start_us;
static uint64_t s_ep_in_bench_first_submit_us;
static uint32_t s_ep_in_bench_last_error;
static uint32_t s_ep_in_bench_sync_error;
static uint32_t s_ep_in_bench_psram_free_before;
static uint32_t s_ep_in_bench_psram_largest_before;
static uint32_t s_ep_in_bench_psram_free_after_alloc;
static uint32_t s_ep_in_bench_psram_largest_after_alloc;
static uint32_t s_ep_in_bench_cache_sync_count;
static uint64_t s_ep_in_bench_cache_sync_total_us;
static uint32_t s_ep_in_bench_cache_sync_max_us;
static volatile uint32_t s_ep_in_bench_ring_ready_blocks;
static volatile uint32_t s_ep_in_bench_ring_free_blocks;
static volatile uint32_t s_ep_in_bench_ring_syncing_blocks;
static volatile uint32_t s_ep_in_bench_ring_inflight_blocks;
static volatile uint32_t s_ep_in_bench_ring_wrap_count;
static volatile uint32_t s_ep_in_bench_ring_resync_count;
static uint32_t s_ep_in_bench_ring_sync_cursor;
static TaskHandle_t s_ep_in_bench_sync_task;

static volatile bool s_prle_usb_stream_active;
static volatile bool s_prle_usb_stream_fake;
static uint32_t s_prle_usb_stream_ep_count = 1U;
static volatile bool s_prle_usb_stream_ep_in_flight[HBPROBE_LA_EP_IN_BENCH_MAX_EPS];
static volatile uint32_t s_prle_usb_stream_inflight_block[HBPROBE_LA_EP_IN_BENCH_MAX_EPS];
static volatile uint32_t s_prle_usb_stream_current_block;
static uint32_t s_prle_usb_stream_worker_current_block[HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT];
static uint32_t s_prle_usb_stream_next_worker;
static volatile uint32_t s_prle_usb_stream_submit_count;
static volatile uint32_t s_prle_usb_stream_complete_count;
static volatile uint32_t s_prle_usb_stream_claim_fail_count;
static volatile uint32_t s_prle_usb_stream_xfer_fail_count;
static volatile uint32_t s_prle_usb_stream_stale_complete_count;
static volatile uint64_t s_prle_usb_stream_bytes_submitted;
static volatile uint64_t s_prle_usb_stream_bytes_completed;
static uint64_t s_prle_usb_stream_start_us;
static uint64_t s_prle_usb_stream_first_submit_us;
static uint32_t s_prle_usb_stream_last_error;
static uint32_t s_prle_usb_stream_cache_sync_count;
static uint64_t s_prle_usb_stream_cache_sync_total_us;
static uint32_t s_prle_usb_stream_cache_sync_max_us;
static hbprobe_la_prle_sequence_diag_t s_prle_seq_ready;
static hbprobe_la_prle_sequence_diag_t s_prle_seq_submit;
static hbprobe_la_prle_sequence_diag_t s_prle_seq_complete;
static uint64_t s_prle_usb_stream_inflight_sequence[HBPROBE_LA_EP_IN_BENCH_MAX_EPS];
static TaskHandle_t s_prle_usb_stream_task;
static uint8_t *s_prle_usb_stream_dma_buf[HBPROBE_LA_EP_IN_BENCH_MAX_EPS];
static uint32_t s_prle_usb_stream_dma_buf_bytes;

static esp_err_t hbprobe_la_stop(void);
static void hbprobe_la_raw_mem_stop_task(void *arg);
static void hbprobe_la_gpio_trigger_task(void *arg);
static void hbprobe_la_prle_encode_task(void *arg);
static void hbprobe_la_prle_block_encode_task(void *arg);
static void hbprobe_la_prle_psram_writer_task(void *arg);
static void hbprobe_la_prle_stop_task(void *arg);
static esp_err_t hbprobe_la_prle_worker_dma2d_complete_all(
    uint32_t worker,
    TickType_t timeout_ticks,
    bool force_on_timeout);
static bool hbprobe_la_prle_acquire_direct_output_block_for_sequence(
    uint32_t *block_idx, uint64_t sequence);
static void hbprobe_la_gpio_trigger_disarm(bool reset_state);
static esp_err_t hbprobe_la_pattern_stop(void);
static void hbprobe_la_hw_pattern_stop(void);
static void hbprobe_la_ep_in_bench_sync_task(void *arg);
static void hbprobe_la_ep_in_bench_submit_next(void);
static void hbprobe_la_ep_in_bench_release_buffers(void);
static uint8_t hbprobe_la_ep_in_bench_ep_addr(uint32_t slot);
static void hbprobe_la_reopen_la_in_endpoint(uint8_t ep_addr);
static bool hbprobe_la_prle_usb_stream_submit_next(void);
static void hbprobe_la_prle_usb_stream_kick(void);
static void hbprobe_la_prle_usb_stream_task(void *arg);
static void hbprobe_la_prle_usb_stream_stop(void);
static void hbprobe_la_destroy_parlio(void);
static uint64_t hbprobe_la_rate_u64(uint64_t bytes, uint64_t duration_us);
static void hbprobe_la_prle_bench_get_info(hbprobe_la_prle_bench_info_t *info);
static void hbprobe_la_prle_bench_release_buffers(void);
static esp_err_t hbprobe_la_debug_capture_clear(void);

static bool hbprobe_la_raw_mem_rx_bytes_valid(uint32_t rx_bytes)
{
    return rx_bytes == 4096U || rx_bytes == 8192U ||
           rx_bytes == 16384U || rx_bytes == HBPROBE_LA_RAW_MEM_MAX_RX_BYTES;
}

static bool hbprobe_la_raw_mem_direct_internal_bytes_valid(uint32_t buffer_bytes)
{
    return buffer_bytes == 32768U || buffer_bytes == 65536U ||
           buffer_bytes == HBPROBE_LA_RAW_MEM_DIRECT_MAX_INTERNAL_BYTES;
}

static bool IRAM_ATTR hbprobe_la_prle_direct_mode(void)
{
    return s_prle_requested_mode == HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_PAIR ||
           s_prle_requested_mode == HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK;
}

static bool IRAM_ATTR hbprobe_la_prle_block_worker_mode(void)
{
    return s_prle_requested_mode == HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK;
}

static uint32_t hbprobe_la_prle_active_stage_count(void)
{
    return hbprobe_la_prle_block_worker_mode() ?
        HBPROBE_LA_PRLE_PSRAM_BLOCK_ACTIVE_STAGE_COUNT :
        HBPROBE_LA_PRLE_PSRAM_LEGACY_STAGING_BLOCK_COUNT;
}

static inline void IRAM_ATTR hbprobe_la_prle_hot_note_cycles(
    hbprobe_la_prle_hot_accum_id_t id, uint32_t cycles)
{
    if (id >= HBPROBE_LA_PRLE_HOT_COUNT) {
        return;
    }
    if (hbprobe_la_prle_block_worker_mode() &&
        id >= HBPROBE_LA_PRLE_HOT_PAIR_ENTROPY_PRECHECK &&
        id <= HBPROBE_LA_PRLE_HOT_PAIR_RAW_EMIT) {
        return;
    }
    hbprobe_la_prle_hot_accum_t *accum = &s_prle_hot_accum[id];
    accum->count++;
    accum->total_cycles += cycles;
    if (cycles > accum->max_cycles) {
        accum->max_cycles = cycles;
    }
}

static inline void IRAM_ATTR hbprobe_la_prle_profile_add(volatile uint32_t *counter,
                                                         uint32_t value)
{
    if (hbprobe_la_prle_block_worker_mode()) {
        return;
    }
    (void)__atomic_fetch_add(counter, value, __ATOMIC_RELAXED);
}

static inline uint32_t hbprobe_la_u32_delta(uint32_t after, uint32_t before)
{
    return after - before;
}

static inline void hbprobe_la_prle_cache_atomic_add(uint32_t *counter,
                                                    uint32_t value)
{
    uint32_t old =
        __atomic_fetch_add(counter, value, __ATOMIC_RELAXED);
    if (UINT32_MAX - old < value) {
        (void)__atomic_fetch_add(&s_prle_cache_counter_overflow_count, 1U,
                                 __ATOMIC_RELAXED);
    }
}

static inline void hbprobe_la_prle_cache_read(hbprobe_la_prle_cache_sample_t *sample)
{
    sample->l1_hit = CACHE.l1_dbus0_acs_hit_cnt.l1_dbus0_hit_cnt +
                     CACHE.l1_dbus1_acs_hit_cnt.l1_dbus1_hit_cnt;
    sample->l1_miss = CACHE.l1_dbus0_acs_miss_cnt.l1_dbus0_miss_cnt +
                      CACHE.l1_dbus1_acs_miss_cnt.l1_dbus1_miss_cnt;
    sample->l2_hit = CACHE.l2_dbus0_acs_hit_cnt.l2_dbus0_hit_cnt +
                     CACHE.l2_dbus1_acs_hit_cnt.l2_dbus1_hit_cnt;
    sample->l2_miss = CACHE.l2_dbus0_acs_miss_cnt.l2_dbus0_miss_cnt +
                      CACHE.l2_dbus1_acs_miss_cnt.l2_dbus1_miss_cnt;
    sample->l2_rd = CACHE.l2_dbus0_acs_nxtlvl_rd_cnt.l2_dbus0_nxtlvl_rd_cnt +
                    CACHE.l2_dbus1_acs_nxtlvl_rd_cnt.l2_dbus1_nxtlvl_rd_cnt;
    sample->l2_wr = CACHE.l2_dbus0_acs_nxtlvl_wr_cnt.l2_dbus0_nxtlvl_wr_cnt +
                    CACHE.l2_dbus1_acs_nxtlvl_wr_cnt.l2_dbus1_nxtlvl_wr_cnt;
}

static inline bool hbprobe_la_prle_cache_begin(hbprobe_la_prle_cache_sample_t *start)
{
    if (!s_prle_cache_counter_enabled || start == NULL) {
        return false;
    }
    hbprobe_la_prle_cache_read(start);
    return true;
}

static inline void hbprobe_la_prle_cache_end(hbprobe_la_prle_cache_scope_t scope,
                                             const hbprobe_la_prle_cache_sample_t *start)
{
    if (!s_prle_cache_counter_enabled || start == NULL ||
        scope >= HBPROBE_LA_PRLE_CACHE_COUNT) {
        return;
    }

    hbprobe_la_prle_cache_sample_t end = { 0 };
    hbprobe_la_prle_cache_read(&end);
    hbprobe_la_prle_cache_accum_t *accum = &s_prle_cache_accum[scope];
    hbprobe_la_prle_cache_atomic_add(&accum->count, 1U);
    hbprobe_la_prle_cache_atomic_add(
        &accum->l1_hit, hbprobe_la_u32_delta(end.l1_hit, start->l1_hit));
    hbprobe_la_prle_cache_atomic_add(
        &accum->l1_miss, hbprobe_la_u32_delta(end.l1_miss, start->l1_miss));
    hbprobe_la_prle_cache_atomic_add(
        &accum->l2_hit, hbprobe_la_u32_delta(end.l2_hit, start->l2_hit));
    hbprobe_la_prle_cache_atomic_add(
        &accum->l2_miss, hbprobe_la_u32_delta(end.l2_miss, start->l2_miss));
    hbprobe_la_prle_cache_atomic_add(
        &accum->l2_rd, hbprobe_la_u32_delta(end.l2_rd, start->l2_rd));
    hbprobe_la_prle_cache_atomic_add(
        &accum->l2_wr, hbprobe_la_u32_delta(end.l2_wr, start->l2_wr));
}

static void hbprobe_la_prle_cache_counter_reset(void)
{
    memset(s_prle_cache_accum, 0, sizeof(s_prle_cache_accum));
    s_prle_cache_counter_overflow_count = 0U;
    s_prle_cache_counter_enabled = 0U;
}

static void hbprobe_la_prle_cache_counter_start_if_requested(void)
{
    hbprobe_la_prle_cache_counter_reset();
    if (s_prle_requested_cache_counters == 0U) {
        return;
    }

    cache_l1_cache_acs_cnt_ctrl_reg_t l1_ctrl = { .val = 0 };
    l1_ctrl.l1_dbus0_cnt_clr = 1U;
    l1_ctrl.l1_dbus1_cnt_clr = 1U;
    CACHE.l1_cache_acs_cnt_ctrl.val = l1_ctrl.val;
    l1_ctrl.val = 0;
    l1_ctrl.l1_dbus0_cnt_ena = 1U;
    l1_ctrl.l1_dbus1_cnt_ena = 1U;
    CACHE.l1_cache_acs_cnt_ctrl.val = l1_ctrl.val;

    cache_l2_cache_acs_cnt_ctrl_reg_t l2_ctrl = { .val = 0 };
    l2_ctrl.l2_dbus0_cnt_clr = 1U;
    l2_ctrl.l2_dbus1_cnt_clr = 1U;
    CACHE.l2_cache_acs_cnt_ctrl.val = l2_ctrl.val;
    l2_ctrl.val = 0;
    l2_ctrl.l2_dbus0_cnt_ena = 1U;
    l2_ctrl.l2_dbus1_cnt_ena = 1U;
    CACHE.l2_cache_acs_cnt_ctrl.val = l2_ctrl.val;

    s_prle_cache_counter_enabled = 1U;
}

static uint32_t hbprobe_la_prle_hot_cycles_to_us(uint64_t cycles,
                                                 uint32_t cpu_hz)
{
    return cpu_hz ? (uint32_t)((cycles * 1000000ULL) / cpu_hz) : 0U;
}

static uint32_t hbprobe_la_prle_hot_avg_us(hbprobe_la_prle_hot_accum_id_t id,
                                           uint32_t cpu_hz)
{
    if (id >= HBPROBE_LA_PRLE_HOT_COUNT ||
        s_prle_hot_accum[id].count == 0U) {
        return 0U;
    }
    return hbprobe_la_prle_hot_cycles_to_us(
        s_prle_hot_accum[id].total_cycles / s_prle_hot_accum[id].count,
        cpu_hz);
}

static uint32_t hbprobe_la_prle_hot_max_us(hbprobe_la_prle_hot_accum_id_t id,
                                           uint32_t cpu_hz)
{
    if (id >= HBPROBE_LA_PRLE_HOT_COUNT) {
        return 0U;
    }
    return hbprobe_la_prle_hot_cycles_to_us(s_prle_hot_accum[id].max_cycles,
                                            cpu_hz);
}

static void hbprobe_la_prle_hot_reset(void)
{
    memset(s_prle_hot_accum, 0, sizeof(s_prle_hot_accum));
    hbprobe_la_prle_cache_counter_reset();
    memset(s_prle_hot_ticks, 0, sizeof(s_prle_hot_ticks));
    s_prle_hot_tick_write_index = 0U;
    s_prle_hot_tick_count = 0U;
    s_prle_hot_pair_worker_used = 0U;
    s_prle_hot_pair_worker_timeout_count = 0U;
    s_prle_hot_stage_acquire_fail_count = 0U;
    s_prle_entropy_precheck_count = 0U;
    s_prle_entropy_precheck_raw_forced_count = 0U;
    s_prle_entropy_precheck_rle_allowed_count = 0U;
    s_prle_profile_pair_rle_emit_count = 0U;
    s_prle_profile_pair_rle_abort_count = 0U;
    s_prle_profile_pair_raw_emit_count = 0U;
    s_prle_profile_pair_raw_entropy_count = 0U;
    s_prle_profile_group_raw_fast_count = 0U;
    s_prle_profile_compact_memmove_count = 0U;
    s_prle_profile_compact_memmove_bytes = 0U;
    s_prle_block_worker_stop = false;
    s_prle_block_worker_active_count = 0U;
    s_prle_block_direct_alloc_fail_count = 0U;
    s_prle_block_direct_frame_count = 0U;
    memset((void *)s_prle_block_worker_route_count, 0,
           sizeof(s_prle_block_worker_route_count));
    memset((void *)s_prle_block_worker_consumed_count, 0,
           sizeof(s_prle_block_worker_consumed_count));
    memset((void *)s_prle_block_worker_queue_high_watermark, 0,
           sizeof(s_prle_block_worker_queue_high_watermark));
    memset(s_prle_block_worker_blocks, 0, sizeof(s_prle_block_worker_blocks));
    memset(s_prle_block_worker_total_us, 0, sizeof(s_prle_block_worker_total_us));
    memset(s_prle_block_worker_max_us, 0, sizeof(s_prle_block_worker_max_us));
    memset(s_prle_block_worker_encode_us, 0, sizeof(s_prle_block_worker_encode_us));
    memset(s_prle_block_worker_encode_max_us, 0, sizeof(s_prle_block_worker_encode_max_us));
    s_prle_block_direct_psram_us = 0ULL;
    s_prle_block_direct_psram_max_us = 0U;
    s_prle_block_direct_msync_us = 0ULL;
    s_prle_block_direct_msync_max_us = 0U;
}

static void hbprobe_la_prle_hot_store_tick(const hbprobe_la_prle_hot_tick_record_t *record)
{
    if (record == NULL) {
        return;
    }
    uint32_t idx = s_prle_hot_tick_write_index;
    if (idx >= HBPROBE_LA_PRLE_HOT_TICK_RING_COUNT) {
        idx = 0U;
    }
    s_prle_hot_ticks[idx] = *record;
    idx++;
    if (idx >= HBPROBE_LA_PRLE_HOT_TICK_RING_COUNT) {
        idx = 0U;
    }
    s_prle_hot_tick_write_index = idx;
    if (s_prle_hot_tick_count < HBPROBE_LA_PRLE_HOT_TICK_RING_COUNT) {
        s_prle_hot_tick_count++;
    }
}

static inline uint64_t IRAM_ATTR hbprobe_la_prle_observed_stop_threshold(void)
{
    uint64_t threshold = s_prle_info.target_bytes;
    if (threshold != 0ULL && hbprobe_la_prle_direct_mode()) {
        threshold += s_prle_direct_warmup_bytes;
    }
    return threshold;
}

static bool hbprobe_la_prle_direct_payload_bytes_valid(uint32_t payload_bytes)
{
    return payload_bytes >= HBPROBE_LA_PRLE_ZC_BLOCK_BYTES &&
           payload_bytes <= HBPROBE_LA_PRLE_ZC_MAX_PAYLOAD_BYTES &&
           (payload_bytes % HBPROBE_LA_PRLE_ZC_BLOCK_BYTES) == 0U;
}

static bool hbprobe_la_bench_mode_is_raw_mem_direct(hbprobe_la_bench_mode_t mode)
{
    return mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_INTERNAL_DMA ||
           mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_PSRAM_DMA;
}

static void hbprobe_la_start_trace_reset(void)
{
    s_la_start_stage = HBPROBE_LA_START_STAGE_IDLE;
    s_la_start_error = ESP_OK;
    s_la_start_error_line = 0U;
    s_la_start_result = ESP_OK;
}

static esp_err_t hbprobe_la_start_trace_fail(esp_err_t err, uint32_t line)
{
    s_la_start_error = (uint32_t)err;
    s_la_start_error_line = line;
    s_la_start_result = (uint32_t)err;
    return err;
}

static inline uint32_t hbprobe_la_marker_take_lowest_mask(uint32_t *mask)
{
    uint32_t value = *mask & (~(*mask) + 1U);
    *mask &= ~value;
    return value;
}

static inline void IRAM_ATTR hbprobe_la_marker_set(hbprobe_la_marker_t marker)
{
    if (!s_la_marker_ready || marker >= HBPROBE_LA_MARKER_COUNT) {
        return;
    }
    const uint32_t mask = s_la_marker_masks[marker];
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, mask);
    }
}

static inline void IRAM_ATTR hbprobe_la_marker_clear(hbprobe_la_marker_t marker)
{
    if (!s_la_marker_ready || marker >= HBPROBE_LA_MARKER_COUNT) {
        return;
    }
    const uint32_t mask = s_la_marker_masks[marker];
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, 0U);
    }
}

static inline void IRAM_ATTR hbprobe_la_marker_clear_all(void)
{
    if (!s_la_marker_ready) {
        return;
    }
    uint32_t mask = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_MARKER_COUNT; i++) {
        mask |= s_la_marker_masks[i];
    }
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, 0U);
    }
}

static void hbprobe_la_marker_set_ipc(void *arg)
{
    hbprobe_la_marker_set((hbprobe_la_marker_t)(uintptr_t)arg);
}

static void hbprobe_la_marker_set_owner(hbprobe_la_marker_t marker)
{
    if (s_la_marker_bundle != NULL && s_la_marker_core_id >= 0 &&
        s_la_marker_core_id != esp_cpu_get_core_id()) {
        esp_err_t ret = esp_ipc_call_blocking((uint32_t)s_la_marker_core_id,
                                              hbprobe_la_marker_set_ipc,
                                              (void *)(uintptr_t)marker);
        if (ret != ESP_OK) {
            s_la_marker_init_err = ret;
            ESP_LOGW(TAG, "LA marker cross-core set failed owner=%d current=%d marker=%u: %s",
                     s_la_marker_core_id, esp_cpu_get_core_id(), (unsigned)marker,
                     esp_err_to_name(ret));
        }
        return;
    }
    hbprobe_la_marker_set(marker);
}

static esp_err_t hbprobe_la_start_trigger_begin(void)
{
    const gpio_num_t gpio = HBPROBE_LA_START_TRIGGER_GPIO;
    if (gpio < 0) {
        return ESP_OK;
    }

    esp_err_t ret = gpio_set_drive_capability(gpio, GPIO_DRIVE_CAP_3);
    if (ret != ESP_OK) {
        return ret;
    }
    (void)gpio_set_level(gpio, 0);
    ret = gpio_output_enable(gpio);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = gpio_set_level(gpio, 1);
    if (ret == ESP_OK) {
        s_la_start_trigger_active = true;
    }
    return ret;
}

static void hbprobe_la_start_trigger_end(void)
{
    const gpio_num_t gpio = HBPROBE_LA_START_TRIGGER_GPIO;
    if (gpio < 0 || !s_la_start_trigger_active) {
        return;
    }
    (void)gpio_set_level(gpio, 0);
    (void)gpio_output_disable(gpio);
    s_la_start_trigger_active = false;
}

static inline void IRAM_ATTR hbprobe_la_gpio_marker_level(gpio_num_t gpio,
                                                          bool level)
{
    const uint32_t gpio_num = (uint32_t)gpio;
    if (gpio_num >= GPIO_NUM_MAX) {
        return;
    }
    if (gpio_num < 32U) {
        const uint32_t mask = 1UL << gpio_num;
        if (level) {
            GPIO.out_w1ts.val = mask;
        } else {
            GPIO.out_w1tc.val = mask;
        }
    } else {
        const uint32_t mask = 1UL << (gpio_num - 32U);
        if (level) {
            GPIO.out1_w1ts.val = mask;
        } else {
            GPIO.out1_w1tc.val = mask;
        }
    }
}

static esp_err_t hbprobe_la_dma_marker_init(void)
{
    if (s_la_dma_marker_ready) {
        return ESP_OK;
    }
    const gpio_num_t gpio = HBPROBE_LA_MARKER_CALLBACK_GPIO;
    esp_err_t ret = gpio_reset_pin(gpio);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = gpio_set_drive_capability(gpio, GPIO_DRIVE_CAP_3);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = gpio_output_enable(gpio);
    if (ret != ESP_OK) {
        return ret;
    }
    s_la_dma_marker_active_count = 0U;
    hbprobe_la_gpio_marker_level(gpio, false);
    s_la_dma_marker_ready = true;
    return ESP_OK;
}

static inline void IRAM_ATTR hbprobe_la_dma_marker_begin(void)
{
    if (!s_la_dma_marker_ready) {
        return;
    }
    uint32_t count = __atomic_add_fetch(&s_la_dma_marker_active_count, 1U,
                                        __ATOMIC_RELAXED);
    if (count == 1U) {
        hbprobe_la_gpio_marker_level(HBPROBE_LA_MARKER_CALLBACK_GPIO, true);
    }
}

static inline void IRAM_ATTR hbprobe_la_dma_marker_end(void)
{
    if (!s_la_dma_marker_ready) {
        return;
    }
    uint32_t old_count = s_la_dma_marker_active_count;
    while (old_count != 0U &&
           !__atomic_compare_exchange_n(&s_la_dma_marker_active_count,
                                        &old_count, old_count - 1U,
                                        false, __ATOMIC_RELAXED,
                                        __ATOMIC_RELAXED)) {
    }
    if (old_count == 1U) {
        hbprobe_la_gpio_marker_level(HBPROBE_LA_MARKER_CALLBACK_GPIO, false);
    }
}

static void hbprobe_la_dma_marker_release(void)
{
    if (!s_la_dma_marker_ready) {
        return;
    }
    hbprobe_la_gpio_marker_level(HBPROBE_LA_MARKER_CALLBACK_GPIO, false);
    (void)gpio_output_disable(HBPROBE_LA_MARKER_CALLBACK_GPIO);
    s_la_dma_marker_active_count = 0U;
    s_la_dma_marker_ready = false;
}

static esp_err_t hbprobe_la_marker_create_bundle(void)
{
    int gpio_array[HBPROBE_LA_MARKER_COUNT] = { 0 };
    size_t gpio_count = 0;
    if (s_la_marker_split_worker_pins) {
        gpio_array[gpio_count++] = (int)HBPROBE_LA_MARKER_STOP_LATENCY_GPIO;
    } else {
        gpio_array[gpio_count++] = (int)HBPROBE_LA_MARKER_CALLBACK_GPIO;
        gpio_array[gpio_count++] = (int)HBPROBE_LA_MARKER_SEGMENT_GPIO;
        gpio_array[gpio_count++] = (int)HBPROBE_LA_MARKER_STOP_LATENCY_GPIO;
        gpio_array[gpio_count++] = (int)HBPROBE_LA_MARKER_STOP_BODY_GPIO;
    }
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = gpio_array,
        .array_size = gpio_count,
        .flags = {
            .out_en = 1,
        },
    };

    esp_err_t ret = dedic_gpio_new_bundle(&config, &s_la_marker_bundle);
    if (ret != ESP_OK) {
        return ret;
    }

    uint32_t out_mask = 0U;
    ret = dedic_gpio_get_out_mask(s_la_marker_bundle, &out_mask);
    if (ret != ESP_OK) {
        (void)dedic_gpio_del_bundle(s_la_marker_bundle);
        s_la_marker_bundle = NULL;
        return ret;
    }
    uint32_t available = out_mask;
    if (s_la_marker_split_worker_pins) {
        s_la_marker_masks[HBPROBE_LA_MARKER_STOP_LATENCY] =
            hbprobe_la_marker_take_lowest_mask(&available);
    } else {
        for (uint32_t i = 0; i < HBPROBE_LA_MARKER_COUNT; i++) {
            s_la_marker_masks[i] = hbprobe_la_marker_take_lowest_mask(&available);
        }
    }
    if ((s_la_marker_split_worker_pins &&
         s_la_marker_masks[HBPROBE_LA_MARKER_STOP_LATENCY] == 0U) ||
        (!s_la_marker_split_worker_pins &&
         (s_la_marker_masks[HBPROBE_LA_MARKER_CALLBACK] == 0U ||
          s_la_marker_masks[HBPROBE_LA_MARKER_SEGMENT] == 0U ||
          s_la_marker_masks[HBPROBE_LA_MARKER_STOP_LATENCY] == 0U ||
          s_la_marker_masks[HBPROBE_LA_MARKER_STOP_BODY] == 0U))) {
        (void)dedic_gpio_del_bundle(s_la_marker_bundle);
        s_la_marker_bundle = NULL;
        memset((void *)s_la_marker_masks, 0, sizeof(s_la_marker_masks));
        return ESP_ERR_INVALID_STATE;
    }
    dedic_gpio_cpu_ll_enable_output(out_mask);
    dedic_gpio_cpu_ll_write_mask(out_mask, 0U);
    s_la_marker_core_id = esp_cpu_get_core_id();
    return ESP_OK;
}

static esp_err_t hbprobe_la_marker_init(void)
{
    if (s_la_marker_ready) {
        return ESP_OK;
    }

    memset((void *)s_la_marker_masks, 0, sizeof(s_la_marker_masks));
    s_la_marker_core_id = -1;
    s_la_marker_released_swd_dedicated = false;
    s_la_marker_init_err = hbprobe_la_marker_create_bundle();
    if (s_la_marker_init_err != ESP_OK) {
        hbprobe_dedicated_io_release();
        s_la_marker_released_swd_dedicated = true;
        s_la_marker_init_err = hbprobe_la_marker_create_bundle();
    }
    if (s_la_marker_init_err != ESP_OK) {
        ESP_LOGW(TAG, "LA marker dedicated GPIO init failed: %s",
                 esp_err_to_name(s_la_marker_init_err));
        return s_la_marker_init_err;
    }
    if (s_la_marker_split_worker_pins) {
        esp_err_t dma_marker_ret = hbprobe_la_dma_marker_init();
        if (dma_marker_ret != ESP_OK) {
            ESP_LOGW(TAG, "LA DMA marker GPIO init failed: %s",
                     esp_err_to_name(dma_marker_ret));
        }
    }

    s_la_marker_ready = true;
    ESP_LOGI(TAG,
             "LA markers ready core=%d GPIO%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32
             " masks=0x%08" PRIx32 "/0x%08" PRIx32 "/0x%08" PRIx32 "/0x%08" PRIx32,
             s_la_marker_core_id,
             (uint32_t)HBPROBE_LA_MARKER_CALLBACK_GPIO,
             (uint32_t)HBPROBE_LA_MARKER_SEGMENT_GPIO,
             (uint32_t)HBPROBE_LA_MARKER_STOP_LATENCY_GPIO,
             (uint32_t)HBPROBE_LA_MARKER_STOP_BODY_GPIO,
             s_la_marker_masks[HBPROBE_LA_MARKER_CALLBACK],
             s_la_marker_masks[HBPROBE_LA_MARKER_SEGMENT],
             s_la_marker_masks[HBPROBE_LA_MARKER_STOP_LATENCY],
             s_la_marker_masks[HBPROBE_LA_MARKER_STOP_BODY]);
    return ESP_OK;
}

static void hbprobe_la_marker_release_local(void *arg)
{
    (void)arg;

    if (s_la_marker_bundle != NULL) {
        hbprobe_la_marker_clear_all();
        esp_err_t ret = dedic_gpio_del_bundle(s_la_marker_bundle);
        if (ret != ESP_OK) {
            s_la_marker_init_err = ret;
            ESP_LOGW(TAG, "LA marker dedicated GPIO release failed: %s",
                     esp_err_to_name(ret));
            return;
        }
        s_la_marker_bundle = NULL;
    }
    s_la_marker_ready = false;
    memset((void *)s_la_marker_masks, 0, sizeof(s_la_marker_masks));
    s_la_marker_core_id = -1;
    s_la_marker_init_err = ESP_ERR_INVALID_STATE;
    s_la_marker_split_worker_pins = false;
    hbprobe_la_dma_marker_release();
    if (s_la_marker_released_swd_dedicated) {
        (void)hbprobe_dedicated_io_init();
        s_la_marker_released_swd_dedicated = false;
    }
}

static void hbprobe_la_marker_release(void)
{
    if (s_la_marker_bundle != NULL && s_la_marker_core_id >= 0 &&
        s_la_marker_core_id != esp_cpu_get_core_id()) {
        esp_err_t ret = esp_ipc_call_blocking((uint32_t)s_la_marker_core_id,
                                              hbprobe_la_marker_release_local,
                                              NULL);
        if (ret != ESP_OK) {
            s_la_marker_init_err = ret;
            ESP_LOGW(TAG, "LA marker cross-core release failed owner=%d current=%d: %s",
                     s_la_marker_core_id, esp_cpu_get_core_id(), esp_err_to_name(ret));
        }
        return;
    }
    hbprobe_la_marker_release_local(NULL);
}

static inline uint32_t IRAM_ATTR hbprobe_la_prle_backlog_watermark_threshold(void)
{
    uint32_t block_count = s_prle_direct_block_count;
    if (block_count == 0U) {
        return UINT32_MAX;
    }
    uint32_t threshold = block_count > HBPROBE_LA_PRLE_BACKLOG_WATERMARK_FREE_BLOCKS ?
        block_count - HBPROBE_LA_PRLE_BACKLOG_WATERMARK_FREE_BLOCKS : 1U;
    if (threshold == 0U) {
        threshold = 1U;
    }
    if (threshold > block_count) {
        threshold = block_count;
    }
    return threshold;
}

static inline void IRAM_ATTR hbprobe_la_prle_backlog_watermark_update_from_isr(void)
{
    if (!s_la_marker_split_worker_pins) {
        return;
    }
#if HBPROBE_LA_PRLE_MARKER_CH2_DMA_SLOT_WAIT
    return;
#endif
    const uint32_t completed = s_prle_direct_completed_blocks;
    const uint32_t encoded = s_prle_direct_encoded_blocks;
    const uint32_t backlog = completed >= encoded ? completed - encoded : 0U;
    const uint32_t threshold = hbprobe_la_prle_backlog_watermark_threshold();
    if (backlog >= threshold) {
        hbprobe_la_marker_set(HBPROBE_LA_MARKER_STOP_LATENCY);
    } else {
        hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_LATENCY);
    }
}

static gpio_num_t hbprobe_la_worker_marker_gpio(uint32_t worker)
{
    return worker == 0U ? HBPROBE_LA_MARKER_SEGMENT_GPIO :
                          HBPROBE_LA_MARKER_STOP_BODY_GPIO;
}

static esp_err_t hbprobe_la_worker_marker_init(uint32_t worker)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_la_worker_marker_bundle[worker] != NULL) {
        return ESP_OK;
    }

    const int gpio_array[] = {
        (int)hbprobe_la_worker_marker_gpio(worker),
    };
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = gpio_array,
        .array_size = 1,
        .flags = {
            .out_en = 1,
        },
    };

    dedic_gpio_bundle_handle_t bundle = NULL;
    esp_err_t ret = dedic_gpio_new_bundle(&config, &bundle);
    if (ret != ESP_OK) {
        s_la_worker_marker_init_err[worker] = ret;
        ESP_LOGW(TAG, "LA worker%u marker dedicated GPIO init failed on core %d: %s",
                 (unsigned)worker, esp_cpu_get_core_id(), esp_err_to_name(ret));
        return ret;
    }

    uint32_t out_mask = 0U;
    ret = dedic_gpio_get_out_mask(bundle, &out_mask);
    if (ret != ESP_OK || out_mask == 0U) {
        (void)dedic_gpio_del_bundle(bundle);
        s_la_worker_marker_init_err[worker] =
            ret == ESP_OK ? ESP_ERR_INVALID_STATE : ret;
        return s_la_worker_marker_init_err[worker];
    }

    dedic_gpio_cpu_ll_enable_output(out_mask);
    dedic_gpio_cpu_ll_write_mask(out_mask, 0U);
    s_la_worker_marker_bundle[worker] = bundle;
    s_la_worker_marker_masks[worker] = out_mask;
    s_la_worker_marker_core_id[worker] = esp_cpu_get_core_id();
    s_la_worker_marker_init_err[worker] = ESP_OK;
    ESP_LOGI(TAG, "LA worker%u marker ready core=%d GPIO%" PRIu32
             " mask=0x%08" PRIx32,
             (unsigned)worker, s_la_worker_marker_core_id[worker],
             (uint32_t)hbprobe_la_worker_marker_gpio(worker), out_mask);
    return ESP_OK;
}

static inline void IRAM_ATTR hbprobe_la_worker_marker_set(uint32_t worker)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        return;
    }
    const uint32_t mask = s_la_worker_marker_masks[worker];
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, mask);
    }
}

static inline void IRAM_ATTR hbprobe_la_worker_marker_clear(uint32_t worker)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        return;
    }
    const uint32_t mask = s_la_worker_marker_masks[worker];
    if (mask != 0U) {
        dedic_gpio_cpu_ll_write_mask(mask, 0U);
    }
}

static void hbprobe_la_worker_marker_release(uint32_t worker)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        return;
    }
    if (s_la_worker_marker_bundle[worker] != NULL) {
        hbprobe_la_worker_marker_clear(worker);
        esp_err_t ret = dedic_gpio_del_bundle(s_la_worker_marker_bundle[worker]);
        if (ret != ESP_OK) {
            s_la_worker_marker_init_err[worker] = ret;
            ESP_LOGW(TAG, "LA worker%u marker release failed on core %d: %s",
                     (unsigned)worker, esp_cpu_get_core_id(), esp_err_to_name(ret));
            return;
        }
        s_la_worker_marker_bundle[worker] = NULL;
    }
    s_la_worker_marker_masks[worker] = 0U;
    s_la_worker_marker_core_id[worker] = -1;
    s_la_worker_marker_init_err[worker] = ESP_ERR_INVALID_STATE;
}

static void hbprobe_la_raw_mem_setup_reset(void)
{
    s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_IDLE;
    s_raw_mem_setup_error = ESP_OK;
    s_raw_mem_setup_error_line = 0;
    s_raw_mem_payload_alloc_ok = 0;
    s_raw_mem_psram_free_before = 0;
    s_raw_mem_psram_largest_before = 0;
    s_raw_mem_psram_free_after_alloc = 0;
    s_raw_mem_psram_largest_after_alloc = 0;
    s_raw_mem_receive_call_entered = 0;
    s_raw_mem_receive_call_result = ESP_OK;
    s_raw_mem_first_callback_seen = 0;
    s_raw_mem_est_descriptor_count = 0;
    s_raw_mem_est_descriptor_max_len = 0;
}

static void hbprobe_la_raw_mem_release_capture_buffers(void)
{
    heap_caps_free(s_raw_mem_buffer);
    s_raw_mem_buffer = NULL;
    s_raw_mem_buffer_bytes = 0;
    s_raw_mem_write_offset = 0;

    heap_caps_free(s_raw_mem_direct_payload);
    s_raw_mem_direct_payload = NULL;
    s_raw_mem_direct_payload_bytes = 0;
    s_raw_mem_direct_payload_caps = 0;
    s_raw_mem_last_edata_addr = 0;
    s_raw_mem_direct_segment_count = 0;
    s_raw_mem_direct_segment_bytes = 0;
}

static void hbprobe_la_raw_mem_setup_error(esp_err_t err, uint32_t line)
{
    s_raw_mem_setup_error = (uint32_t)err;
    s_raw_mem_setup_error_line = line;
}

static void hbprobe_la_gpio_trigger_reset_state(void)
{
    s_gpio_trigger_enabled = false;
    s_gpio_trigger_mode = HBPROBE_LA_GPIO_TRIGGER_MODE_IDLE;
    s_gpio_trigger_same_pad = 0;
    s_gpio_trigger_channel = 0;
    s_gpio_trigger_gpio = HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE;
    s_gpio_trigger_edge = HBPROBE_LA_GPIO_TRIGGER_EDGE_EITHER;
    s_gpio_trigger_count = 0;
    s_gpio_trigger_oneshot_disabled = 0;
    s_gpio_trigger_first_us = 0;
    s_gpio_trigger_last_us = 0;
    s_gpio_trigger_bytes_snapshot = 0;
    s_gpio_trigger_descriptor_wrap_snapshot = 0;
    s_gpio_trigger_task_notified = 0;
    s_gpio_trigger_stop_requested = 0;
    s_gpio_trigger_stop_completed = 0;
    s_gpio_trigger_arm_us = 0;
    s_gpio_trigger_isr_us = 0;
    s_gpio_trigger_task_us = 0;
    s_gpio_trigger_stop_request_us = 0;
    s_gpio_trigger_stop_done_us = 0;
    s_gpio_trigger_debug_toggle_gpio = HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE;
    s_gpio_trigger_debug_level = 0;
    s_gpio_trigger_error = ESP_OK;
}

static bool hbprobe_la_gpio_valid(uint32_t gpio)
{
    return gpio < GPIO_NUM_MAX;
}

static gpio_int_type_t hbprobe_la_gpio_trigger_intr_type(uint32_t edge)
{
    switch (edge) {
    case HBPROBE_LA_GPIO_TRIGGER_EDGE_RISING:
        return GPIO_INTR_POSEDGE;
    case HBPROBE_LA_GPIO_TRIGGER_EDGE_FALLING:
        return GPIO_INTR_NEGEDGE;
    case HBPROBE_LA_GPIO_TRIGGER_EDGE_EITHER:
    default:
        return GPIO_INTR_ANYEDGE;
    }
}

static void IRAM_ATTR hbprobe_la_gpio_trigger_debug_toggle_from_isr(void)
{
    uint32_t gpio = s_gpio_trigger_debug_toggle_gpio;
    if (gpio == HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE || gpio >= GPIO_NUM_MAX) {
        return;
    }
    uint32_t level = s_gpio_trigger_debug_level ^ 1U;
    s_gpio_trigger_debug_level = level;
    if (gpio < 32U) {
        uint32_t mask = 1UL << gpio;
        if (level != 0U) {
            GPIO.out_w1ts.val = mask;
        } else {
            GPIO.out_w1tc.val = mask;
        }
    } else {
        uint32_t mask = 1UL << (gpio - 32U);
        if (level != 0U) {
            GPIO.out1_w1ts.val = mask;
        } else {
            GPIO.out1_w1tc.val = mask;
        }
    }
}

static void IRAM_ATTR hbprobe_la_gpio_trigger_isr(void *arg)
{
    (void)arg;
    hbprobe_la_gpio_trigger_debug_toggle_from_isr();

    BaseType_t hp_task_woken = pdFALSE;
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    if (s_gpio_trigger_count == 0U) {
        s_gpio_trigger_first_us = now_us;
        s_gpio_trigger_isr_us = now_us;
        s_gpio_trigger_bytes_snapshot = s_counters.raw_mem_bytes_observed;
        s_gpio_trigger_descriptor_wrap_snapshot = s_counters.raw_mem_descriptor_wrap_count;
        uint32_t gpio = s_gpio_trigger_gpio;
        if (gpio != HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE && gpio < GPIO_NUM_MAX) {
            (void)gpio_intr_disable((gpio_num_t)gpio);
            s_gpio_trigger_oneshot_disabled = 1U;
        }
        if (s_gpio_trigger_task != NULL) {
            s_gpio_trigger_task_notified = 1U;
            vTaskNotifyGiveFromISR(s_gpio_trigger_task, &hp_task_woken);
        }
    }
    s_gpio_trigger_last_us = now_us;
    s_gpio_trigger_count++;
    if (hp_task_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static inline size_t hbprobe_la_cache_sync_len(size_t len)
{
    return (len + HBPROBE_LA_CACHE_LINE_SIZE - 1U) & ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
}

static uint32_t hbprobe_la_ep_in_bench_normalize_block_bytes(uint32_t block_bytes)
{
    if (block_bytes == 0U) {
        block_bytes = HBPROBE_LA_EP_IN_BENCH_DEFAULT_BLOCK_BYTES;
    }
    if (block_bytes < HBPROBE_LA_EP_IN_BENCH_MIN_BLOCK_BYTES) {
        block_bytes = HBPROBE_LA_EP_IN_BENCH_MIN_BLOCK_BYTES;
    }
    if (block_bytes > HBPROBE_LA_EP_IN_BENCH_MAX_BLOCK_BYTES) {
        block_bytes = HBPROBE_LA_EP_IN_BENCH_MAX_BLOCK_BYTES;
    }
    block_bytes &= ~511U;
    if (block_bytes == 0U) {
        block_bytes = HBPROBE_LA_EP_IN_BENCH_MIN_BLOCK_BYTES;
    }
    return block_bytes;
}

static void hbprobe_la_ep_in_bench_fill_pattern(uint8_t *buffer, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; i++) {
        buffer[i] = (uint8_t)(i ^ (i >> 8) ^ (i >> 16) ^ 0x5AU);
    }
}

static void hbprobe_la_ep_in_bench_put_u16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static void hbprobe_la_ep_in_bench_put_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static void hbprobe_la_ep_in_bench_put_u64(uint8_t *dst, uint64_t value)
{
    hbprobe_la_ep_in_bench_put_u32(dst, (uint32_t)value);
    hbprobe_la_ep_in_bench_put_u32(dst + 4, (uint32_t)(value >> 32));
}

static esp_err_t hbprobe_la_ep_in_bench_prepare_block_header(uint8_t *ptr,
                                                             uint32_t block)
{
    if (ptr == NULL ||
        s_ep_in_bench_block_bytes < HBPROBE_LA_EP_IN_BENCH_BLOCK_HEADER_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint64_t sequence = 0U;
    portENTER_CRITICAL(&s_la_state_lock);
    sequence = s_ep_in_bench_sequence++;
    portEXIT_CRITICAL(&s_la_state_lock);

    hbprobe_la_ep_in_bench_put_u32(ptr + 0, HBPROBE_LA_EP_IN_BENCH_BLOCK_MAGIC);
    hbprobe_la_ep_in_bench_put_u16(ptr + 4, 1U);
    hbprobe_la_ep_in_bench_put_u16(ptr + 6,
                                   HBPROBE_LA_EP_IN_BENCH_BLOCK_HEADER_BYTES);
    hbprobe_la_ep_in_bench_put_u64(ptr + 8, sequence);
    hbprobe_la_ep_in_bench_put_u32(ptr + 16, block);
    hbprobe_la_ep_in_bench_put_u32(ptr + 20, s_ep_in_bench_block_bytes);
    hbprobe_la_ep_in_bench_put_u32(
        ptr + 24,
        s_ep_in_bench_block_bytes - HBPROBE_LA_EP_IN_BENCH_BLOCK_HEADER_BYTES);
    hbprobe_la_ep_in_bench_put_u32(ptr + 28, s_ep_in_bench_source_mode);

    return esp_cache_msync(ptr, HBPROBE_LA_CACHE_LINE_SIZE,
                           ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                           ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

static uint8_t hbprobe_la_ep_in_bench_ep_addr(uint32_t slot)
{
    return slot == 0U ? HBPROBE_LA_EP_IN0 : HBPROBE_LA_EP_IN1;
}

static int hbprobe_la_ep_in_bench_slot(uint8_t ep_addr)
{
    if (ep_addr == HBPROBE_LA_EP_IN0) {
        return 0;
    }
    if (ep_addr == HBPROBE_LA_EP_IN1) {
        return 1;
    }
    return -1;
}

static uint32_t hbprobe_la_ep_in_bench_inflight_mask(void)
{
    uint32_t mask = 0;
    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        if (s_ep_in_bench_ep_in_flight[i]) {
            mask |= BIT(i);
        }
    }
    return mask;
}

static uint32_t hbprobe_la_ep_in_bench_inflight_count(void)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        if (s_ep_in_bench_ep_in_flight[i]) {
            count++;
        }
    }
    return count;
}

static void hbprobe_la_ep_in_bench_update_inflight_any(void)
{
    s_ep_in_bench_in_flight = hbprobe_la_ep_in_bench_inflight_mask() != 0U;
}

static bool hbprobe_la_ep_in_bench_ring_source(void)
{
    return s_ep_in_bench_source_mode == HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_RING;
}

static void hbprobe_la_ep_in_bench_recover_stale_inflight(void)
{
    if (s_ep_in_bench_active || !s_ep_in_bench_in_flight) {
        return;
    }

    uint32_t stale = 0U;
    portENTER_CRITICAL(&s_la_state_lock);
    for (uint32_t slot = 0; slot < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; slot++) {
        if (!s_ep_in_bench_ep_in_flight[slot]) {
            continue;
        }
        stale++;
        const uint32_t block = s_ep_in_bench_inflight_block[slot];
        if (hbprobe_la_ep_in_bench_ring_source() &&
            s_ep_in_bench_block_state != NULL &&
            block < s_ep_in_bench_block_count &&
            s_ep_in_bench_block_state[block] ==
            HBPROBE_LA_EP_IN_BENCH_BLOCK_IN_FLIGHT) {
            s_ep_in_bench_block_state[block] = HBPROBE_LA_EP_IN_BENCH_BLOCK_FREE;
            s_ep_in_bench_ring_free_blocks++;
            if (s_ep_in_bench_ring_inflight_blocks > 0U) {
                s_ep_in_bench_ring_inflight_blocks--;
            }
        }
        s_ep_in_bench_ep_in_flight[slot] = false;
        s_ep_in_bench_inflight_block[slot] = UINT32_MAX;
    }
    s_ep_in_bench_in_flight = false;
    s_ep_in_bench_stale_complete_count += stale;
    s_ep_in_bench_last_error = (uint32_t)ESP_ERR_INVALID_STATE;
    portEXIT_CRITICAL(&s_la_state_lock);

    for (uint32_t slot = 0; slot < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; slot++) {
        hbprobe_la_reopen_la_in_endpoint(hbprobe_la_ep_in_bench_ep_addr(slot));
    }
    hbprobe_la_ep_in_bench_release_buffers();
}

static void hbprobe_la_ep_in_bench_reset_counters(void)
{
    s_ep_in_bench_synced_blocks = 0;
    s_ep_in_bench_current_block = 0;
    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        s_ep_in_bench_ep_in_flight[i] = false;
        s_ep_in_bench_inflight_block[i] = 0;
    }
    s_ep_in_bench_in_flight = false;
    s_ep_in_bench_submit_count = 0;
    s_ep_in_bench_complete_count = 0;
    s_ep_in_bench_claim_fail_count = 0;
    s_ep_in_bench_xfer_fail_count = 0;
    s_ep_in_bench_stale_complete_count = 0;
    s_ep_in_bench_bytes_submitted = 0;
    s_ep_in_bench_bytes_completed = 0;
    s_ep_in_bench_sequence = 0;
    s_ep_in_bench_start_us = 0;
    s_ep_in_bench_first_submit_us = 0;
    s_ep_in_bench_last_error = 0;
    s_ep_in_bench_sync_error = 0;
    s_ep_in_bench_cache_sync_count = 0;
    s_ep_in_bench_cache_sync_total_us = 0;
    s_ep_in_bench_cache_sync_max_us = 0;
    s_ep_in_bench_ring_ready_blocks = 0;
    s_ep_in_bench_ring_free_blocks = 0;
    s_ep_in_bench_ring_syncing_blocks = 0;
    s_ep_in_bench_ring_inflight_blocks = 0;
    s_ep_in_bench_ring_wrap_count = 0;
    s_ep_in_bench_ring_resync_count = 0;
    s_ep_in_bench_ring_sync_cursor = 0;
}

static esp_err_t hbprobe_la_ep_in_bench_config(uint32_t selector, uint32_t value)
{
    hbprobe_la_ep_in_bench_recover_stale_inflight();
    if (s_ep_in_bench_active || s_ep_in_bench_in_flight || s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (selector) {
    case 1:
        s_ep_in_bench_requested_buffer_bytes = value ?
            value : HBPROBE_LA_EP_IN_BENCH_DEFAULT_BUFFER_BYTES;
        return ESP_OK;
    case 2:
        s_ep_in_bench_requested_block_bytes =
            hbprobe_la_ep_in_bench_normalize_block_bytes(value);
        return ESP_OK;
    case 3:
        if (value > HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_RING) {
            return ESP_ERR_INVALID_ARG;
        }
        s_ep_in_bench_requested_source_mode = value;
        return ESP_OK;
    case 4:
        if (value == 0U || value > HBPROBE_LA_EP_IN_BENCH_MAX_EPS) {
            return ESP_ERR_INVALID_ARG;
        }
        s_ep_in_bench_requested_ep_count = value;
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

static esp_err_t hbprobe_la_ep_in_bench_alloc_prepare(void)
{
    uint32_t block_bytes =
        hbprobe_la_ep_in_bench_normalize_block_bytes(s_ep_in_bench_requested_block_bytes);
    uint32_t source_mode = s_ep_in_bench_requested_source_mode;
    if (source_mode > HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_RING) {
        source_mode = HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_DIRECT;
    }
    uint32_t ep_count = s_ep_in_bench_requested_ep_count;
    if (ep_count == 0U || ep_count > HBPROBE_LA_EP_IN_BENCH_MAX_EPS) {
        ep_count = 1U;
    }
    s_ep_in_bench_source_mode = source_mode;
    s_ep_in_bench_ep_count = ep_count;
    s_ep_in_bench_internal_alloc_ok = 0;
    s_ep_in_bench_psram_free_before =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_ep_in_bench_psram_largest_before =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (source_mode == HBPROBE_LA_EP_IN_BENCH_SOURCE_INTERNAL_DMA) {
        if (s_ep_in_bench_internal_block == NULL ||
            s_ep_in_bench_block_bytes != block_bytes) {
            heap_caps_free(s_ep_in_bench_internal_block);
            s_ep_in_bench_internal_block = heap_caps_aligned_alloc(
                HBPROBE_LA_CACHE_LINE_SIZE, block_bytes,
                MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
            if (s_ep_in_bench_internal_block == NULL) {
                s_ep_in_bench_last_error = (uint32_t)ESP_ERR_NO_MEM;
                return ESP_ERR_NO_MEM;
            }
        }
        s_ep_in_bench_internal_alloc_ok = 1;
        s_ep_in_bench_buffer_bytes = block_bytes;
        s_ep_in_bench_block_bytes = block_bytes;
        s_ep_in_bench_block_count = 1;
        s_ep_in_bench_psram_free_after_alloc =
            (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_ep_in_bench_psram_largest_after_alloc =
            (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        hbprobe_la_ep_in_bench_fill_pattern(s_ep_in_bench_internal_block, block_bytes);
        return ESP_OK;
    }

    uint32_t requested_buffer = s_ep_in_bench_requested_buffer_bytes ?
        s_ep_in_bench_requested_buffer_bytes : HBPROBE_LA_EP_IN_BENCH_DEFAULT_BUFFER_BYTES;
    requested_buffer = hbprobe_la_cache_sync_len(requested_buffer);
    uint32_t block_count = requested_buffer / block_bytes;
    if (block_count == 0U) {
        block_count = 1U;
    }
    uint32_t buffer_bytes = block_count * block_bytes;

    if (s_ep_in_bench_buffer == NULL ||
        s_ep_in_bench_buffer_bytes != buffer_bytes ||
        s_ep_in_bench_block_bytes != block_bytes) {
        heap_caps_free(s_ep_in_bench_buffer);
        s_ep_in_bench_buffer = NULL;
        s_ep_in_bench_buffer_bytes = 0;
        s_ep_in_bench_block_bytes = 0;
        s_ep_in_bench_block_count = 0;

        s_ep_in_bench_buffer = heap_caps_aligned_alloc(
            HBPROBE_LA_CACHE_LINE_SIZE, buffer_bytes,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
        if (s_ep_in_bench_buffer == NULL) {
            s_ep_in_bench_last_error = (uint32_t)ESP_ERR_NO_MEM;
            return ESP_ERR_NO_MEM;
        }
        s_ep_in_bench_psram_free_after_alloc =
            (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_ep_in_bench_psram_largest_after_alloc =
            (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_ep_in_bench_buffer_bytes = buffer_bytes;
        s_ep_in_bench_block_bytes = block_bytes;
        s_ep_in_bench_block_count = block_count;
        heap_caps_free(s_ep_in_bench_block_state);
        s_ep_in_bench_block_state = NULL;
    } else {
        s_ep_in_bench_psram_free_after_alloc =
            (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_ep_in_bench_psram_largest_after_alloc =
            (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }

    if (source_mode == HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_RING &&
        s_ep_in_bench_block_state == NULL) {
        s_ep_in_bench_block_state = heap_caps_calloc(
            block_count, sizeof(s_ep_in_bench_block_state[0]),
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (s_ep_in_bench_block_state == NULL) {
            s_ep_in_bench_last_error = (uint32_t)ESP_ERR_NO_MEM;
            return ESP_ERR_NO_MEM;
        }
    }

    hbprobe_la_ep_in_bench_fill_pattern(s_ep_in_bench_buffer, s_ep_in_bench_buffer_bytes);
    return ESP_OK;
}

static esp_err_t hbprobe_la_ep_in_bench_start(void)
{
    if (s_active || s_debug_capture_active || s_ep_in_bench_in_flight) {
        s_ep_in_bench_last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = hbprobe_la_ep_in_bench_alloc_prepare();
    if (ret != ESP_OK) {
        return ret;
    }
    hbprobe_la_ep_in_bench_reset_counters();
    if (s_ep_in_bench_source_mode == HBPROBE_LA_EP_IN_BENCH_SOURCE_PSRAM_RING) {
        if (s_ep_in_bench_block_state == NULL) {
            s_ep_in_bench_last_error = (uint32_t)ESP_ERR_INVALID_STATE;
            return ESP_ERR_INVALID_STATE;
        }
        memset(s_ep_in_bench_block_state, HBPROBE_LA_EP_IN_BENCH_BLOCK_FREE,
               s_ep_in_bench_block_count);
        s_ep_in_bench_ring_free_blocks = s_ep_in_bench_block_count;
    }
    s_ep_in_bench_active = true;
    s_ep_in_bench_syncing = true;
    s_ep_in_bench_start_us = (uint64_t)esp_timer_get_time();
    if (s_ep_in_bench_sync_task != NULL) {
        xTaskNotifyGive(s_ep_in_bench_sync_task);
    }
    return ESP_OK;
}

static void hbprobe_la_ep_in_bench_release_buffers(void)
{
    if (s_ep_in_bench_active || s_ep_in_bench_in_flight || s_ep_in_bench_syncing) {
        return;
    }
    heap_caps_free(s_ep_in_bench_buffer);
    s_ep_in_bench_buffer = NULL;
    heap_caps_free(s_ep_in_bench_internal_block);
    s_ep_in_bench_internal_block = NULL;
    heap_caps_free(s_ep_in_bench_block_state);
    s_ep_in_bench_block_state = NULL;
}

static void hbprobe_la_ep_in_bench_stop(void)
{
    s_ep_in_bench_active = false;
    if (s_ep_in_bench_sync_task != NULL) {
        xTaskNotifyGive(s_ep_in_bench_sync_task);
    }
    hbprobe_la_ep_in_bench_release_buffers();
}

static void hbprobe_la_ep_in_bench_submit_next(void)
{
    bool internal_source =
        s_ep_in_bench_source_mode == HBPROBE_LA_EP_IN_BENCH_SOURCE_INTERNAL_DMA;
    bool ring_source = hbprobe_la_ep_in_bench_ring_source();
    if (!s_ep_in_bench_active || !s_usb_open || s_ep_in_bench_block_bytes == 0U) {
        return;
    }
    if (internal_source && s_ep_in_bench_internal_block == NULL) {
        return;
    }
    if (!internal_source && s_ep_in_bench_buffer == NULL) {
        return;
    }
    if (ring_source && s_ep_in_bench_block_state == NULL) {
        return;
    }
    uint32_t synced_blocks = s_ep_in_bench_synced_blocks;
    uint32_t block_count = s_ep_in_bench_block_count;
    if (!ring_source) {
        if (synced_blocks == 0U) {
            return;
        }
        if (synced_blocks > block_count) {
            synced_blocks = block_count;
        }
    }

    uint32_t ep_count = s_ep_in_bench_ep_count;
    if (ep_count == 0U || ep_count > HBPROBE_LA_EP_IN_BENCH_MAX_EPS) {
        ep_count = 1U;
    }
    for (uint32_t slot = 0; slot < ep_count; slot++) {
        if (s_ep_in_bench_ep_in_flight[slot]) {
            continue;
        }
        uint32_t block = s_ep_in_bench_current_block;
        if (ring_source) {
            bool found = false;
            portENTER_CRITICAL(&s_la_state_lock);
            for (uint32_t attempt = 0; attempt < block_count; attempt++) {
                if (block >= block_count) {
                    block = 0U;
                    s_ep_in_bench_ring_wrap_count++;
                }
                if (s_ep_in_bench_block_state[block] ==
                    HBPROBE_LA_EP_IN_BENCH_BLOCK_READY) {
                    s_ep_in_bench_block_state[block] =
                        HBPROBE_LA_EP_IN_BENCH_BLOCK_IN_FLIGHT;
                    if (s_ep_in_bench_ring_ready_blocks > 0U) {
                        s_ep_in_bench_ring_ready_blocks--;
                    }
                    s_ep_in_bench_ring_inflight_blocks++;
                    s_ep_in_bench_ep_in_flight[slot] = true;
                    s_ep_in_bench_in_flight = true;
                    s_ep_in_bench_inflight_block[slot] = block;
                    s_ep_in_bench_synced_blocks = s_ep_in_bench_ring_ready_blocks;
                    s_ep_in_bench_current_block = block + 1U;
                    found = true;
                    break;
                }
                block++;
            }
            portEXIT_CRITICAL(&s_la_state_lock);
            if (!found) {
                continue;
            }
        } else {
            if (block >= synced_blocks) {
                block = 0U;
            }
        }
        uint8_t *ptr = internal_source ? s_ep_in_bench_internal_block :
            s_ep_in_bench_buffer + (size_t)block * s_ep_in_bench_block_bytes;
        uint8_t ep_addr = hbprobe_la_ep_in_bench_ep_addr(slot);
        if (!usbd_edpt_claim(0, ep_addr)) {
            s_ep_in_bench_claim_fail_count++;
            if (ring_source) {
                portENTER_CRITICAL(&s_la_state_lock);
                s_ep_in_bench_block_state[block] =
                    HBPROBE_LA_EP_IN_BENCH_BLOCK_READY;
                s_ep_in_bench_ring_ready_blocks++;
                if (s_ep_in_bench_ring_inflight_blocks > 0U) {
                    s_ep_in_bench_ring_inflight_blocks--;
                }
                s_ep_in_bench_ep_in_flight[slot] = false;
                hbprobe_la_ep_in_bench_update_inflight_any();
                s_ep_in_bench_synced_blocks = s_ep_in_bench_ring_ready_blocks;
                portEXIT_CRITICAL(&s_la_state_lock);
            }
            continue;
        }
        if (!ring_source) {
            s_ep_in_bench_ep_in_flight[slot] = true;
            s_ep_in_bench_in_flight = true;
            s_ep_in_bench_inflight_block[slot] = block;
        }
        if (!internal_source && !ring_source) {
            esp_err_t header_ret =
                hbprobe_la_ep_in_bench_prepare_block_header(ptr, block);
            if (header_ret != ESP_OK) {
                s_ep_in_bench_ep_in_flight[slot] = false;
                hbprobe_la_ep_in_bench_update_inflight_any();
                s_ep_in_bench_xfer_fail_count++;
                s_ep_in_bench_last_error = (uint32_t)header_ret;
                usbd_edpt_release(0, ep_addr);
                continue;
            }
        }
        bool ok = usbd_edpt_xfer(0, ep_addr, ptr, s_ep_in_bench_block_bytes);
        if (!ok) {
            if (ring_source) {
                portENTER_CRITICAL(&s_la_state_lock);
                s_ep_in_bench_block_state[block] =
                    HBPROBE_LA_EP_IN_BENCH_BLOCK_READY;
                s_ep_in_bench_ring_ready_blocks++;
                if (s_ep_in_bench_ring_inflight_blocks > 0U) {
                    s_ep_in_bench_ring_inflight_blocks--;
                }
                s_ep_in_bench_ep_in_flight[slot] = false;
                hbprobe_la_ep_in_bench_update_inflight_any();
                s_ep_in_bench_synced_blocks = s_ep_in_bench_ring_ready_blocks;
                portEXIT_CRITICAL(&s_la_state_lock);
            } else {
                s_ep_in_bench_ep_in_flight[slot] = false;
                hbprobe_la_ep_in_bench_update_inflight_any();
            }
            s_ep_in_bench_xfer_fail_count++;
            s_ep_in_bench_last_error = (uint32_t)ESP_FAIL;
            usbd_edpt_release(0, ep_addr);
            continue;
        }
        if (!ring_source) {
            block++;
            if (block >= synced_blocks) {
                block = 0U;
            }
            s_ep_in_bench_current_block = block;
        }
        if (s_ep_in_bench_first_submit_us == 0U) {
            s_ep_in_bench_first_submit_us = (uint64_t)esp_timer_get_time();
        }
        s_ep_in_bench_submit_count++;
        s_ep_in_bench_bytes_submitted += s_ep_in_bench_block_bytes;
    }
}

static void hbprobe_la_ep_in_bench_sync_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        bool internal_source =
            s_ep_in_bench_source_mode == HBPROBE_LA_EP_IN_BENCH_SOURCE_INTERNAL_DMA;
        bool ring_source = hbprobe_la_ep_in_bench_ring_source();
        if (s_ep_in_bench_block_bytes == 0U ||
            (internal_source && s_ep_in_bench_internal_block == NULL) ||
            (!internal_source && s_ep_in_bench_buffer == NULL) ||
            (ring_source && s_ep_in_bench_block_state == NULL)) {
            s_ep_in_bench_syncing = false;
            continue;
        }
        if (ring_source) {
            while (s_ep_in_bench_active) {
                int32_t selected = -1;
                portENTER_CRITICAL(&s_la_state_lock);
                for (uint32_t attempt = 0; attempt < s_ep_in_bench_block_count; attempt++) {
                    uint32_t block = s_ep_in_bench_ring_sync_cursor;
                    if (block >= s_ep_in_bench_block_count) {
                        block = 0U;
                    }
                    s_ep_in_bench_ring_sync_cursor = block + 1U;
                    if (s_ep_in_bench_block_state[block] ==
                        HBPROBE_LA_EP_IN_BENCH_BLOCK_FREE) {
                        s_ep_in_bench_block_state[block] =
                            HBPROBE_LA_EP_IN_BENCH_BLOCK_SYNCING;
                        if (s_ep_in_bench_ring_free_blocks > 0U) {
                            s_ep_in_bench_ring_free_blocks--;
                        }
                        s_ep_in_bench_ring_syncing_blocks++;
                        selected = (int32_t)block;
                        break;
                    }
                }
                portEXIT_CRITICAL(&s_la_state_lock);

                if (selected < 0) {
                    (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
                    continue;
                }

                uint32_t i = (uint32_t)selected;
                uint8_t *ptr = s_ep_in_bench_buffer + (size_t)i * s_ep_in_bench_block_bytes;
                esp_err_t ret = hbprobe_la_ep_in_bench_prepare_block_header(ptr, i);
                int64_t start_us = esp_timer_get_time();
                if (ret == ESP_OK) {
                    ret = esp_cache_msync(ptr, hbprobe_la_cache_sync_len(s_ep_in_bench_block_bytes),
                                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
                }
                uint32_t sync_us = (uint32_t)(esp_timer_get_time() - start_us);
                s_ep_in_bench_cache_sync_count++;
                s_ep_in_bench_ring_resync_count++;
                s_ep_in_bench_cache_sync_total_us += sync_us;
                if (sync_us > s_ep_in_bench_cache_sync_max_us) {
                    s_ep_in_bench_cache_sync_max_us = sync_us;
                }

                portENTER_CRITICAL(&s_la_state_lock);
                if (s_ep_in_bench_ring_syncing_blocks > 0U) {
                    s_ep_in_bench_ring_syncing_blocks--;
                }
                if (ret != ESP_OK || !s_ep_in_bench_active) {
                    s_ep_in_bench_block_state[i] =
                        HBPROBE_LA_EP_IN_BENCH_BLOCK_FREE;
                    s_ep_in_bench_ring_free_blocks++;
                } else {
                    s_ep_in_bench_block_state[i] =
                        HBPROBE_LA_EP_IN_BENCH_BLOCK_READY;
                    s_ep_in_bench_ring_ready_blocks++;
                }
                s_ep_in_bench_synced_blocks = s_ep_in_bench_ring_ready_blocks;
                portEXIT_CRITICAL(&s_la_state_lock);

                if (ret != ESP_OK) {
                    s_ep_in_bench_sync_error = (uint32_t)ret;
                    s_ep_in_bench_last_error = (uint32_t)ret;
                    s_ep_in_bench_active = false;
                    break;
                }
                hbprobe_la_ep_in_bench_submit_next();
            }
        } else {
            for (uint32_t i = 0; i < s_ep_in_bench_block_count; i++) {
                if (!s_ep_in_bench_active) {
                    break;
                }
                uint8_t *ptr = internal_source ? s_ep_in_bench_internal_block :
                    s_ep_in_bench_buffer + (size_t)i * s_ep_in_bench_block_bytes;
                int64_t start_us = esp_timer_get_time();
                esp_err_t ret = esp_cache_msync(ptr, hbprobe_la_cache_sync_len(s_ep_in_bench_block_bytes),
                                                ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                                                ESP_CACHE_MSYNC_FLAG_DIR_C2M);
                uint32_t sync_us = (uint32_t)(esp_timer_get_time() - start_us);
                s_ep_in_bench_cache_sync_count++;
                s_ep_in_bench_cache_sync_total_us += sync_us;
                if (sync_us > s_ep_in_bench_cache_sync_max_us) {
                    s_ep_in_bench_cache_sync_max_us = sync_us;
                }
                if (ret != ESP_OK) {
                    s_ep_in_bench_sync_error = (uint32_t)ret;
                    s_ep_in_bench_last_error = (uint32_t)ret;
                    s_ep_in_bench_active = false;
                    break;
                }
                s_ep_in_bench_synced_blocks = i + 1U;
                hbprobe_la_ep_in_bench_submit_next();
            }
            hbprobe_la_ep_in_bench_submit_next();
        }
        s_ep_in_bench_syncing = false;
        hbprobe_la_ep_in_bench_release_buffers();
    }
}

static void hbprobe_la_ep_in_bench_get_info(hbprobe_la_ep_in_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_EP_IN_BENCH_MAGIC;
    info->version = 1U;
    info->active = s_ep_in_bench_active ? 1U : 0U;
    info->buffer_bytes = s_ep_in_bench_buffer_bytes;
    info->block_bytes = s_ep_in_bench_block_bytes;
    info->block_count = s_ep_in_bench_block_count;
    info->synced_blocks = s_ep_in_bench_synced_blocks;
    info->sync_complete = (!s_ep_in_bench_syncing &&
                           s_ep_in_bench_synced_blocks >= s_ep_in_bench_block_count) ? 1U : 0U;
    info->sync_error = s_ep_in_bench_sync_error;
    info->submit_count = s_ep_in_bench_submit_count;
    info->complete_count = s_ep_in_bench_complete_count;
    info->claim_fail_count = s_ep_in_bench_claim_fail_count;
    info->xfer_fail_count = s_ep_in_bench_xfer_fail_count;
    info->stale_complete_count = s_ep_in_bench_stale_complete_count;
    info->in_flight = hbprobe_la_ep_in_bench_inflight_count();
    info->current_block = s_ep_in_bench_current_block;
    info->ep_addr = HBPROBE_LA_EP_IN0;
    info->ep_count = s_ep_in_bench_ep_count;
    info->in_flight_mask = hbprobe_la_ep_in_bench_inflight_mask();
    info->last_error = s_ep_in_bench_last_error;
    info->psram_free_before = s_ep_in_bench_psram_free_before;
    info->psram_largest_before = s_ep_in_bench_psram_largest_before;
    info->psram_free_after_alloc = s_ep_in_bench_psram_free_after_alloc;
    info->psram_largest_after_alloc = s_ep_in_bench_psram_largest_after_alloc;
    info->cache_sync_count = s_ep_in_bench_cache_sync_count;
    info->cache_sync_avg_us = s_ep_in_bench_cache_sync_count ?
        (uint32_t)(s_ep_in_bench_cache_sync_total_us / s_ep_in_bench_cache_sync_count) : 0U;
    info->cache_sync_max_us = s_ep_in_bench_cache_sync_max_us;
    info->first_submit_us = s_ep_in_bench_first_submit_us > s_ep_in_bench_start_us ?
        (uint32_t)(s_ep_in_bench_first_submit_us - s_ep_in_bench_start_us) : 0U;
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    uint64_t elapsed_us = s_ep_in_bench_start_us && now_us > s_ep_in_bench_start_us ?
        now_us - s_ep_in_bench_start_us : 0ULL;
    info->elapsed_us = elapsed_us > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed_us;
    info->source_mode = s_ep_in_bench_source_mode;
    info->internal_alloc_ok = s_ep_in_bench_internal_alloc_ok;
    info->ring_ready_blocks = s_ep_in_bench_ring_ready_blocks;
    info->ring_free_blocks = s_ep_in_bench_ring_free_blocks;
    info->ring_syncing_blocks = s_ep_in_bench_ring_syncing_blocks;
    info->ring_inflight_blocks = s_ep_in_bench_ring_inflight_blocks;
    info->ring_wrap_count = s_ep_in_bench_ring_wrap_count;
    info->ring_resync_count = s_ep_in_bench_ring_resync_count;
    info->bytes_submitted = s_ep_in_bench_bytes_submitted;
    info->bytes_completed = s_ep_in_bench_bytes_completed;
    info->bytes_per_sec = hbprobe_la_rate_u64(s_ep_in_bench_bytes_completed, elapsed_us);
}

static void hbprobe_la_init_counter_mins(void)
{
    s_counters.partial_min_bytes = UINT32_MAX;
    s_counters.usb_aggregate_min_frames = UINT32_MAX;
    s_counters.usb_aggregate_min_bytes = UINT32_MAX;
    s_counters.raw_pack_impl = s_raw_pack_selected_impl;
    s_counters.raw_pack_validated = s_raw_pack_validated ? 1U : 0U;
}

static void IRAM_ATTR hbprobe_la_note_partial_from_isr(uint32_t recv_bytes, uint32_t copied_bytes)
{
    portENTER_CRITICAL_ISR(&s_la_state_lock);
    s_counters.partial_callback_count++;
    s_counters.partial_total_bytes += recv_bytes;
    s_counters.isr_memcpy_bytes += copied_bytes;
    if (recv_bytes < s_counters.partial_min_bytes) {
        s_counters.partial_min_bytes = recv_bytes;
    }
    if (recv_bytes > s_counters.partial_max_bytes) {
        s_counters.partial_max_bytes = recv_bytes;
    }
    portEXIT_CRITICAL_ISR(&s_la_state_lock);
}

static void IRAM_ATTR hbprobe_la_note_bench_partial_from_isr(uint32_t recv_bytes,
                                                            uint32_t copied_bytes,
                                                            uint32_t callback_cycles)
{
    portENTER_CRITICAL_ISR(&s_la_state_lock);
    s_counters.partial_callback_count++;
    s_counters.partial_total_bytes += recv_bytes;
    s_counters.isr_memcpy_bytes += copied_bytes;
    s_counters.callback_total_cycles += callback_cycles;
    if (callback_cycles > s_counters.callback_max_cycles) {
        s_counters.callback_max_cycles = callback_cycles;
    }
    if (recv_bytes < s_counters.partial_min_bytes) {
        s_counters.partial_min_bytes = recv_bytes;
    }
    if (recv_bytes > s_counters.partial_max_bytes) {
        s_counters.partial_max_bytes = recv_bytes;
    }
    portEXIT_CRITICAL_ISR(&s_la_state_lock);
}

static void IRAM_ATTR hbprobe_la_note_raw_take_from_isr(void)
{
    portENTER_CRITICAL_ISR(&s_la_state_lock);
    s_raw_blocks_in_use++;
    if (s_raw_blocks_in_use > s_counters.raw_ring_high_watermark) {
        s_counters.raw_ring_high_watermark = s_raw_blocks_in_use;
    }
    portEXIT_CRITICAL_ISR(&s_la_state_lock);
}

static void hbprobe_la_note_raw_free(void)
{
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_raw_blocks_in_use > 0U) {
        s_raw_blocks_in_use--;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void IRAM_ATTR hbprobe_la_note_raw_free_from_isr(void)
{
    portENTER_CRITICAL_ISR(&s_la_state_lock);
    if (s_raw_blocks_in_use > 0U) {
        s_raw_blocks_in_use--;
    }
    portEXIT_CRITICAL_ISR(&s_la_state_lock);
}

static void hbprobe_la_note_comp_take(void)
{
    portENTER_CRITICAL(&s_la_state_lock);
    s_comp_blocks_in_use++;
    if (s_comp_blocks_in_use > s_counters.comp_ring_high_watermark) {
        s_counters.comp_ring_high_watermark = s_comp_blocks_in_use;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_comp_free(void)
{
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_comp_blocks_in_use > 0U) {
        s_comp_blocks_in_use--;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_usb_take(void)
{
    portENTER_CRITICAL(&s_la_state_lock);
    s_usb_blocks_in_use++;
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_usb_free(void)
{
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_usb_blocks_in_use > 0U) {
        s_usb_blocks_in_use--;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_encode_time(uint32_t encode_us)
{
    portENTER_CRITICAL(&s_la_state_lock);
    s_counters.encode_count++;
    s_counters.encode_total_us += encode_us;
    s_counters.encode_avg_us = (uint32_t)(s_counters.encode_total_us / s_counters.encode_count);
    if (encode_us > s_counters.encode_max_us) {
        s_counters.encode_max_us = encode_us;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_raw_path_time(uint32_t encode_us)
{
    portENTER_CRITICAL(&s_la_state_lock);
    s_counters.raw_path_count++;
    s_counters.raw_path_total_us += encode_us;
    s_counters.raw_path_avg_us = (uint32_t)(s_counters.raw_path_total_us / s_counters.raw_path_count);
    if (encode_us > s_counters.raw_path_max_us) {
        s_counters.raw_path_max_us = encode_us;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_raw_lut_pack_time(uint32_t pack_us)
{
    portENTER_CRITICAL(&s_la_state_lock);
    s_counters.raw_lut_pack_count++;
    s_counters.raw_lut_pack_total_us += pack_us;
    s_counters.raw_lut_pack_avg_us =
        (uint32_t)(s_counters.raw_lut_pack_total_us / s_counters.raw_lut_pack_count);
    if (pack_us > s_counters.raw_lut_pack_max_us) {
        s_counters.raw_lut_pack_max_us = pack_us;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_raw_direct_pack_time(uint32_t pack_us)
{
    portENTER_CRITICAL(&s_la_state_lock);
    s_counters.raw_direct_pack_count++;
    s_counters.raw_direct_pack_total_us += pack_us;
    s_counters.raw_direct_pack_avg_us =
        (uint32_t)(s_counters.raw_direct_pack_total_us / s_counters.raw_direct_pack_count);
    if (pack_us > s_counters.raw_direct_pack_max_us) {
        s_counters.raw_direct_pack_max_us = pack_us;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_note_rle_path_time(uint32_t encode_us)
{
    portENTER_CRITICAL(&s_la_state_lock);
    s_counters.rle_path_count++;
    s_counters.rle_path_total_us += encode_us;
    s_counters.rle_path_avg_us = (uint32_t)(s_counters.rle_path_total_us / s_counters.rle_path_count);
    if (encode_us > s_counters.rle_path_max_us) {
        s_counters.rle_path_max_us = encode_us;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
}

static uint32_t hbprobe_la_checksum32(const uint8_t *data, uint32_t len)
{
    uint32_t hash = 2166136261UL;
    for (uint32_t i = 0; i < len; i++) {
        hash ^= data[i];
        hash *= 16777619UL;
    }
    return hash;
}

static uint32_t hbprobe_la_active_channel_count(void)
{
    uint32_t channel_mask = s_channel_mask & ((1UL << HBPROBE_LA_CHANNEL_COUNT) - 1UL);
    return (uint32_t)__builtin_popcount(channel_mask);
}

static uint32_t hbprobe_la_estimated_raw_bytes_per_sec(void)
{
    const uint32_t active_channels = hbprobe_la_active_channel_count();
    const uint64_t bit_rate = (uint64_t)s_sample_rate_hz * active_channels;
    const uint64_t byte_rate = (bit_rate + 7ULL) / 8ULL;
    return byte_rate > UINT32_MAX ? UINT32_MAX : (uint32_t)byte_rate;
}

static uint64_t hbprobe_la_rate_u64(uint64_t bytes, uint64_t duration_us)
{
    return duration_us ? (bytes * 1000000ULL) / duration_us : 0ULL;
}

static hbprobe_la_comp_policy_t hbprobe_la_select_comp_policy(void)
{
    if (s_comp_policy == HBPROBE_LA_COMP_RAW || s_comp_policy == HBPROBE_LA_COMP_RLE) {
        return s_comp_policy;
    }

    const uint32_t estimated_raw_bytes_per_sec = hbprobe_la_estimated_raw_bytes_per_sec();
    s_counters.estimated_raw_bytes_per_sec = estimated_raw_bytes_per_sec;
    s_counters.auto_raw_safe_limit_bytes_per_sec = HBPROBE_LA_AUTO_RAW_SAFE_BYTES_PER_SEC;

    if (estimated_raw_bytes_per_sec <= HBPROBE_LA_AUTO_RAW_SAFE_BYTES_PER_SEC) {
        s_counters.comp_auto_raw_bandwidth_forced_count++;
        s_counters.comp_auto_raw_forced_count++;
        return HBPROBE_LA_COMP_RAW;
    }

    const uint32_t raw_force_threshold =
        (HBPROBE_LA_RAW_BLOCK_COUNT * HBPROBE_LA_COMP_QUEUE_FORCE_THRESHOLD_PCT + 99U) / 100U;
    const uint32_t comp_force_threshold =
        (HBPROBE_LA_COMP_BLOCK_COUNT * HBPROBE_LA_COMP_QUEUE_FORCE_THRESHOLD_PCT + 99U) / 100U;
    if (s_raw_blocks_in_use >= raw_force_threshold || s_comp_blocks_in_use >= comp_force_threshold) {
        s_auto_force_raw_blocks = HBPROBE_LA_COMP_AUTO_FORCE_RAW_BLOCKS;
    }

    if (s_auto_force_raw_blocks > 0U) {
        s_auto_force_raw_blocks--;
        s_counters.comp_auto_raw_cooldown_count++;
        s_counters.comp_auto_raw_forced_count++;
        return HBPROBE_LA_COMP_RAW;
    }

    const uint32_t raw_attempt_threshold =
        (HBPROBE_LA_RAW_BLOCK_COUNT * HBPROBE_LA_COMP_RLE_QUEUE_ATTEMPT_THRESHOLD_PCT + 99U) / 100U;
    const uint32_t comp_attempt_threshold =
        (HBPROBE_LA_COMP_BLOCK_COUNT * HBPROBE_LA_COMP_RLE_QUEUE_ATTEMPT_THRESHOLD_PCT + 99U) / 100U;
    if (s_raw_blocks_in_use >= raw_attempt_threshold || s_comp_blocks_in_use >= comp_attempt_threshold) {
        s_counters.comp_auto_raw_pressure_forced_count++;
        s_counters.comp_auto_raw_forced_count++;
        return HBPROBE_LA_COMP_RAW;
    }

    s_counters.comp_auto_rle_attempt_count++;
    s_counters.comp_rle_attempt_count++;
    return HBPROBE_LA_COMP_RLE;
}

static void hbprobe_la_stop_bitscrambler(void);

static void hbprobe_la_force_rx_clk_output(void)
{
    const gpio_num_t clk_gpio = HBPROBE_LA_RX_CLK_OUT_GPIO;
    if (clk_gpio < 0) {
        return;
    }

    gpio_reset_pin(clk_gpio);
    gpio_set_pull_mode(clk_gpio, GPIO_FLOATING);
    gpio_set_drive_capability(clk_gpio, GPIO_DRIVE_CAP_3);
    esp_rom_gpio_connect_out_signal(clk_gpio,
                                    PARLIO_RX_CLK_PAD_OUT_IDX,
                                    false, false);
    GPIO.func_out_sel_cfg[clk_gpio].oen_sel = 1;
    GPIO.enable_w1ts.val = BIT(clk_gpio);
}
static esp_err_t hbprobe_la_alloc_parlio_payload(size_t payload_bytes);
static esp_err_t hbprobe_la_alloc_debug_buffers(size_t payload_bytes);
static uint32_t hbprobe_la_word_rle_estimate_16x4_u64_mask(
    const uint8_t *raw, uint32_t group_count, uint32_t active_channels);
static uint32_t hbprobe_la_word_rle_estimate_16x4_pair_u64_mask(
    const uint8_t *raw, uint32_t group_count, uint32_t active_pairs);
static esp_err_t hbprobe_la_word_rle_prod_encode_range(hbprobe_la_word_rle_prod_ctx_t *ctx);
static bool hbprobe_la_word_rle_ensure_prod_workers(void);
static void hbprobe_la_word_rle_destroy_prod_workers(void);
static void hbprobe_la_word_rle_prod_worker(void *arg);

static HBPROBE_LA_PRLE_HOT_ATTR void hbprobe_la_put_u16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static HBPROBE_LA_PRLE_HOT_ATTR void hbprobe_la_put_u32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static HBPROBE_LA_PRLE_HOT_ATTR uint32_t hbprobe_la_get_u32(const uint8_t *src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static HBPROBE_LA_PRLE_HOT_ATTR uint64_t hbprobe_la_get_u64(const uint8_t *src)
{
    return (uint64_t)hbprobe_la_get_u32(src) |
           ((uint64_t)hbprobe_la_get_u32(src + 4) << 32);
}

static HBPROBE_LA_PRLE_HOT_ATTR void hbprobe_la_put_u64(uint8_t *dst, uint64_t value)
{
    hbprobe_la_put_u32(dst, (uint32_t)value);
    hbprobe_la_put_u32(dst + 4, (uint32_t)(value >> 32));
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_varint_put(uint8_t *dst, size_t capacity,
                                                          size_t *offset, uint32_t value)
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

static uint32_t hbprobe_la_varint_len(uint32_t value)
{
    uint32_t len = 1;
    while (value >= 0x80U) {
        value >>= 7;
        len++;
    }
    return len;
}

static uint8_t hbprobe_la_channel_bit_at(const uint8_t *raw, uint32_t sample, uint32_t channel)
{
    const uint32_t group = sample >> 2;
    const uint32_t bit_in_group = sample & 3U;
    const uint32_t pair = channel >> 1;
    const uint32_t shift = ((channel & 1U) << 2) + bit_in_group;
    return (uint8_t)((raw[group * 8U + pair] >> shift) & 1U);
}

static bool hbprobe_la_encode_rle_channel(const uint8_t *raw, uint32_t sample_count,
                                          uint32_t channel, uint8_t *dst, size_t capacity,
                                          size_t *encoded_len, uint8_t *initial_level,
                                          uint32_t *run_count)
{
    if (sample_count == 0U) {
        *encoded_len = 0;
        *initial_level = 0;
        *run_count = 0;
        return true;
    }

    size_t offset = 0;
    uint8_t level = hbprobe_la_channel_bit_at(raw, 0, channel);
    uint8_t current = level;
    uint32_t run = 1;
    uint32_t runs = 0;

    for (uint32_t i = 1; i < sample_count; i++) {
        uint8_t bit = hbprobe_la_channel_bit_at(raw, i, channel);
        if (bit == current && run < UINT32_MAX) {
            run++;
            continue;
        }
        if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
            return false;
        }
        runs++;
        current = bit;
        run = 1;
    }

    if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
        return false;
    }
    runs++;

    *encoded_len = offset;
    *initial_level = level;
    *run_count = runs;
    return true;
}

static bool hbprobe_la_pack_raw_channel_fast(const uint8_t *raw, uint32_t group_count,
                                             uint32_t channel, uint8_t *dst, size_t capacity,
                                             size_t *encoded_len, uint8_t *initial_level)
{
    const size_t raw_len = (group_count + 1U) / 2U;
    if (raw_len > capacity) {
        return false;
    }

    const uint32_t pair = channel >> 1;
    const uint32_t shift = (channel & 1U) << 2;
    *initial_level = group_count ? (uint8_t)((raw[pair] >> shift) & 1U) : 0U;

    uint32_t out = 0;
    uint32_t group = 0;
    for (; group + 1U < group_count; group += 2U) {
        const uint8_t lo = (uint8_t)((raw[group * 8U + pair] >> shift) & 0x0FU);
        const uint8_t hi = (uint8_t)((raw[(group + 1U) * 8U + pair] >> shift) & 0x0FU);
        dst[out++] = (uint8_t)(lo | (hi << 4));
    }
    if (group < group_count) {
        dst[out++] = (uint8_t)((raw[group * 8U + pair] >> shift) & 0x0FU);
    }

    *encoded_len = raw_len;
    return true;
}

static inline uint16_t hbprobe_la_raw_pair_lut_value(uint8_t group0_pair, uint8_t group1_pair)
{
    const uint8_t even = (uint8_t)((group0_pair & 0x0FU) | ((group1_pair & 0x0FU) << 4));
    const uint8_t odd = (uint8_t)(((group0_pair >> 4) & 0x0FU) | (group1_pair & 0xF0U));
    return (uint16_t)even | ((uint16_t)odd << 8);
}

static inline uint16_t hbprobe_la_raw_pair_lookup(uint8_t group0_pair, uint8_t group1_pair)
{
    if (s_raw_pair_lut_ready && s_raw_pair_lut != NULL) {
        return s_raw_pair_lut[(uint16_t)group0_pair | ((uint16_t)group1_pair << 8)];
    }
    return hbprobe_la_raw_pair_lut_value(group0_pair, group1_pair);
}

static bool hbprobe_la_pack_raw_channels_direct(const uint8_t *raw, uint32_t group_count,
                                                uint8_t **payload_by_channel,
                                                size_t channel_len)
{
    if (channel_len != (group_count + 1U) / 2U) {
        return false;
    }

    uint32_t group = 0;
    size_t out = 0;
    for (; group + 1U < group_count; group += 2U, out++) {
        const uint8_t *group0 = raw + group * 8U;
        const uint8_t *group1 = group0 + 8U;
        for (uint32_t pair = 0; pair < HBPROBE_LA_CHANNEL_COUNT / 2U; pair++) {
            const uint8_t g0 = group0[pair];
            const uint8_t g1 = group1[pair];
            const uint8_t even = (uint8_t)((g0 & 0x0FU) | ((g1 & 0x0FU) << 4));
            const uint8_t odd = (uint8_t)((g0 >> 4) | (g1 & 0xF0U));
            const uint32_t even_ch = pair * 2U;
            const uint32_t odd_ch = even_ch + 1U;
            if (payload_by_channel[even_ch] != NULL) {
                payload_by_channel[even_ch][out] = even;
            }
            if (payload_by_channel[odd_ch] != NULL) {
                payload_by_channel[odd_ch][out] = odd;
            }
        }
    }

    if (group < group_count) {
        const uint8_t *group0 = raw + group * 8U;
        for (uint32_t pair = 0; pair < HBPROBE_LA_CHANNEL_COUNT / 2U; pair++) {
            const uint32_t even_ch = pair * 2U;
            const uint32_t odd_ch = even_ch + 1U;
            if (payload_by_channel[even_ch] != NULL) {
                payload_by_channel[even_ch][out] = (uint8_t)(group0[pair] & 0x0FU);
            }
            if (payload_by_channel[odd_ch] != NULL) {
                payload_by_channel[odd_ch][out] = (uint8_t)((group0[pair] >> 4) & 0x0FU);
            }
        }
    }

    return true;
}

static bool hbprobe_la_pack_raw_channels_lut(const uint8_t *raw, uint32_t group_count,
                                             uint8_t **payload_by_channel,
                                             size_t channel_len)
{
    if (channel_len != (group_count + 1U) / 2U) {
        return false;
    }

    uint32_t group = 0;
    size_t out = 0;
    for (; group + 1U < group_count; group += 2U, out++) {
        const uint8_t *group0 = raw + group * 8U;
        const uint8_t *group1 = group0 + 8U;
        for (uint32_t pair = 0; pair < HBPROBE_LA_CHANNEL_COUNT / 2U; pair++) {
            const uint16_t packed = hbprobe_la_raw_pair_lookup(group0[pair], group1[pair]);
            const uint32_t even_ch = pair * 2U;
            const uint32_t odd_ch = even_ch + 1U;
            if (payload_by_channel[even_ch] != NULL) {
                payload_by_channel[even_ch][out] = (uint8_t)packed;
            }
            if (payload_by_channel[odd_ch] != NULL) {
                payload_by_channel[odd_ch][out] = (uint8_t)(packed >> 8);
            }
        }
    }

    if (group < group_count) {
        const uint8_t *group0 = raw + group * 8U;
        for (uint32_t pair = 0; pair < HBPROBE_LA_CHANNEL_COUNT / 2U; pair++) {
            const uint32_t even_ch = pair * 2U;
            const uint32_t odd_ch = even_ch + 1U;
            if (payload_by_channel[even_ch] != NULL) {
                payload_by_channel[even_ch][out] = (uint8_t)(group0[pair] & 0x0FU);
            }
            if (payload_by_channel[odd_ch] != NULL) {
                payload_by_channel[odd_ch][out] = (uint8_t)((group0[pair] >> 4) & 0x0FU);
            }
        }
    }

    return true;
}

static void hbprobe_la_write_frame_header(uint8_t *dst, uint32_t sequence,
                                          uint32_t sample_count, uint32_t payload_len,
                                          uint32_t raw_len, uint32_t flags)
{
    hbprobe_la_put_u32(dst + 0, HBPROBE_LA_FRAME_MAGIC);
    hbprobe_la_put_u16(dst + 4, HBPROBE_LA_VERSION);
    hbprobe_la_put_u16(dst + 6, HBPROBE_LA_FRAME_HEADER_SIZE);
    hbprobe_la_put_u32(dst + 8, sequence);
    hbprobe_la_put_u32(dst + 12, s_sample_rate_hz);
    hbprobe_la_put_u32(dst + 16, s_channel_mask);
    hbprobe_la_put_u32(dst + 20, sample_count);
    hbprobe_la_put_u32(dst + 24, payload_len);
    hbprobe_la_put_u32(dst + 28, flags);
    hbprobe_la_put_u32(dst + 32, raw_len);
    hbprobe_la_put_u32(dst + 36, s_counters.rx_overflow);
    hbprobe_la_put_u64(dst + 40, s_counters.raw_bytes);
}

static HBPROBE_LA_PRLE_HOT_ATTR void hbprobe_la_write_channel_header_ex(
    uint8_t *dst, uint8_t channel, uint8_t encoding, uint8_t initial_level,
    uint8_t aux, uint32_t encoded_len, uint32_t run_count)
{
    dst[0] = channel;
    dst[1] = encoding;
    dst[2] = initial_level;
    dst[3] = aux;
    hbprobe_la_put_u32(dst + 4, encoded_len);
    hbprobe_la_put_u32(dst + 8, run_count);
}

static void hbprobe_la_write_channel_header(uint8_t *dst, uint8_t channel,
                                            uint8_t encoding, uint8_t initial_level,
                                            uint32_t encoded_len, uint32_t run_count)
{
    hbprobe_la_write_channel_header_ex(dst, channel, encoding, initial_level, 0,
                                       encoded_len, run_count);
}

static bool hbprobe_la_encode_raw_block_reference(const uint8_t *raw, size_t raw_len,
                                                  hbprobe_la_comp_block_t *block)
{
    const uint32_t group_count = (uint32_t)(raw_len / 8U);
    const uint32_t sample_count = group_count * 4U;
    uint8_t *dst = block->data;
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;

    if (raw_len < 8U || (raw_len & 7U) != 0U) {
        return false;
    }

    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if ((s_channel_mask & (1UL << ch)) == 0U) {
            continue;
        }
        if (off + HBPROBE_LA_CHANNEL_HEADER_SIZE >= HBPROBE_LA_COMP_BLOCK_SIZE) {
            return false;
        }

        const size_t channel_header_off = off;
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;

        size_t encoded_len = 0;
        uint8_t initial_level = 0;
        if (!hbprobe_la_pack_raw_channel_fast(raw, group_count, ch, dst + off,
                                              HBPROBE_LA_COMP_BLOCK_SIZE - off,
                                              &encoded_len, &initial_level)) {
            return false;
        }
        hbprobe_la_write_channel_header(dst + channel_header_off, (uint8_t)ch,
                                        HBPROBE_LA_ENCODING_RAW, initial_level,
                                        (uint32_t)encoded_len, 0);
        off += encoded_len;
    }

    hbprobe_la_write_frame_header(dst, block->sequence, sample_count,
                                  (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE),
                                  (uint32_t)raw_len, 1U);
    block->len = off;
    return true;
}

static bool hbprobe_la_encode_raw_block_pair_kernel(const uint8_t *raw, size_t raw_len,
                                                    hbprobe_la_comp_block_t *block,
                                                    uint32_t impl)
{
    const uint32_t group_count = (uint32_t)(raw_len / 8U);
    const uint32_t sample_count = group_count * 4U;
    const size_t channel_len = (group_count + 1U) / 2U;
    uint8_t *dst = block->data;
    uint8_t *payload_by_channel[HBPROBE_LA_CHANNEL_COUNT] = { 0 };
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;

    if (raw_len < 8U || (raw_len & 7U) != 0U) {
        return false;
    }

    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if ((s_channel_mask & (1UL << ch)) == 0U) {
            continue;
        }
        if (off + HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_len > HBPROBE_LA_COMP_BLOCK_SIZE) {
            return false;
        }

        const uint32_t pair = ch >> 1;
        const uint32_t shift = (ch & 1U) << 2;
        const uint8_t initial_level = group_count ?
            (uint8_t)((raw[pair] >> shift) & 1U) : 0U;
        hbprobe_la_write_channel_header(dst + off, (uint8_t)ch,
                                        HBPROBE_LA_ENCODING_RAW, initial_level,
                                        (uint32_t)channel_len, 0);
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;
        payload_by_channel[ch] = dst + off;
        off += channel_len;
    }

    const int64_t pack_start_us = esp_timer_get_time();
    bool ok = false;
    if (impl == HBPROBE_LA_RAW_PACK_IMPL_LUT) {
        ok = hbprobe_la_pack_raw_channels_lut(raw, group_count, payload_by_channel, channel_len);
    } else {
        ok = hbprobe_la_pack_raw_channels_direct(raw, group_count, payload_by_channel, channel_len);
    }
    const uint32_t pack_us = (uint32_t)(esp_timer_get_time() - pack_start_us);
    if (impl == HBPROBE_LA_RAW_PACK_IMPL_LUT) {
        hbprobe_la_note_raw_lut_pack_time(pack_us);
    } else {
        hbprobe_la_note_raw_direct_pack_time(pack_us);
    }
    if (!ok) {
        return false;
    }

    hbprobe_la_write_frame_header(dst, block->sequence, sample_count,
                                  (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE),
                                  (uint32_t)raw_len, 1U);
    block->len = off;
    return true;
}

static bool hbprobe_la_encode_raw_block_direct(const uint8_t *raw, size_t raw_len,
                                               hbprobe_la_comp_block_t *block)
{
    return hbprobe_la_encode_raw_block_pair_kernel(raw, raw_len, block,
                                                  HBPROBE_LA_RAW_PACK_IMPL_DIRECT);
}

static bool hbprobe_la_encode_raw_block_lut(const uint8_t *raw, size_t raw_len,
                                            hbprobe_la_comp_block_t *block)
{
    return hbprobe_la_encode_raw_block_pair_kernel(raw, raw_len, block,
                                                  HBPROBE_LA_RAW_PACK_IMPL_LUT);
}

static bool hbprobe_la_encode_raw_block_fast(const uint8_t *raw, size_t raw_len,
                                             hbprobe_la_comp_block_t *block)
{
#if HBPROBE_LA_USE_REFERENCE_RAW_PACK
    s_counters.raw_pack_impl = HBPROBE_LA_RAW_PACK_IMPL_REFERENCE;
    return hbprobe_la_encode_raw_block_reference(raw, raw_len, block);
#else
    s_counters.raw_pack_impl = s_raw_pack_selected_impl;
    if (s_raw_pack_selected_impl == HBPROBE_LA_RAW_PACK_IMPL_LUT) {
        return hbprobe_la_encode_raw_block_lut(raw, raw_len, block);
    }
    if (s_raw_pack_selected_impl == HBPROBE_LA_RAW_PACK_IMPL_DIRECT) {
        return hbprobe_la_encode_raw_block_direct(raw, raw_len, block);
    }
    return hbprobe_la_encode_raw_block_reference(raw, raw_len, block);
#endif
}

static bool hbprobe_la_encode_rle_block_bitwise(const uint8_t *raw, size_t raw_len,
                                                hbprobe_la_comp_block_t *block,
                                                bool *rejected, bool *early_abort)
{
    const uint32_t group_count = (uint32_t)(raw_len / 8U);
    const uint32_t sample_count = group_count * 4U;
    const size_t raw_channel_len = (group_count + 1U) / 2U;
    const size_t raw_payload_len =
        hbprobe_la_active_channel_count() * (HBPROBE_LA_CHANNEL_HEADER_SIZE + raw_channel_len);
    const size_t early_abort_len =
        (raw_payload_len * HBPROBE_LA_COMP_RLE_EARLY_ABORT_PCT + 99U) / 100U;
    uint8_t *dst = block->data;
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;
    uint32_t flags = 0;
    bool any_rejected = false;

    if (raw_len < 8U || (raw_len & 7U) != 0U) {
        return false;
    }

    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if ((s_channel_mask & (1UL << ch)) == 0U) {
            continue;
        }
        if (off + HBPROBE_LA_CHANNEL_HEADER_SIZE >= HBPROBE_LA_COMP_BLOCK_SIZE) {
            return false;
        }

        const size_t channel_header_off = off;
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;

        size_t rle_len = 0;
        uint8_t initial_level = 0;
        uint32_t run_count = 0;
        bool use_rle = hbprobe_la_encode_rle_channel(raw, sample_count, ch, dst + off,
                                                     HBPROBE_LA_COMP_BLOCK_SIZE - off,
                                                     &rle_len, &initial_level, &run_count);
        if (use_rle && rle_len < raw_channel_len) {
            s_counters.rle_useful_count++;
            hbprobe_la_write_channel_header(dst + channel_header_off, (uint8_t)ch,
                                            HBPROBE_LA_ENCODING_RLE, initial_level,
                                            (uint32_t)rle_len, run_count);
            off += rle_len;
        } else {
            s_counters.rle_raw_fallback_count++;
            any_rejected = true;
            size_t encoded_len = 0;
            if (!hbprobe_la_pack_raw_channel_fast(raw, group_count, ch, dst + off,
                                                  HBPROBE_LA_COMP_BLOCK_SIZE - off,
                                                  &encoded_len, &initial_level)) {
                return false;
            }
            hbprobe_la_write_channel_header(dst + channel_header_off, (uint8_t)ch,
                                            HBPROBE_LA_ENCODING_RAW, initial_level,
                                            (uint32_t)encoded_len, 0);
            off += encoded_len;
            flags |= 1U;
        }

        if (early_abort_len > 0U &&
            off - HBPROBE_LA_FRAME_HEADER_SIZE >= early_abort_len) {
            if (rejected != NULL) {
                *rejected = true;
            }
            if (early_abort != NULL) {
                *early_abort = true;
            }
            return hbprobe_la_encode_raw_block_fast(raw, raw_len, block);
        }
    }

    hbprobe_la_write_frame_header(dst, block->sequence, sample_count,
                                  (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE),
                                  (uint32_t)raw_len, flags);
    block->len = off;
    if (rejected != NULL) {
        *rejected = any_rejected;
    }
    if (early_abort != NULL) {
        *early_abort = false;
    }
    return true;
}

static bool hbprobe_la_encode_word_rle_mixed_block(const uint8_t *raw, size_t raw_len,
                                                   hbprobe_la_comp_block_t *block,
                                                   bool *rejected,
                                                   bool *early_abort)
{
    const uint32_t group_count = (uint32_t)(raw_len / 8U);
    const uint32_t sample_count = group_count * 4U;
    const uint32_t word_count = group_count / 16U;
    const size_t raw_channel_len = (group_count + 1U) / 2U;
    const size_t rle_slot_len = (size_t)word_count * HBPROBE_LA_WORD_RLE_MAX_ENTRY_BYTES;
    const size_t rle_slot_capacity = rle_slot_len > raw_channel_len ? rle_slot_len : raw_channel_len;
    uint8_t *dst = block->data;
    uint8_t *raw_payload_by_channel[HBPROBE_LA_CHANNEL_COUNT] = { 0 };
    hbprobe_la_word_rle_channel_record_t records[HBPROBE_LA_CHANNEL_COUNT] = { 0 };
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;
    uint32_t rle_mask = 0;
    uint32_t raw_mask = 0;
    uint32_t fallback_count = 0;
    uint32_t flags = 0;

    if (rejected != NULL) {
        *rejected = false;
    }
    if (early_abort != NULL) {
        *early_abort = false;
    }
    if (raw_len < 128U || (raw_len & 127U) != 0U || group_count == 0U) {
        if (rejected != NULL) {
            *rejected = true;
        }
        if (early_abort != NULL) {
            *early_abort = true;
        }
        return hbprobe_la_encode_raw_block_fast(raw, raw_len, block);
    }

    rle_mask = hbprobe_la_word_rle_estimate_16x4_u64_mask(raw, group_count,
                                                          HBPROBE_LA_CHANNEL_COUNT);
    rle_mask &= s_channel_mask & HBPROBE_LA_DEFAULT_CHANNEL_MASK;
    if (rle_mask == 0U) {
        if (rejected != NULL) {
            *rejected = true;
        }
        if (early_abort != NULL) {
            *early_abort = true;
        }
        return hbprobe_la_encode_raw_block_fast(raw, raw_len, block);
    }
    raw_mask = (s_channel_mask & HBPROBE_LA_DEFAULT_CHANNEL_MASK) & ~rle_mask;

    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if ((s_channel_mask & (1UL << ch)) == 0U) {
            continue;
        }
        const bool use_word_rle = (rle_mask & (1UL << ch)) != 0U;
        const size_t payload_capacity = use_word_rle ? rle_slot_capacity : raw_channel_len;
        if (off + HBPROBE_LA_CHANNEL_HEADER_SIZE + payload_capacity > HBPROBE_LA_COMP_BLOCK_SIZE) {
            return false;
        }
        hbprobe_la_word_rle_channel_record_t *rec = &records[ch];
        rec->channel = ch;
        rec->header_off = (uint32_t)off;
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;
        rec->payload_off = (uint32_t)off;
        rec->payload_capacity = (uint32_t)payload_capacity;
        off += payload_capacity;
        if (!use_word_rle) {
            const uint32_t pair = ch >> 1;
            const uint32_t shift = (ch & 1U) << 2U;
            rec->encoding = HBPROBE_LA_ENCODING_RAW;
            rec->initial_level = group_count ?
                (uint8_t)((raw[pair] >> shift) & 1U) : 0U;
            rec->encoded_len = (uint32_t)raw_channel_len;
            rec->run_count = 0;
            rec->ok = true;
            raw_payload_by_channel[ch] = dst + rec->payload_off;
        }
    }

    bool raw_pack_ok = true;
    const bool have_raw_channels = raw_mask != 0U;
    const bool use_workers = hbprobe_la_word_rle_ensure_prod_workers();
    if (use_workers) {
        TaskHandle_t owner = xTaskGetCurrentTaskHandle();
        s_word_rle_prod_ctx0 = (hbprobe_la_word_rle_prod_ctx_t) {
            .raw = raw,
            .group_count = group_count,
            .pair_begin = 0U,
            .pair_end = 4U,
            .channel_mask = rle_mask,
            .records = records,
            .dst = dst,
            .owner = owner,
            .result = ESP_OK,
        };
        s_word_rle_prod_ctx1 = (hbprobe_la_word_rle_prod_ctx_t) {
            .raw = raw,
            .group_count = group_count,
            .pair_begin = 4U,
            .pair_end = 8U,
            .channel_mask = rle_mask,
            .records = records,
            .dst = dst,
            .owner = owner,
            .result = ESP_OK,
        };
        (void)ulTaskNotifyTake(pdTRUE, 0);
        s_word_rle_prod_busy = true;
        xTaskNotifyGive(s_word_rle_prod_worker0);
        xTaskNotifyGive(s_word_rle_prod_worker1);
        if (have_raw_channels) {
            raw_pack_ok = hbprobe_la_pack_raw_channels_direct(raw, group_count,
                                                              raw_payload_by_channel,
                                                              raw_channel_len);
        }
        uint32_t done = 0;
        while (done < 2U) {
            uint32_t count = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            done += count;
        }
        s_word_rle_prod_busy = false;
        if (s_word_rle_prod_ctx0.result != ESP_OK || s_word_rle_prod_ctx1.result != ESP_OK) {
            return false;
        }
    } else {
        hbprobe_la_word_rle_prod_ctx_t ctx = {
            .raw = raw,
            .group_count = group_count,
            .pair_begin = 0U,
            .pair_end = HBPROBE_LA_CHANNEL_COUNT / 2U,
            .channel_mask = rle_mask,
            .records = records,
            .dst = dst,
            .owner = xTaskGetCurrentTaskHandle(),
            .result = ESP_OK,
        };
        esp_err_t ret = hbprobe_la_word_rle_prod_encode_range(&ctx);
        if (ret != ESP_OK) {
            return false;
        }
        if (have_raw_channels) {
            raw_pack_ok = hbprobe_la_pack_raw_channels_direct(raw, group_count,
                                                              raw_payload_by_channel,
                                                              raw_channel_len);
        }
    }
    if (!raw_pack_ok) {
        return false;
    }

    size_t compact_off = HBPROBE_LA_FRAME_HEADER_SIZE;
    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if ((s_channel_mask & (1UL << ch)) == 0U) {
            continue;
        }
        hbprobe_la_word_rle_channel_record_t *rec = &records[ch];
        if (!rec->ok || rec->encoded_len == 0U) {
            return false;
        }
        uint8_t aux = 0;
        if (rec->encoding == HBPROBE_LA_ENCODING_WORD_RLE) {
            aux = HBPROBE_LA_WORD_RLE_UNIT_BYTES;
            s_counters.rle_useful_count++;
            flags |= 2U;
        } else {
            s_counters.rle_raw_fallback_count++;
            flags |= 1U;
            raw_mask |= (1UL << ch);
            rle_mask &= ~(1UL << ch);
            if (rec->fallback_raw) {
                fallback_count++;
            }
        }

        hbprobe_la_write_channel_header_ex(dst + rec->header_off, (uint8_t)ch,
                                           (uint8_t)rec->encoding,
                                           (uint8_t)rec->initial_level, aux,
                                           rec->encoded_len, rec->run_count);
        const size_t record_len = HBPROBE_LA_CHANNEL_HEADER_SIZE + rec->encoded_len;
        if (compact_off != rec->header_off) {
            memmove(dst + compact_off, dst + rec->header_off, record_len);
        }
        compact_off += record_len;
    }

    hbprobe_la_write_frame_header(dst, block->sequence, sample_count,
                                  (uint32_t)(compact_off - HBPROBE_LA_FRAME_HEADER_SIZE),
                                  (uint32_t)raw_len, flags);
    block->len = compact_off;
    if (rejected != NULL) {
        *rejected = raw_mask != 0U;
    }
    if (early_abort != NULL) {
        *early_abort = false;
    }
    s_counters.word_rle_frame_count++;
    s_counters.word_rle_last_rle_mask = rle_mask;
    s_counters.word_rle_last_raw_mask = raw_mask;
    s_counters.word_rle_fallback_count += fallback_count;
    s_counters.word_rle_slot_bytes = (uint32_t)rle_slot_capacity;
    return true;
}

static bool hbprobe_la_encode_rle_block(const uint8_t *raw, size_t raw_len,
                                        hbprobe_la_comp_block_t *block,
                                        bool *rejected, bool *early_abort)
{
    if (hbprobe_la_encode_word_rle_mixed_block(raw, raw_len, block,
                                               rejected, early_abort)) {
        return true;
    }
    return hbprobe_la_encode_rle_block_bitwise(raw, raw_len, block,
                                              rejected, early_abort);
}

static void hbprobe_la_raw_set_sample(uint8_t *raw, uint32_t sample, uint16_t value)
{
    const uint32_t group = sample >> 2;
    const uint32_t bit_in_group = sample & 3U;
    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if ((value & (1U << ch)) == 0U) {
            continue;
        }
        const uint32_t pair = ch >> 1;
        const uint32_t shift = ((ch & 1U) << 2) + bit_in_group;
        raw[group * 8U + pair] |= (uint8_t)(1U << shift);
    }
}

static void hbprobe_la_fill_raw_pattern(uint8_t *raw, size_t raw_len, uint32_t pattern)
{
    memset(raw, 0, raw_len);
    const uint32_t sample_count = (uint32_t)(raw_len / 8U) * 4U;

    switch (pattern) {
    case 1:
        memset(raw, 0xFF, raw_len);
        break;
    case 2:
        for (uint32_t sample = 0; sample < sample_count; sample++) {
            const uint16_t value = (sample & 1U) ? 0x000AU : 0x0005U;
            hbprobe_la_raw_set_sample(raw, sample, value);
        }
        break;
    case 3: {
        uint32_t state = 0x13579BDFU;
        for (uint32_t sample = 0; sample < sample_count; sample++) {
            state = state * 1664525U + 1013904223U;
            hbprobe_la_raw_set_sample(raw, sample, (uint16_t)(state >> 16));
        }
        break;
    }
    case 4:
        for (uint32_t sample = 0; sample < sample_count; sample++) {
            hbprobe_la_raw_set_sample(raw, sample,
                                      (uint16_t)(1U << (sample % HBPROBE_LA_CHANNEL_COUNT)));
        }
        break;
    case 0:
    default:
        break;
    }
}

static esp_err_t hbprobe_la_raw_pack_selftest(void)
{
    enum {
        selftest_raw_len = HBPROBE_LA_RAW_PACK_SELFTEST_RAW_LEN,
        selftest_group_count = HBPROBE_LA_RAW_PACK_SELFTEST_RAW_LEN / 8U,
        selftest_channel_len = (selftest_group_count + 1U) / 2U,
    };
    uint8_t raw[selftest_raw_len];
    uint8_t ref[selftest_channel_len];
    uint8_t direct_payloads[HBPROBE_LA_CHANNEL_COUNT][selftest_channel_len];
    uint8_t lut_payloads[HBPROBE_LA_CHANNEL_COUNT][selftest_channel_len];
    uint8_t *payload_by_channel[HBPROBE_LA_CHANNEL_COUNT];

    for (uint32_t pattern = 0; pattern <= 4U; pattern++) {
        hbprobe_la_fill_raw_pattern(raw, sizeof(raw), pattern);
        memset(direct_payloads, 0, sizeof(direct_payloads));
        memset(lut_payloads, 0, sizeof(lut_payloads));
        for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
            payload_by_channel[ch] = direct_payloads[ch];
        }
        if (!hbprobe_la_pack_raw_channels_direct(raw, selftest_group_count,
                                                 payload_by_channel, selftest_channel_len)) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
            payload_by_channel[ch] = lut_payloads[ch];
        }
        if (!hbprobe_la_pack_raw_channels_lut(raw, selftest_group_count,
                                              payload_by_channel, selftest_channel_len)) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
            size_t ref_len = 0;
            uint8_t initial_level = 0;
            if (!hbprobe_la_pack_raw_channel_fast(raw, selftest_group_count, ch, ref,
                                                  sizeof(ref), &ref_len, &initial_level) ||
                ref_len != selftest_channel_len ||
                memcmp(ref, direct_payloads[ch], selftest_channel_len) != 0 ||
                memcmp(ref, lut_payloads[ch], selftest_channel_len) != 0) {
                return ESP_ERR_INVALID_RESPONSE;
            }
        }
    }

    return ESP_OK;
}

static void hbprobe_la_free_raw_pair_lut(void)
{
    if (s_raw_pair_lut != NULL) {
        heap_caps_free(s_raw_pair_lut);
        s_raw_pair_lut = NULL;
    }
    s_raw_pair_lut_ready = false;
}

static esp_err_t hbprobe_la_init_raw_pair_lut(void)
{
    if (s_raw_pair_lut_ready) {
        return s_raw_pack_selftest_result;
    }

    if (s_raw_pair_lut == NULL) {
        s_raw_pair_lut = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                 HBPROBE_LA_RAW_PAIR_LUT_BYTES,
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_raw_pair_lut == NULL) {
            s_raw_pair_lut = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     HBPROBE_LA_RAW_PAIR_LUT_BYTES,
                                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
        ESP_RETURN_ON_FALSE(s_raw_pair_lut != NULL, ESP_ERR_NO_MEM, TAG,
                            "no raw pair LUT memory");
    }

    for (uint32_t key = 0; key < HBPROBE_LA_RAW_PAIR_LUT_ENTRIES; key++) {
        s_raw_pair_lut[key] = hbprobe_la_raw_pair_lut_value((uint8_t)key,
                                                            (uint8_t)(key >> 8));
    }
    s_raw_pair_lut_ready = true;
    s_raw_pack_selftest_result = hbprobe_la_raw_pack_selftest();
    if (s_raw_pack_selftest_result != ESP_OK) {
        s_raw_pair_lut_ready = false;
        ESP_LOGE(TAG, "raw LUT pack self-test failed: %s",
                 esp_err_to_name(s_raw_pack_selftest_result));
        return s_raw_pack_selftest_result;
    }

    ESP_LOGI(TAG, "raw pair LUT ready: addr=%p bytes=%u selftest=OK",
             s_raw_pair_lut, HBPROBE_LA_RAW_PAIR_LUT_BYTES);
    return ESP_OK;
}

static esp_err_t hbprobe_la_run_pack_bench(uint32_t pattern, uint32_t iterations,
                                           hbprobe_la_pack_bench_info_t *info)
{
    if (iterations == 0U) {
        iterations = HBPROBE_LA_PACK_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_PACK_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_PACK_BENCH_MAX_ITERATIONS;
    }

    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_PACK_BENCH_MAGIC;
    info->version = 1;
    info->pattern = pattern;
    info->iterations = iterations;
    info->raw_len = HBPROBE_LA_RAW_BLOCK_SIZE;
    info->lut_memory_bytes = HBPROBE_LA_RAW_PAIR_LUT_BYTES;

    esp_err_t ret = hbprobe_la_init_raw_pair_lut();
    info->lut_ready = s_raw_pair_lut_ready ? 1U : 0U;
    if (ret != ESP_OK) {
        info->last_error = (uint32_t)ret;
        return ret;
    }
    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t *raw = heap_caps_malloc(HBPROBE_LA_RAW_BLOCK_SIZE,
                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *ref_data = heap_caps_malloc(HBPROBE_LA_COMP_BLOCK_SIZE,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *direct_data = heap_caps_malloc(HBPROBE_LA_COMP_BLOCK_SIZE,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *lut_data = heap_caps_malloc(HBPROBE_LA_COMP_BLOCK_SIZE,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ref_data == NULL) {
        ref_data = heap_caps_malloc(HBPROBE_LA_COMP_BLOCK_SIZE,
                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (lut_data == NULL) {
        lut_data = heap_caps_malloc(HBPROBE_LA_COMP_BLOCK_SIZE,
                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (direct_data == NULL) {
        direct_data = heap_caps_malloc(HBPROBE_LA_COMP_BLOCK_SIZE,
                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (raw == NULL || ref_data == NULL || direct_data == NULL || lut_data == NULL) {
        heap_caps_free(raw);
        heap_caps_free(ref_data);
        heap_caps_free(direct_data);
        heap_caps_free(lut_data);
        if (s_raw_pack_selected_impl != HBPROBE_LA_RAW_PACK_IMPL_LUT) {
            hbprobe_la_free_raw_pair_lut();
        }
        info->last_error = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }

    hbprobe_la_fill_raw_pattern(raw, HBPROBE_LA_RAW_BLOCK_SIZE, pattern);
    hbprobe_la_comp_block_t ref_block = { .data = ref_data, .sequence = 1 };
    hbprobe_la_comp_block_t direct_block = { .data = direct_data, .sequence = 1 };
    hbprobe_la_comp_block_t lut_block = { .data = lut_data, .sequence = 1 };

    bool ok_ref = hbprobe_la_encode_raw_block_reference(raw, HBPROBE_LA_RAW_BLOCK_SIZE,
                                                        &ref_block);
    bool ok_direct = hbprobe_la_encode_raw_block_direct(raw, HBPROBE_LA_RAW_BLOCK_SIZE,
                                                        &direct_block);
    bool ok_lut = hbprobe_la_encode_raw_block_lut(raw, HBPROBE_LA_RAW_BLOCK_SIZE,
                                                  &lut_block);
    info->ref_len = (uint32_t)ref_block.len;
    info->direct_len = (uint32_t)direct_block.len;
    info->lut_len = (uint32_t)lut_block.len;
    info->direct_match = (ok_ref && ok_direct && ref_block.len == direct_block.len &&
                          memcmp(ref_block.data, direct_block.data, ref_block.len) == 0) ? 1U : 0U;
    info->lut_match = (ok_ref && ok_lut && ref_block.len == lut_block.len &&
                       memcmp(ref_block.data, lut_block.data, ref_block.len) == 0) ? 1U : 0U;
    if (info->direct_match == 0U || info->lut_match == 0U) {
        heap_caps_free(raw);
        heap_caps_free(ref_data);
        heap_caps_free(direct_data);
        heap_caps_free(lut_data);
        if (s_raw_pack_selected_impl != HBPROBE_LA_RAW_PACK_IMPL_LUT) {
            hbprobe_la_free_raw_pair_lut();
        }
        info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
        return ESP_ERR_INVALID_RESPONSE;
    }

    uint64_t ref_total_us = 0;
    uint64_t direct_total_us = 0;
    uint64_t lut_total_us = 0;
    uint32_t ref_max_us = 0;
    uint32_t direct_max_us = 0;
    uint32_t lut_max_us = 0;
    for (uint32_t i = 0; i < iterations; i++) {
        ref_block.sequence = i;
        int64_t start = esp_timer_get_time();
        ok_ref = hbprobe_la_encode_raw_block_reference(raw, HBPROBE_LA_RAW_BLOCK_SIZE,
                                                       &ref_block);
        uint32_t elapsed = (uint32_t)(esp_timer_get_time() - start);
        if (!ok_ref) {
            info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
            break;
        }
        ref_total_us += elapsed;
        if (elapsed > ref_max_us) {
            ref_max_us = elapsed;
        }
    }
    for (uint32_t i = 0; i < iterations && info->last_error == 0U; i++) {
        direct_block.sequence = i;
        int64_t start = esp_timer_get_time();
        ok_direct = hbprobe_la_encode_raw_block_direct(raw, HBPROBE_LA_RAW_BLOCK_SIZE,
                                                       &direct_block);
        uint32_t elapsed = (uint32_t)(esp_timer_get_time() - start);
        if (!ok_direct) {
            info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
            break;
        }
        direct_total_us += elapsed;
        if (elapsed > direct_max_us) {
            direct_max_us = elapsed;
        }
    }
    for (uint32_t i = 0; i < iterations && info->last_error == 0U; i++) {
        lut_block.sequence = i;
        int64_t start = esp_timer_get_time();
        ok_lut = hbprobe_la_encode_raw_block_lut(raw, HBPROBE_LA_RAW_BLOCK_SIZE,
                                                 &lut_block);
        uint32_t elapsed = (uint32_t)(esp_timer_get_time() - start);
        if (!ok_lut) {
            info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
            break;
        }
        lut_total_us += elapsed;
        if (elapsed > lut_max_us) {
            lut_max_us = elapsed;
        }
    }

    info->ref_avg_us = (uint32_t)(ref_total_us / iterations);
    info->ref_max_us = ref_max_us;
    info->direct_avg_us = (uint32_t)(direct_total_us / iterations);
    info->direct_max_us = direct_max_us;
    info->lut_avg_us = (uint32_t)(lut_total_us / iterations);
    info->lut_max_us = lut_max_us;
    info->direct_speedup_x1000 = info->direct_avg_us ?
        (uint32_t)((uint64_t)info->ref_avg_us * 1000ULL / info->direct_avg_us) : 0U;
    info->speedup_x1000 = info->lut_avg_us ?
        (uint32_t)((uint64_t)info->ref_avg_us * 1000ULL / info->lut_avg_us) : 0U;
    info->selected_impl = s_raw_pack_selected_impl;

    heap_caps_free(raw);
    heap_caps_free(ref_data);
    heap_caps_free(direct_data);
    heap_caps_free(lut_data);
    if (s_raw_pack_selected_impl != HBPROBE_LA_RAW_PACK_IMPL_LUT) {
        hbprobe_la_free_raw_pair_lut();
    }
    return info->last_error == 0U ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static uint32_t hbprobe_la_rle_bench_layout_channels(uint32_t layout)
{
    return layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S ? 8U : HBPROBE_LA_CHANNEL_COUNT;
}

static uint32_t hbprobe_la_rle_bench_samples_per_group(uint32_t layout)
{
    return layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S ? 8U : 4U;
}

static bool hbprobe_la_raw_mem_format_valid(uint32_t data_width, uint32_t layout);

static esp_err_t hbprobe_la_rle_bench_config(uint32_t selector, uint32_t value)
{
    switch (selector) {
    case 1:
        s_rle_bench_sample_rate_hz = value ? value : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
        return ESP_OK;
    case 2:
        s_rle_bench_spi_clock_hz = value ? value : HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_CLOCK_HZ;
        return ESP_OK;
    case 3:
        s_rle_bench_active_channels = value ? value : HBPROBE_LA_CHANNEL_COUNT;
        return ESP_OK;
    case 4:
        if (value == 0U) {
            value = HBPROBE_LA_RLE_BENCH_DEFAULT_ITERATIONS;
        }
        if (value > HBPROBE_LA_RLE_BENCH_MAX_ITERATIONS) {
            value = HBPROBE_LA_RLE_BENCH_MAX_ITERATIONS;
        }
        s_rle_bench_iterations = value;
        return ESP_OK;
    case 5:
        s_rle_bench_spi_burst_bytes = value ? value : HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_BURST_BYTES;
        return ESP_OK;
    case 6:
        s_rle_bench_spi_gap_bits = value;
        return ESP_OK;
    case 7:
        s_rle_bench_psram_bytes = value ? value : HBPROBE_LA_RLE_BENCH_DEFAULT_PSRAM_BYTES;
        return ESP_OK;
    case 8:
        if (value > HBPROBE_LA_RLE_BENCH_CODEC_ENTROPY_FAST) {
            return ESP_ERR_INVALID_ARG;
        }
        s_rle_bench_codec_impl = value;
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

static void hbprobe_la_rle_bench_set_sample(uint8_t *raw, uint32_t layout,
                                            uint32_t sample, uint16_t value)
{
    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
        const uint32_t group = sample >> 3;
        const uint32_t bit = sample & 7U;
        uint8_t *dst = raw + group * 8U;
        for (uint32_t ch = 0; ch < 8U; ch++) {
            if ((value & (1U << ch)) != 0U) {
                dst[ch] |= (uint8_t)(1U << bit);
            }
        }
        return;
    }

    hbprobe_la_raw_set_sample(raw, sample, value);
}

static uint8_t hbprobe_la_rle_bench_spi_data_bit(uint32_t lane, uint32_t bit_index,
                                                 bool miso)
{
    const uint32_t byte_index = bit_index >> 3;
    uint8_t value = (uint8_t)(0xA5U ^ (lane * 0x39U) ^ (byte_index * 0x5DU));
    if (miso) {
        value = (uint8_t)((value << 3) | (value >> 5));
        value ^= 0x6BU;
    }
    return (uint8_t)((value >> (7U - (bit_index & 7U))) & 1U);
}

static void hbprobe_la_rle_bench_fill_spi(uint8_t *raw, uint32_t raw_len,
                                          uint32_t layout, uint32_t sample_rate_hz,
                                          uint32_t spi_clock_hz,
                                          uint32_t active_channels,
                                          uint32_t burst_bytes,
                                          uint32_t gap_bits)
{
    memset(raw, 0, raw_len);
    const uint32_t samples_per_group = hbprobe_la_rle_bench_samples_per_group(layout);
    const uint32_t sample_count = (raw_len / 8U) * samples_per_group;
    const uint32_t max_channels = hbprobe_la_rle_bench_layout_channels(layout);
    if (active_channels > max_channels) {
        active_channels = max_channels;
    }

    uint32_t half_samples = 1U;
    if (spi_clock_hz > 0U) {
        half_samples = (sample_rate_hz + spi_clock_hz) / (2U * spi_clock_hz);
        if (half_samples == 0U) {
            half_samples = 1U;
        }
    }
    const uint32_t bit_samples = half_samples * 2U;
    const uint32_t burst_bits = burst_bytes ? burst_bytes * 8U : 8U;
    const uint32_t active_samples = burst_bits * bit_samples;
    const uint32_t gap_samples = gap_bits * bit_samples;
    const uint32_t frame_samples = active_samples + gap_samples;
    const uint32_t lane_count = (active_channels + 3U) / 4U;

    for (uint32_t sample = 0; sample < sample_count; sample++) {
        const uint32_t pos = frame_samples ? sample % frame_samples : sample;
        const bool active = pos < active_samples;
        const uint32_t bit_index = active ? pos / bit_samples : 0U;
        const uint32_t bit_pos = active ? pos % bit_samples : 0U;
        uint16_t value = 0;

        for (uint32_t lane = 0; lane < lane_count; lane++) {
            const uint32_t base = lane * 4U;
            if (base >= active_channels) {
                break;
            }
            const bool sck = active && bit_pos >= half_samples;
            const bool cs = !active;
            const bool mosi = active && hbprobe_la_rle_bench_spi_data_bit(lane, bit_index, false);
            const bool miso = active && hbprobe_la_rle_bench_spi_data_bit(lane, bit_index, true);
            if (base + 0U < active_channels && cs) {
                value |= (uint16_t)(1U << (base + 0U));
            }
            if (base + 1U < active_channels && sck) {
                value |= (uint16_t)(1U << (base + 1U));
            }
            if (base + 2U < active_channels && mosi) {
                value |= (uint16_t)(1U << (base + 2U));
            }
            if (base + 3U < active_channels && miso) {
                value |= (uint16_t)(1U << (base + 3U));
            }
        }
        hbprobe_la_rle_bench_set_sample(raw, layout, sample, value);
    }
}

static void hbprobe_la_word_rle_fill_spi_sample16(uint8_t *raw, uint32_t raw_len,
                                                  uint32_t sample_rate_hz,
                                                  uint32_t spi_clock_hz,
                                                  uint32_t active_channels,
                                                  uint32_t burst_bytes,
                                                  uint32_t gap_bits)
{
    memset(raw, 0, raw_len);
    const uint32_t sample_count = raw_len / 2U;
    if (active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }

    uint32_t half_samples = 1U;
    if (spi_clock_hz > 0U) {
        half_samples = (sample_rate_hz + spi_clock_hz) / (2U * spi_clock_hz);
        if (half_samples == 0U) {
            half_samples = 1U;
        }
    }
    const uint32_t bit_samples = half_samples * 2U;
    const uint32_t burst_bits = burst_bytes ? burst_bytes * 8U : 8U;
    const uint32_t active_samples = burst_bits * bit_samples;
    const uint32_t gap_samples = gap_bits * bit_samples;
    const uint32_t frame_samples = active_samples + gap_samples;
    const uint32_t lane_count = (active_channels + 3U) / 4U;

    for (uint32_t sample = 0; sample < sample_count; sample++) {
        const uint32_t pos = frame_samples ? sample % frame_samples : sample;
        const bool active = pos < active_samples;
        const uint32_t bit_index = active ? pos / bit_samples : 0U;
        const uint32_t bit_pos = active ? pos % bit_samples : 0U;
        uint16_t value = 0;

        for (uint32_t lane = 0; lane < lane_count; lane++) {
            const uint32_t base = lane * 4U;
            if (base >= active_channels) {
                break;
            }
            const bool sck = active && bit_pos >= half_samples;
            const bool cs = !active;
            const bool mosi = active && hbprobe_la_rle_bench_spi_data_bit(lane, bit_index, false);
            const bool miso = active && hbprobe_la_rle_bench_spi_data_bit(lane, bit_index, true);
            if (base + 0U < active_channels && cs) {
                value |= (uint16_t)(1U << (base + 0U));
            }
            if (base + 1U < active_channels && sck) {
                value |= (uint16_t)(1U << (base + 1U));
            }
            if (base + 2U < active_channels && mosi) {
                value |= (uint16_t)(1U << (base + 2U));
            }
            if (base + 3U < active_channels && miso) {
                value |= (uint16_t)(1U << (base + 3U));
            }
        }

        raw[sample * 2U] = (uint8_t)value;
        raw[sample * 2U + 1U] = (uint8_t)(value >> 8);
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_deinterleave_sample16_lane(
    const uint8_t *raw16, uint8_t *lane, uint32_t sample_count, uint32_t byte_index)
{
    for (uint32_t sample = 0; sample < sample_count; sample++) {
        lane[sample] = raw16[sample * 2U + byte_index];
    }
}

static bool hbprobe_la_word_rle_validate_8x8_loopback(const uint8_t *lane,
                                                      const uint8_t *out,
                                                      uint32_t sample_count,
                                                      uint32_t *mismatch_index,
                                                      uint8_t *expected_out,
                                                      uint8_t *actual_out)
{
    if ((sample_count & 7U) != 0U) {
        return false;
    }

    const uint32_t group_count = sample_count / 8U;
    for (uint32_t group = 0; group < group_count; group++) {
        const uint8_t *src = lane + group * 8U;
        const uint8_t *dst = out + group * 8U;
        for (uint32_t ch = 0; ch < 8U; ch++) {
            uint8_t expected = 0;
            for (uint32_t bit = 0; bit < 8U; bit++) {
                expected |= (uint8_t)(((src[bit] >> ch) & 1U) << bit);
            }
            if (dst[ch] != expected) {
                if (mismatch_index != NULL) {
                    *mismatch_index = group * 8U + ch;
                }
                if (expected_out != NULL) {
                    *expected_out = expected;
                }
                if (actual_out != NULL) {
                    *actual_out = dst[ch];
                }
                return false;
            }
        }
    }
    return true;
}

static uint8_t hbprobe_la_rle_bench_bit_at(const uint8_t *raw, uint32_t layout,
                                           uint32_t sample, uint32_t channel)
{
    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
        return (uint8_t)((raw[(sample >> 3) * 8U + channel] >> (sample & 7U)) & 1U);
    }
    return hbprobe_la_channel_bit_at(raw, sample, channel);
}

typedef struct {
    uint8_t first;
    uint8_t last;
    uint8_t transitions;
    uint8_t all_same;
} hbprobe_la_rle_unit_lut_t;

static hbprobe_la_rle_unit_lut_t s_rle_unit_lut4[2][16];
static hbprobe_la_rle_unit_lut_t s_rle_unit_lut8[2][256];
static bool s_rle_unit_lut_ready;

static hbprobe_la_rle_unit_lut_t hbprobe_la_rle_bench_make_unit_lut(uint32_t value,
                                                                    uint32_t bits,
                                                                    uint32_t prev)
{
    hbprobe_la_rle_unit_lut_t out = { 0 };
    out.first = (uint8_t)(value & 1U);
    out.last = (uint8_t)((value >> (bits - 1U)) & 1U);
    uint32_t current = prev & 1U;
    for (uint32_t i = 0; i < bits; i++) {
        const uint32_t bit = (value >> i) & 1U;
        if (bit != current) {
            out.transitions++;
        }
        current = bit;
    }
    out.all_same = (uint8_t)(out.first == out.last && out.transitions == (out.first != (prev & 1U) ? 1U : 0U));
    return out;
}

static void hbprobe_la_rle_bench_init_unit_lut(void)
{
    if (s_rle_unit_lut_ready) {
        return;
    }
    for (uint32_t prev = 0; prev < 2U; prev++) {
        for (uint32_t value = 0; value < 16U; value++) {
            s_rle_unit_lut4[prev][value] =
                hbprobe_la_rle_bench_make_unit_lut(value, 4U, prev);
        }
        for (uint32_t value = 0; value < 256U; value++) {
            s_rle_unit_lut8[prev][value] =
                hbprobe_la_rle_bench_make_unit_lut(value, 8U, prev);
        }
    }
    s_rle_unit_lut_ready = true;
}

static uint32_t hbprobe_la_rle_bench_bits_per_unit(uint32_t layout)
{
    return layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S ? 8U : 4U;
}

static uint8_t hbprobe_la_rle_bench_channel_unit(const uint8_t *raw, uint32_t layout,
                                                 uint32_t unit, uint32_t channel)
{
    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
        return raw[unit * 8U + channel];
    }

    const uint32_t pair = channel >> 1;
    const uint32_t shift = (channel & 1U) << 2;
    return (uint8_t)((raw[unit * 8U + pair] >> shift) & 0x0FU);
}

static const hbprobe_la_rle_unit_lut_t *hbprobe_la_rle_bench_unit_lut(uint32_t layout,
                                                                      uint32_t prev,
                                                                      uint32_t value)
{
    return layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S ?
        &s_rle_unit_lut8[prev & 1U][value & 0xFFU] :
        &s_rle_unit_lut4[prev & 1U][value & 0x0FU];
}

static bool hbprobe_la_rle_bench_entropy_force_raw(const uint8_t *raw, uint32_t layout,
                                                   uint32_t sample_count,
                                                   uint32_t channel,
                                                   size_t raw_channel_len,
                                                   hbprobe_la_rle_bench_info_t *info)
{
    hbprobe_la_rle_bench_init_unit_lut();
    const uint32_t bits_per_unit = hbprobe_la_rle_bench_bits_per_unit(layout);
    const uint32_t unit_count = sample_count / bits_per_unit;
    if (unit_count == 0U) {
        return false;
    }

    uint32_t limit = unit_count;
    if (limit > HBPROBE_LA_RLE_BENCH_ENTROPY_SAMPLE_UNITS) {
        limit = HBPROBE_LA_RLE_BENCH_ENTROPY_SAMPLE_UNITS;
    }
    if (info->entropy_sample_units == 0U || info->entropy_sample_units > limit) {
        info->entropy_sample_units = limit;
    }

    uint32_t first_unit = hbprobe_la_rle_bench_channel_unit(raw, layout, 0, channel);
    uint32_t prev = first_unit & 1U;
    uint32_t transitions = 0;
    uint32_t mixed_units = 0;
    for (uint32_t unit = 0; unit < limit; unit++) {
        const uint32_t value = hbprobe_la_rle_bench_channel_unit(raw, layout, unit, channel);
        const hbprobe_la_rle_unit_lut_t *lut =
            hbprobe_la_rle_bench_unit_lut(layout, prev, value);
        transitions += lut->transitions;
        if (!lut->all_same) {
            mixed_units++;
        }
        prev = lut->last;
    }

    const uint32_t estimated_runs =
        1U + (uint32_t)(((uint64_t)transitions * unit_count + limit - 1U) / limit);
    if (info->entropy_estimated_runs_min == 0U ||
        estimated_runs < info->entropy_estimated_runs_min) {
        info->entropy_estimated_runs_min = estimated_runs;
    }
    if (estimated_runs > info->entropy_estimated_runs_max) {
        info->entropy_estimated_runs_max = estimated_runs;
    }

    const bool mixed_too_high = mixed_units * 4U > limit;
    const bool estimated_raw =
        (uint64_t)estimated_runs * HBPROBE_LA_RLE_BENCH_ENTROPY_RAW_RATIO_DEN >=
        (uint64_t)raw_channel_len * HBPROBE_LA_RLE_BENCH_ENTROPY_RAW_RATIO_NUM;
    return mixed_too_high || estimated_raw;
}

static uint32_t hbprobe_la_rle_bench_count_runs(const uint8_t *raw, uint32_t layout,
                                                uint32_t sample_count, uint32_t channel)
{
    if (sample_count == 0U) {
        return 0;
    }
    uint32_t runs = 1;
    uint8_t current = hbprobe_la_rle_bench_bit_at(raw, layout, 0, channel);
    for (uint32_t i = 1; i < sample_count; i++) {
        uint8_t bit = hbprobe_la_rle_bench_bit_at(raw, layout, i, channel);
        if (bit != current) {
            current = bit;
            runs++;
        }
    }
    return runs;
}

static bool hbprobe_la_rle_bench_pack_raw_channel(const uint8_t *raw, uint32_t layout,
                                                  uint32_t sample_count, uint32_t channel,
                                                  uint8_t *dst, size_t capacity,
                                                  size_t *encoded_len,
                                                  uint8_t *initial_level)
{
    const size_t raw_channel_len = (sample_count + 7U) / 8U;
    if (raw_channel_len > capacity) {
        return false;
    }
    *initial_level = sample_count ?
        hbprobe_la_rle_bench_bit_at(raw, layout, 0, channel) : 0U;

    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S && (sample_count & 3U) == 0U) {
        return hbprobe_la_pack_raw_channel_fast(raw, sample_count / 4U, channel, dst,
                                                capacity, encoded_len, initial_level);
    }

    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S && (sample_count & 7U) == 0U) {
        const uint32_t group_count = sample_count / 8U;
        for (uint32_t group = 0; group < group_count; group++) {
            dst[group] = raw[group * 8U + channel];
        }
        *encoded_len = raw_channel_len;
        return true;
    }

    memset(dst, 0, raw_channel_len);
    for (uint32_t sample = 0; sample < sample_count; sample++) {
        if (hbprobe_la_rle_bench_bit_at(raw, layout, sample, channel) != 0U) {
            dst[sample >> 3] |= (uint8_t)(1U << (sample & 7U));
        }
    }
    *encoded_len = raw_channel_len;
    return true;
}

static bool hbprobe_la_rle_bench_encode_channel(const uint8_t *raw, uint32_t layout,
                                                uint32_t sample_count, uint32_t channel,
                                                uint8_t *dst, size_t capacity,
                                                size_t raw_channel_len,
                                                size_t *encoded_len,
                                                uint8_t *initial_level,
                                                uint32_t *run_count,
                                                bool *aborted)
{
    *encoded_len = 0;
    *initial_level = 0;
    *run_count = 0;
    *aborted = false;
    if (sample_count == 0U) {
        return true;
    }

    size_t offset = 0;
    uint8_t level = hbprobe_la_rle_bench_bit_at(raw, layout, 0, channel);
    uint8_t current = level;
    uint32_t run = 1;
    uint32_t runs = 0;

    for (uint32_t i = 1; i < sample_count; i++) {
        uint8_t bit = hbprobe_la_rle_bench_bit_at(raw, layout, i, channel);
        if (bit == current && run < UINT32_MAX) {
            run++;
            continue;
        }
        if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
            return false;
        }
        runs++;
        if (offset >= raw_channel_len) {
            *aborted = true;
            *encoded_len = offset;
            *initial_level = level;
            *run_count = runs;
            return true;
        }
        current = bit;
        run = 1;
    }

    if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
        return false;
    }
    runs++;

    *encoded_len = offset;
    *initial_level = level;
    *run_count = runs;
    if (offset >= raw_channel_len) {
        *aborted = true;
    }
    return true;
}

static bool hbprobe_la_rle_bench_encode_channel_unit_lut(const uint8_t *raw, uint32_t layout,
                                                         uint32_t sample_count,
                                                         uint32_t channel,
                                                         uint8_t *dst, size_t capacity,
                                                         size_t raw_channel_len,
                                                         size_t *encoded_len,
                                                         uint8_t *initial_level,
                                                         uint32_t *run_count,
                                                         bool *aborted,
                                                         hbprobe_la_rle_bench_info_t *info)
{
    *encoded_len = 0;
    *initial_level = 0;
    *run_count = 0;
    *aborted = false;
    if (sample_count == 0U) {
        return true;
    }

    hbprobe_la_rle_bench_init_unit_lut();
    const uint32_t bits_per_unit = hbprobe_la_rle_bench_bits_per_unit(layout);
    const uint32_t unit_count = sample_count / bits_per_unit;
    if (unit_count * bits_per_unit != sample_count) {
        return hbprobe_la_rle_bench_encode_channel(raw, layout, sample_count, channel,
                                                   dst, capacity, raw_channel_len,
                                                   encoded_len, initial_level,
                                                   run_count, aborted);
    }

    size_t offset = 0;
    uint32_t current = hbprobe_la_rle_bench_channel_unit(raw, layout, 0, channel) & 1U;
    uint32_t run = 0;
    uint32_t runs = 0;
    *initial_level = (uint8_t)current;

    for (uint32_t unit = 0; unit < unit_count; unit++) {
        const uint32_t value = hbprobe_la_rle_bench_channel_unit(raw, layout, unit, channel);
        const hbprobe_la_rle_unit_lut_t *lut =
            hbprobe_la_rle_bench_unit_lut(layout, current, value);
        info->unit_rle_transition_count += lut->transitions;
        if (lut->all_same) {
            const uint32_t bit = lut->first;
            if (run == 0U) {
                current = bit;
                run = bits_per_unit;
            } else if (bit == current && run <= UINT32_MAX - bits_per_unit) {
                run += bits_per_unit;
            } else {
                if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
                    return false;
                }
                runs++;
                if (offset >= raw_channel_len) {
                    *aborted = true;
                    *encoded_len = offset;
                    *run_count = runs;
                    return true;
                }
                current = bit;
                run = bits_per_unit;
            }
            continue;
        }

        info->unit_rle_mixed_unit_count++;
        for (uint32_t bit_index = 0; bit_index < bits_per_unit; bit_index++) {
            const uint32_t bit = (value >> bit_index) & 1U;
            if (run == 0U) {
                current = bit;
                run = 1;
            } else if (bit == current && run < UINT32_MAX) {
                run++;
            } else {
                if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
                    return false;
                }
                runs++;
                if (offset >= raw_channel_len) {
                    *aborted = true;
                    *encoded_len = offset;
                    *run_count = runs;
                    return true;
                }
                current = bit;
                run = 1;
            }
        }
    }

    if (run != 0U) {
        if (!hbprobe_la_varint_put(dst, capacity, &offset, run)) {
            return false;
        }
        runs++;
    }

    *encoded_len = offset;
    *run_count = runs;
    if (offset >= raw_channel_len) {
        *aborted = true;
    }
    return true;
}

static void hbprobe_la_rle_bench_write_frame_header(uint8_t *dst, uint32_t sequence,
                                                    uint32_t sample_rate_hz,
                                                    uint32_t channel_mask,
                                                    uint32_t sample_count,
                                                    uint32_t payload_len,
                                                    uint32_t raw_len,
                                                    uint32_t flags)
{
    hbprobe_la_put_u32(dst + 0, HBPROBE_LA_FRAME_MAGIC);
    hbprobe_la_put_u16(dst + 4, HBPROBE_LA_VERSION);
    hbprobe_la_put_u16(dst + 6, HBPROBE_LA_FRAME_HEADER_SIZE);
    hbprobe_la_put_u32(dst + 8, sequence);
    hbprobe_la_put_u32(dst + 12, sample_rate_hz);
    hbprobe_la_put_u32(dst + 16, channel_mask);
    hbprobe_la_put_u32(dst + 20, sample_count);
    hbprobe_la_put_u32(dst + 24, payload_len);
    hbprobe_la_put_u32(dst + 28, flags);
    hbprobe_la_put_u32(dst + 32, raw_len);
    hbprobe_la_put_u32(dst + 36, 0);
    hbprobe_la_put_u64(dst + 40, 0);
}

static bool hbprobe_la_rle_bench_encode_block(const uint8_t *raw, uint32_t raw_len,
                                              uint32_t layout, uint32_t sample_rate_hz,
                                              uint32_t active_channels, uint32_t sequence,
                                              uint8_t *dst, size_t capacity,
                                              hbprobe_la_rle_bench_info_t *info)
{
    const uint32_t samples_per_group = hbprobe_la_rle_bench_samples_per_group(layout);
    const uint32_t sample_count = (raw_len / 8U) * samples_per_group;
    const size_t raw_channel_len = (sample_count + 7U) / 8U;
    const uint32_t max_channels = hbprobe_la_rle_bench_layout_channels(layout);
    uint32_t channel_mask = 0;
    uint32_t flags = 0;
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;

    if (active_channels > max_channels) {
        active_channels = max_channels;
    }
    if (capacity < HBPROBE_LA_FRAME_HEADER_SIZE) {
        return false;
    }

    for (uint32_t ch = 0; ch < active_channels; ch++) {
        channel_mask |= (1UL << ch);
        if (off + HBPROBE_LA_CHANNEL_HEADER_SIZE >= capacity) {
            return false;
        }
        const size_t channel_header_off = off;
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;

        size_t rle_len = 0;
        uint8_t initial_level = 0;
        uint32_t run_count = 0;
        bool aborted = false;
        bool force_raw = false;
        if (s_rle_bench_codec_impl == HBPROBE_LA_RLE_BENCH_CODEC_ENTROPY_FAST) {
            force_raw = hbprobe_la_rle_bench_entropy_force_raw(raw, layout, sample_count,
                                                               ch, raw_channel_len, info);
            if (force_raw) {
                info->entropy_raw_channel_count++;
                info->entropy_raw_channel_mask |= (1UL << ch);
            }
        }
        if (!force_raw) {
            if (s_rle_bench_codec_impl == HBPROBE_LA_RLE_BENCH_CODEC_ENTROPY_FAST) {
                info->unit_rle_channel_count++;
                info->unit_rle_channel_mask |= (1UL << ch);
                if (!hbprobe_la_rle_bench_encode_channel_unit_lut(raw, layout, sample_count,
                                                                  ch, dst + off,
                                                                  capacity - off,
                                                                  raw_channel_len, &rle_len,
                                                                  &initial_level,
                                                                  &run_count, &aborted,
                                                                  info)) {
                    return false;
                }
            } else if (!hbprobe_la_rle_bench_encode_channel(raw, layout, sample_count, ch,
                                                            dst + off, capacity - off,
                                                            raw_channel_len, &rle_len,
                                                            &initial_level, &run_count,
                                                            &aborted)) {
                return false;
            }
        }

        if (!force_raw && !aborted && rle_len < raw_channel_len) {
            hbprobe_la_write_channel_header(dst + channel_header_off, (uint8_t)ch,
                                            HBPROBE_LA_ENCODING_RLE, initial_level,
                                            (uint32_t)rle_len, run_count);
            off += rle_len;
            info->useful_channel_count++;
            info->useful_channel_mask |= (1UL << ch);
        } else {
            size_t encoded_len = 0;
            if (!hbprobe_la_rle_bench_pack_raw_channel(raw, layout, sample_count, ch,
                                                       dst + off, capacity - off,
                                                       &encoded_len,
                                                       &initial_level)) {
                return false;
            }
            hbprobe_la_write_channel_header(dst + channel_header_off, (uint8_t)ch,
                                            HBPROBE_LA_ENCODING_RAW, initial_level,
                                            (uint32_t)encoded_len, 0);
            off += encoded_len;
            flags |= 1U;
            info->raw_fallback_channel_count++;
            info->raw_fallback_channel_mask |= (1UL << ch);
        }
    }

    hbprobe_la_rle_bench_write_frame_header(dst, sequence, sample_rate_hz, channel_mask,
                                            sample_count,
                                            (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE),
                                            raw_len, flags);
    info->rle_frame_len = (uint32_t)off;
    info->rle_payload_len = (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE);
    return true;
}

static esp_err_t hbprobe_la_run_rle_bench(uint32_t layout, uint32_t scenario,
                                          hbprobe_la_rle_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_RLE_BENCH_MAGIC;
    info->version = 1;
    info->layout = layout;
    info->scenario = scenario;
    info->codec_impl = s_rle_bench_codec_impl;

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (layout != HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S &&
        layout != HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }
    if (scenario != HBPROBE_LA_RLE_BENCH_SCENARIO_SPI_DENSE) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t max_channels = hbprobe_la_rle_bench_layout_channels(layout);
    uint32_t active_channels = s_rle_bench_active_channels;
    if (active_channels == 0U || active_channels > max_channels) {
        active_channels = max_channels;
    }
    uint32_t iterations = s_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_RLE_BENCH_MAX_ITERATIONS;
    }

    const uint32_t raw_len = HBPROBE_LA_RAW_BLOCK_SIZE;
    const uint32_t samples_per_group = hbprobe_la_rle_bench_samples_per_group(layout);
    const uint32_t sample_count = (raw_len / 8U) * samples_per_group;
    const uint32_t channel_raw_len = (sample_count + 7U) / 8U;
    const uint32_t raw_frame_len =
        HBPROBE_LA_FRAME_HEADER_SIZE +
        active_channels * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_raw_len);
    const uint32_t psram_bytes = s_rle_bench_psram_bytes ?
        s_rle_bench_psram_bytes : HBPROBE_LA_RLE_BENCH_DEFAULT_PSRAM_BYTES;

    uint8_t *raw = heap_caps_malloc(raw_len, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *frame = heap_caps_malloc(HBPROBE_LA_RLE_BENCH_FRAME_BYTES,
                                      MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *psram = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE, psram_bytes,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    info->internal_alloc_bytes = raw_len + HBPROBE_LA_RLE_BENCH_FRAME_BYTES;
    info->psram_buffer_bytes = psram_bytes;
    info->psram_alloc_ok = psram != NULL ? 1U : 0U;
    if (raw == NULL || frame == NULL || psram == NULL) {
        heap_caps_free(raw);
        heap_caps_free(frame);
        heap_caps_free(psram);
        info->last_error = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }

    const int64_t gen_start = esp_timer_get_time();
    hbprobe_la_rle_bench_fill_spi(raw, raw_len, layout,
                                  s_rle_bench_sample_rate_hz,
                                  s_rle_bench_spi_clock_hz,
                                  active_channels,
                                  s_rle_bench_spi_burst_bytes,
                                  s_rle_bench_spi_gap_bits);
    info->generation_us = (uint32_t)(esp_timer_get_time() - gen_start);

    info->sample_rate_hz = s_rle_bench_sample_rate_hz;
    info->spi_clock_hz = s_rle_bench_spi_clock_hz;
    info->active_channels = active_channels;
    info->spi_lane_count = (active_channels + 3U) / 4U;
    info->spi_burst_bytes = s_rle_bench_spi_burst_bytes;
    info->spi_gap_bits = s_rle_bench_spi_gap_bits;
    info->iterations = iterations;
    info->raw_len = raw_len;
    info->group_bytes = 8U;
    info->samples_per_group = samples_per_group;
    info->sample_count = sample_count;
    info->channel_raw_len = channel_raw_len;
    info->raw_frame_len = raw_frame_len;
    info->raw_payload_len =
        active_channels * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_raw_len);
    info->bit_scrambler_input_bytes_per_sec =
        (uint32_t)(((uint64_t)s_rle_bench_sample_rate_hz * raw_len) / sample_count);
    info->active_raw_payload_bytes_per_sec =
        (uint32_t)(((uint64_t)s_rle_bench_sample_rate_hz * active_channels + 7ULL) / 8ULL);
    info->block_interval_us =
        (uint32_t)(((uint64_t)sample_count * 1000000ULL + s_rle_bench_sample_rate_hz - 1ULL) /
                   s_rle_bench_sample_rate_hz);
    info->block_rate_x1000 =
        (uint32_t)(((uint64_t)s_rle_bench_sample_rate_hz * 1000ULL) / sample_count);

    info->min_channel_runs = UINT32_MAX;
    for (uint32_t ch = 0; ch < active_channels; ch++) {
        const uint32_t runs = hbprobe_la_rle_bench_count_runs(raw, layout, sample_count, ch);
        info->total_run_count += runs;
        if (runs < info->min_channel_runs) {
            info->min_channel_runs = runs;
        }
        if (runs > info->max_channel_runs) {
            info->max_channel_runs = runs;
        }
        if (ch == 0U) {
            info->ch0_cs_runs = runs;
        } else if (ch == 1U) {
            info->ch1_sck_runs = runs;
        } else if (ch == 2U) {
            info->ch2_mosi_runs = runs;
        } else if (ch == 3U) {
            info->ch3_miso_runs = runs;
        }
    }
    if (info->min_channel_runs == UINT32_MAX) {
        info->min_channel_runs = 0;
    }

    hbprobe_la_rle_bench_info_t first_info = *info;
    if (!hbprobe_la_rle_bench_encode_block(raw, raw_len, layout,
                                           s_rle_bench_sample_rate_hz,
                                           active_channels, 0, frame,
                                           HBPROBE_LA_RLE_BENCH_FRAME_BYTES,
                                           &first_info)) {
        heap_caps_free(raw);
        heap_caps_free(frame);
        heap_caps_free(psram);
        info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
        return ESP_ERR_INVALID_RESPONSE;
    }
    info->rle_frame_len = first_info.rle_frame_len;
    info->rle_payload_len = first_info.rle_payload_len;
    info->useful_channel_count = first_info.useful_channel_count;
    info->raw_fallback_channel_count = first_info.raw_fallback_channel_count;
    info->useful_channel_mask = first_info.useful_channel_mask;
    info->raw_fallback_channel_mask = first_info.raw_fallback_channel_mask;
    info->entropy_sample_units = first_info.entropy_sample_units;
    info->entropy_raw_channel_count = first_info.entropy_raw_channel_count;
    info->entropy_raw_channel_mask = first_info.entropy_raw_channel_mask;
    info->unit_rle_channel_count = first_info.unit_rle_channel_count;
    info->unit_rle_channel_mask = first_info.unit_rle_channel_mask;
    info->unit_rle_mixed_unit_count = first_info.unit_rle_mixed_unit_count;
    info->unit_rle_transition_count = first_info.unit_rle_transition_count;
    info->entropy_estimated_runs_max = first_info.entropy_estimated_runs_max;
    info->entropy_estimated_runs_min = first_info.entropy_estimated_runs_min;
    info->compression_ratio_x1000 = info->rle_frame_len ?
        (uint32_t)(((uint64_t)info->raw_frame_len * 1000ULL) / info->rle_frame_len) : 0U;
    info->encoded_bytes_per_sec = info->rle_frame_len ?
        (uint32_t)(((uint64_t)info->rle_frame_len * s_rle_bench_sample_rate_hz) / sample_count) : 0U;

    uint64_t rle_total_us = 0;
    uint64_t psram_total_us = 0;
    uint64_t total_total_us = 0;
    uint32_t rle_max_us = 0;
    uint32_t psram_max_us = 0;
    uint32_t total_max_us = 0;
    uint32_t psram_off = 0;
    uint32_t wraps = 0;
    uint32_t bytes_written = 0;
    for (uint32_t i = 0; i < iterations; i++) {
        hbprobe_la_rle_bench_info_t iter_info = *info;
        const int64_t total_start = esp_timer_get_time();
        const int64_t rle_start = total_start;
        bool ok = hbprobe_la_rle_bench_encode_block(raw, raw_len, layout,
                                                    s_rle_bench_sample_rate_hz,
                                                    active_channels, i, frame,
                                                    HBPROBE_LA_RLE_BENCH_FRAME_BYTES,
                                                    &iter_info);
        const uint32_t rle_us = (uint32_t)(esp_timer_get_time() - rle_start);
        if (!ok) {
            info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
            break;
        }
        if (psram_off + iter_info.rle_frame_len > psram_bytes) {
            psram_off = 0;
            wraps++;
        }
        const int64_t write_start = esp_timer_get_time();
        memcpy(psram + psram_off, frame, iter_info.rle_frame_len);
        const uint32_t write_us = (uint32_t)(esp_timer_get_time() - write_start);
        psram_off += iter_info.rle_frame_len;
        bytes_written += iter_info.rle_frame_len;
        const uint32_t total_us = (uint32_t)(esp_timer_get_time() - total_start);

        rle_total_us += rle_us;
        psram_total_us += write_us;
        total_total_us += total_us;
        if (rle_us > rle_max_us) {
            rle_max_us = rle_us;
        }
        if (write_us > psram_max_us) {
            psram_max_us = write_us;
        }
        if (total_us > total_max_us) {
            total_max_us = total_us;
        }
    }

    if (iterations != 0U) {
        info->rle_avg_us = (uint32_t)(rle_total_us / iterations);
        info->psram_write_avg_us = (uint32_t)(psram_total_us / iterations);
        info->total_avg_us = (uint32_t)(total_total_us / iterations);
    }
    info->rle_max_us = rle_max_us;
    info->psram_write_max_us = psram_max_us;
    info->total_max_us = total_max_us;
    info->psram_bytes_written = bytes_written;
    info->psram_write_wraps = wraps;
    info->psram_checksum = hbprobe_la_checksum32(psram, psram_bytes < bytes_written ?
                                                 psram_bytes : bytes_written);
    info->realtime_margin_x1000 = info->total_avg_us ?
        (uint32_t)(((uint64_t)sample_count * 1000000000ULL) /
                   ((uint64_t)s_rle_bench_sample_rate_hz * info->total_avg_us)) : 0U;
    info->realtime_pass = info->realtime_margin_x1000 >= 1000U ? 1U : 0U;

    heap_caps_free(raw);
    heap_caps_free(frame);
    heap_caps_free(psram);
    return info->last_error == 0U ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t hbprobe_la_word_rle_bench_config(uint32_t selector, uint32_t value)
{
    switch (selector) {
    case 1:
        if (value != 8U && value != 16U && value != 32U && value != 64U) {
            return ESP_ERR_INVALID_ARG;
        }
        s_word_rle_bench_word_bits = value;
        return ESP_OK;
    case 2:
        if (value == 0U) {
            value = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
        }
        if (value > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
            value = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
        }
        s_word_rle_bench_iterations = value;
        return ESP_OK;
    case 3:
        s_rle_bench_sample_rate_hz = value ? value : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
        return ESP_OK;
    case 4:
        s_rle_bench_active_channels = value ? value : HBPROBE_LA_CHANNEL_COUNT;
        return ESP_OK;
    case 5:
        if (value == 0U) {
            value = HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
        }
        value = (value + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
        if (value > HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES) {
            value = HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES;
        }
        s_word_rle_bench_internal_bytes = value;
        return ESP_OK;
    case 6:
        s_rle_bench_spi_clock_hz = value ? value : HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_CLOCK_HZ;
        return ESP_OK;
    case 7:
        s_rle_bench_spi_burst_bytes = value ? value : HBPROBE_LA_RLE_BENCH_DEFAULT_SPI_BURST_BYTES;
        return ESP_OK;
    case 8:
        s_rle_bench_spi_gap_bits = value;
        return ESP_OK;
    case 9:
        if (value > HBPROBE_LA_WORD_RLE_PATH_MAX) {
            return ESP_ERR_INVALID_ARG;
        }
        s_word_rle_bench_path = value;
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

typedef struct {
    uint32_t rle_len;
    uint32_t run_count;
    uint32_t all_zero_words;
    uint32_t all_one_words;
    uint32_t mixed_words;
    uint32_t word_bytes;
    uint64_t current;
    uint32_t run;
} hbprobe_la_word_rle_channel_stats_t;

typedef struct {
    uint32_t current_lo;
    uint32_t current_hi;
    uint32_t run;
} hbprobe_la_word_rle_u64_state_t;

static inline void hbprobe_la_word_rle_emit_run(hbprobe_la_word_rle_channel_stats_t *stats,
                                                uint32_t run)
{
    if (run == 0U) {
        return;
    }
    stats->rle_len += stats->word_bytes + hbprobe_la_varint_len(run);
    stats->run_count++;
}

static inline void hbprobe_la_word_rle_feed(hbprobe_la_word_rle_channel_stats_t *stats,
                                            uint64_t word, uint64_t all_one_mask)
{
    if (word == 0ULL) {
        stats->all_zero_words++;
    } else if (word == all_one_mask) {
        stats->all_one_words++;
    } else {
        stats->mixed_words++;
    }

    if (stats->run == 0U) {
        stats->current = word;
        stats->run = 1U;
    } else if (word == stats->current && stats->run < UINT32_MAX) {
        stats->run++;
    } else {
        hbprobe_la_word_rle_emit_run(stats, stats->run);
        stats->current = word;
        stats->run = 1U;
    }
}

static inline void hbprobe_la_word_rle_finalize(hbprobe_la_word_rle_channel_stats_t *stats)
{
    hbprobe_la_word_rle_emit_run(stats, stats->run);
    stats->run = 0U;
}

static inline void hbprobe_la_word_rle_feed_u64_split(
    hbprobe_la_word_rle_channel_stats_t *stats,
    hbprobe_la_word_rle_u64_state_t *state,
    uint32_t lo,
    uint32_t hi)
{
    if ((lo | hi) == 0U) {
        stats->all_zero_words++;
    } else if (lo == UINT32_MAX && hi == UINT32_MAX) {
        stats->all_one_words++;
    } else {
        stats->mixed_words++;
    }

    if (state->run == 0U) {
        state->current_lo = lo;
        state->current_hi = hi;
        state->run = 1U;
    } else if (lo == state->current_lo && hi == state->current_hi &&
               state->run < UINT32_MAX) {
        state->run++;
    } else {
        hbprobe_la_word_rle_emit_run(stats, state->run);
        state->current_lo = lo;
        state->current_hi = hi;
        state->run = 1U;
    }
}

static inline void hbprobe_la_word_rle_finalize_u64_split(
    hbprobe_la_word_rle_channel_stats_t *stats,
    hbprobe_la_word_rle_u64_state_t *state)
{
    hbprobe_la_word_rle_emit_run(stats, state->run);
    state->run = 0U;
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_build_8x8_channel_major(
    const uint8_t *raw, uint8_t *channel_major, uint32_t group_count,
    uint32_t active_channels)
{
    if (active_channels > 8U) {
        active_channels = 8U;
    }
    for (uint32_t group = 0; group < group_count; group++) {
        const uint8_t *src = raw + group * 8U;
        for (uint32_t ch = 0; ch < active_channels; ch++) {
            channel_major[ch * group_count + group] = src[ch];
        }
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_build_16x4_channel_major(
    const uint8_t *raw, uint8_t *channel_major, uint32_t group_count,
    uint32_t active_channels)
{
    if (active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    const uint32_t channel_bytes = group_count / 2U;
    const uint32_t active_pairs = (active_channels + 1U) / 2U;
    for (uint32_t out = 0; out < channel_bytes; out++) {
        const uint8_t *g0 = raw + out * 16U;
        const uint8_t *g1 = g0 + 8U;
        for (uint32_t pair = 0; pair < active_pairs; pair++) {
            const uint8_t b0 = g0[pair];
            const uint8_t b1 = g1[pair];
            const uint32_t even_ch = pair * 2U;
            const uint32_t odd_ch = even_ch + 1U;
            channel_major[even_ch * channel_bytes + out] =
                (uint8_t)((b0 & 0x0FU) | ((b1 & 0x0FU) << 4U));
            if (odd_ch < active_channels) {
                channel_major[odd_ch * channel_bytes + out] =
                    (uint8_t)((b0 >> 4U) | (b1 & 0xF0U));
            }
        }
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_channel_u8(
    const uint8_t *words, uint32_t word_count,
    hbprobe_la_word_rle_channel_stats_t *stats)
{
    for (uint32_t i = 0; i < word_count; i++) {
        hbprobe_la_word_rle_feed(stats, words[i], UINT8_MAX);
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_channel_u16(
    const uint8_t *bytes, uint32_t word_count,
    hbprobe_la_word_rle_channel_stats_t *stats)
{
    const uint16_t *words = (const uint16_t *)(const void *)bytes;
    for (uint32_t i = 0; i < word_count; i++) {
        hbprobe_la_word_rle_feed(stats, words[i], UINT16_MAX);
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_channel_u32(
    const uint8_t *bytes, uint32_t word_count,
    hbprobe_la_word_rle_channel_stats_t *stats)
{
    const uint32_t *words = (const uint32_t *)(const void *)bytes;
    for (uint32_t i = 0; i < word_count; i++) {
        hbprobe_la_word_rle_feed(stats, words[i], UINT32_MAX);
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_channel_u64(
    const uint8_t *bytes, uint32_t word_count,
    hbprobe_la_word_rle_channel_stats_t *stats)
{
    const uint64_t *words = (const uint64_t *)(const void *)bytes;
    for (uint32_t i = 0; i < word_count; i++) {
        hbprobe_la_word_rle_feed(stats, words[i], UINT64_MAX);
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_channel_major(
    const uint8_t *channel_major, uint32_t channel_bytes, uint32_t word_bits,
    uint32_t active_channels, hbprobe_la_word_rle_channel_stats_t *stats)
{
    const uint32_t word_bytes = word_bits / 8U;
    const uint32_t word_count = channel_bytes / word_bytes;
    for (uint32_t ch = 0; ch < active_channels; ch++) {
        const uint8_t *channel = channel_major + ch * channel_bytes;
        switch (word_bits) {
        case 8:
            hbprobe_la_word_rle_scan_channel_u8(channel, word_count, &stats[ch]);
            break;
        case 16:
            hbprobe_la_word_rle_scan_channel_u16(channel, word_count, &stats[ch]);
            break;
        case 32:
            hbprobe_la_word_rle_scan_channel_u32(channel, word_count, &stats[ch]);
            break;
        case 64:
            hbprobe_la_word_rle_scan_channel_u64(channel, word_count, &stats[ch]);
            break;
        default:
            break;
        }
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_16x4_group_u64_fast_range(
    const uint8_t *raw, uint32_t group_count, uint32_t pair_begin, uint32_t pair_end,
    uint32_t channel_mask, hbprobe_la_word_rle_channel_stats_t *stats)
{
    const uint32_t word_count = group_count / 16U;
    hbprobe_la_word_rle_u64_state_t state[HBPROBE_LA_CHANNEL_COUNT];
    memset(state, 0, sizeof(state));
    if (pair_end > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        pair_end = HBPROBE_LA_CHANNEL_COUNT / 2U;
    }
    if (pair_begin >= pair_end) {
        return;
    }

    for (uint32_t word = 0; word < word_count; word++) {
        const uint8_t *base = raw + word * 128U;
        for (uint32_t pair = pair_begin; pair < pair_end; pair++) {
            const uint8_t *p = base + pair;
            const uint8_t b00 = p[0U];
            const uint8_t b01 = p[8U];
            const uint8_t b10 = p[16U];
            const uint8_t b11 = p[24U];
            const uint8_t b20 = p[32U];
            const uint8_t b21 = p[40U];
            const uint8_t b30 = p[48U];
            const uint8_t b31 = p[56U];
            const uint8_t b40 = p[64U];
            const uint8_t b41 = p[72U];
            const uint8_t b50 = p[80U];
            const uint8_t b51 = p[88U];
            const uint8_t b60 = p[96U];
            const uint8_t b61 = p[104U];
            const uint8_t b70 = p[112U];
            const uint8_t b71 = p[120U];

            const uint32_t e0 = (uint32_t)((b00 & 0x0FU) | ((b01 & 0x0FU) << 4U));
            const uint32_t e1 = (uint32_t)((b10 & 0x0FU) | ((b11 & 0x0FU) << 4U));
            const uint32_t e2 = (uint32_t)((b20 & 0x0FU) | ((b21 & 0x0FU) << 4U));
            const uint32_t e3 = (uint32_t)((b30 & 0x0FU) | ((b31 & 0x0FU) << 4U));
            const uint32_t e4 = (uint32_t)((b40 & 0x0FU) | ((b41 & 0x0FU) << 4U));
            const uint32_t e5 = (uint32_t)((b50 & 0x0FU) | ((b51 & 0x0FU) << 4U));
            const uint32_t e6 = (uint32_t)((b60 & 0x0FU) | ((b61 & 0x0FU) << 4U));
            const uint32_t e7 = (uint32_t)((b70 & 0x0FU) | ((b71 & 0x0FU) << 4U));
            const uint32_t o0 = (uint32_t)((b00 >> 4U) | (b01 & 0xF0U));
            const uint32_t o1 = (uint32_t)((b10 >> 4U) | (b11 & 0xF0U));
            const uint32_t o2 = (uint32_t)((b20 >> 4U) | (b21 & 0xF0U));
            const uint32_t o3 = (uint32_t)((b30 >> 4U) | (b31 & 0xF0U));
            const uint32_t o4 = (uint32_t)((b40 >> 4U) | (b41 & 0xF0U));
            const uint32_t o5 = (uint32_t)((b50 >> 4U) | (b51 & 0xF0U));
            const uint32_t o6 = (uint32_t)((b60 >> 4U) | (b61 & 0xF0U));
            const uint32_t o7 = (uint32_t)((b70 >> 4U) | (b71 & 0xF0U));

            const uint32_t even_lo = e0 | (e1 << 8U) | (e2 << 16U) | (e3 << 24U);
            const uint32_t even_hi = e4 | (e5 << 8U) | (e6 << 16U) | (e7 << 24U);
            const uint32_t odd_lo = o0 | (o1 << 8U) | (o2 << 16U) | (o3 << 24U);
            const uint32_t odd_hi = o4 | (o5 << 8U) | (o6 << 16U) | (o7 << 24U);
            const uint32_t even_ch = pair * 2U;
            const uint32_t odd_ch = even_ch + 1U;

            if ((channel_mask & (1UL << even_ch)) != 0U) {
                hbprobe_la_word_rle_feed_u64_split(&stats[even_ch], &state[even_ch],
                                                   even_lo, even_hi);
            }
            if ((channel_mask & (1UL << odd_ch)) != 0U) {
                hbprobe_la_word_rle_feed_u64_split(&stats[odd_ch], &state[odd_ch],
                                                   odd_lo, odd_hi);
            }
        }
    }

    for (uint32_t ch = pair_begin * 2U; ch < pair_end * 2U; ch++) {
        if ((channel_mask & (1UL << ch)) != 0U) {
            hbprobe_la_word_rle_finalize_u64_split(&stats[ch], &state[ch]);
        }
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_16x4_group_u64_fast(
    const uint8_t *raw, uint32_t group_count,
    hbprobe_la_word_rle_channel_stats_t *stats)
{
    hbprobe_la_word_rle_scan_16x4_group_u64_fast_range(
        raw, group_count, 0U, HBPROBE_LA_CHANNEL_COUNT / 2U,
        HBPROBE_LA_DEFAULT_CHANNEL_MASK, stats);
}

typedef struct {
    const uint8_t *raw;
    uint32_t group_count;
    uint32_t pair_begin;
    uint32_t pair_end;
    hbprobe_la_word_rle_channel_stats_t *stats;
    TaskHandle_t owner;
    uint32_t channel_mask;
    volatile bool stop;
} hbprobe_la_word_rle_dual_ctx_t;

static void hbprobe_la_word_rle_scan_16x4_pair_u64_fast_range(
    const uint8_t *raw, uint32_t group_count, uint32_t pair_begin, uint32_t pair_end,
    uint32_t pair_mask, hbprobe_la_word_rle_channel_stats_t *stats);
static void hbprobe_la_word_rle_scan_16x4_quad_u64_fast_range(
    const uint8_t *raw, uint32_t group_count, uint32_t quad_begin, uint32_t quad_end,
    uint32_t quad_mask, hbprobe_la_word_rle_channel_stats_t *stats);

static void hbprobe_la_word_rle_dual_worker(void *arg)
{
    hbprobe_la_word_rle_dual_ctx_t *ctx = (hbprobe_la_word_rle_dual_ctx_t *)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (ctx->stop) {
            if (ctx->owner != NULL) {
                xTaskNotifyGive(ctx->owner);
            }
            vTaskDelete(NULL);
        }
        hbprobe_la_word_rle_scan_16x4_group_u64_fast_range(
            ctx->raw, ctx->group_count, ctx->pair_begin, ctx->pair_end,
            ctx->channel_mask, ctx->stats);
        xTaskNotifyGive(ctx->owner);
    }
}

static esp_err_t hbprobe_la_word_rle_scan_16x4_group_u64_dual(
    const uint8_t *raw, uint32_t group_count,
    uint32_t channel_mask, hbprobe_la_word_rle_channel_stats_t *stats,
    TaskHandle_t worker0, TaskHandle_t worker1,
    hbprobe_la_word_rle_dual_ctx_t *ctx0,
    hbprobe_la_word_rle_dual_ctx_t *ctx1)
{
    TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    ctx0->raw = raw;
    ctx0->group_count = group_count;
    ctx0->pair_begin = 0U;
    ctx0->pair_end = 4U;
    ctx0->stats = stats;
    ctx0->owner = owner;
    ctx0->channel_mask = channel_mask;
    ctx1->raw = raw;
    ctx1->group_count = group_count;
    ctx1->pair_begin = 4U;
    ctx1->pair_end = 8U;
    ctx1->stats = stats;
    ctx1->owner = owner;
    ctx1->channel_mask = channel_mask;

    (void)ulTaskNotifyTake(pdTRUE, 0);
    xTaskNotifyGive(worker0);
    xTaskNotifyGive(worker1);
    uint32_t done = 0;
    while (done < 2U) {
        uint32_t count = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        if (count == 0U) {
            return ESP_ERR_TIMEOUT;
        }
        done += count;
    }
    return ESP_OK;
}

static void hbprobe_la_word_rle_pair_dual_worker(void *arg)
{
    hbprobe_la_word_rle_dual_ctx_t *ctx = (hbprobe_la_word_rle_dual_ctx_t *)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (ctx->stop) {
            if (ctx->owner != NULL) {
                xTaskNotifyGive(ctx->owner);
            }
            vTaskDelete(NULL);
        }
        hbprobe_la_word_rle_scan_16x4_pair_u64_fast_range(
            ctx->raw, ctx->group_count, ctx->pair_begin, ctx->pair_end,
            ctx->channel_mask, ctx->stats);
        xTaskNotifyGive(ctx->owner);
    }
}

static esp_err_t hbprobe_la_word_rle_scan_16x4_pair_u64_dual(
    const uint8_t *raw, uint32_t group_count,
    uint32_t pair_mask, hbprobe_la_word_rle_channel_stats_t *stats,
    TaskHandle_t worker0, TaskHandle_t worker1,
    hbprobe_la_word_rle_dual_ctx_t *ctx0,
    hbprobe_la_word_rle_dual_ctx_t *ctx1)
{
    TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    ctx0->raw = raw;
    ctx0->group_count = group_count;
    ctx0->pair_begin = 0U;
    ctx0->pair_end = 4U;
    ctx0->stats = stats;
    ctx0->owner = owner;
    ctx0->channel_mask = pair_mask;
    ctx1->raw = raw;
    ctx1->group_count = group_count;
    ctx1->pair_begin = 4U;
    ctx1->pair_end = 8U;
    ctx1->stats = stats;
    ctx1->owner = owner;
    ctx1->channel_mask = pair_mask;

    (void)ulTaskNotifyTake(pdTRUE, 0);
    xTaskNotifyGive(worker0);
    xTaskNotifyGive(worker1);
    uint32_t done = 0;
    while (done < 2U) {
        uint32_t count = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        if (count == 0U) {
            return ESP_ERR_TIMEOUT;
        }
        done += count;
    }
    return ESP_OK;
}

static void hbprobe_la_word_rle_quad_dual_worker(void *arg)
{
    hbprobe_la_word_rle_dual_ctx_t *ctx = (hbprobe_la_word_rle_dual_ctx_t *)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (ctx->stop) {
            if (ctx->owner != NULL) {
                xTaskNotifyGive(ctx->owner);
            }
            vTaskDelete(NULL);
        }
        hbprobe_la_word_rle_scan_16x4_quad_u64_fast_range(
            ctx->raw, ctx->group_count, ctx->pair_begin, ctx->pair_end,
            ctx->channel_mask, ctx->stats);
        xTaskNotifyGive(ctx->owner);
    }
}

static esp_err_t hbprobe_la_word_rle_scan_16x4_quad_u64_dual(
    const uint8_t *raw, uint32_t group_count,
    uint32_t quad_mask, hbprobe_la_word_rle_channel_stats_t *stats,
    TaskHandle_t worker0, TaskHandle_t worker1,
    hbprobe_la_word_rle_dual_ctx_t *ctx0,
    hbprobe_la_word_rle_dual_ctx_t *ctx1)
{
    TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    ctx0->raw = raw;
    ctx0->group_count = group_count;
    ctx0->pair_begin = 0U;
    ctx0->pair_end = 2U;
    ctx0->stats = stats;
    ctx0->owner = owner;
    ctx0->channel_mask = quad_mask;
    ctx1->raw = raw;
    ctx1->group_count = group_count;
    ctx1->pair_begin = 2U;
    ctx1->pair_end = 4U;
    ctx1->stats = stats;
    ctx1->owner = owner;
    ctx1->channel_mask = quad_mask;

    (void)ulTaskNotifyTake(pdTRUE, 0);
    xTaskNotifyGive(worker0);
    xTaskNotifyGive(worker1);
    uint32_t done = 0;
    while (done < 2U) {
        uint32_t count = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        if (count == 0U) {
            return ESP_ERR_TIMEOUT;
        }
        done += count;
    }
    return ESP_OK;
}

static inline void hbprobe_la_word_rle_pair_u64_split(const uint8_t *base,
                                                      uint32_t pair,
                                                      bool odd_channel,
                                                      uint32_t *lo,
                                                      uint32_t *hi)
{
    const uint8_t *p = base + pair;
    const uint8_t b00 = p[0U];
    const uint8_t b01 = p[8U];
    const uint8_t b10 = p[16U];
    const uint8_t b11 = p[24U];
    const uint8_t b20 = p[32U];
    const uint8_t b21 = p[40U];
    const uint8_t b30 = p[48U];
    const uint8_t b31 = p[56U];
    const uint8_t b40 = p[64U];
    const uint8_t b41 = p[72U];
    const uint8_t b50 = p[80U];
    const uint8_t b51 = p[88U];
    const uint8_t b60 = p[96U];
    const uint8_t b61 = p[104U];
    const uint8_t b70 = p[112U];
    const uint8_t b71 = p[120U];

    if (!odd_channel) {
        const uint32_t e0 = (uint32_t)((b00 & 0x0FU) | ((b01 & 0x0FU) << 4U));
        const uint32_t e1 = (uint32_t)((b10 & 0x0FU) | ((b11 & 0x0FU) << 4U));
        const uint32_t e2 = (uint32_t)((b20 & 0x0FU) | ((b21 & 0x0FU) << 4U));
        const uint32_t e3 = (uint32_t)((b30 & 0x0FU) | ((b31 & 0x0FU) << 4U));
        const uint32_t e4 = (uint32_t)((b40 & 0x0FU) | ((b41 & 0x0FU) << 4U));
        const uint32_t e5 = (uint32_t)((b50 & 0x0FU) | ((b51 & 0x0FU) << 4U));
        const uint32_t e6 = (uint32_t)((b60 & 0x0FU) | ((b61 & 0x0FU) << 4U));
        const uint32_t e7 = (uint32_t)((b70 & 0x0FU) | ((b71 & 0x0FU) << 4U));
        *lo = e0 | (e1 << 8U) | (e2 << 16U) | (e3 << 24U);
        *hi = e4 | (e5 << 8U) | (e6 << 16U) | (e7 << 24U);
    } else {
        const uint32_t o0 = (uint32_t)((b00 >> 4U) | (b01 & 0xF0U));
        const uint32_t o1 = (uint32_t)((b10 >> 4U) | (b11 & 0xF0U));
        const uint32_t o2 = (uint32_t)((b20 >> 4U) | (b21 & 0xF0U));
        const uint32_t o3 = (uint32_t)((b30 >> 4U) | (b31 & 0xF0U));
        const uint32_t o4 = (uint32_t)((b40 >> 4U) | (b41 & 0xF0U));
        const uint32_t o5 = (uint32_t)((b50 >> 4U) | (b51 & 0xF0U));
        const uint32_t o6 = (uint32_t)((b60 >> 4U) | (b61 & 0xF0U));
        const uint32_t o7 = (uint32_t)((b70 >> 4U) | (b71 & 0xF0U));
        *lo = o0 | (o1 << 8U) | (o2 << 16U) | (o3 << 24U);
        *hi = o4 | (o5 << 8U) | (o6 << 16U) | (o7 << 24U);
    }
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_word_rle_put_u64_run(uint8_t *dst,
                                                                    size_t capacity,
                                                                    size_t *offset,
                                                                    uint32_t lo,
                                                                    uint32_t hi,
                                                                    uint32_t run)
{
    if (*offset + HBPROBE_LA_WORD_RLE_UNIT_BYTES > capacity) {
        return false;
    }
    hbprobe_la_put_u32(dst + *offset, lo);
    hbprobe_la_put_u32(dst + *offset + 4U, hi);
    *offset += HBPROBE_LA_WORD_RLE_UNIT_BYTES;
    return hbprobe_la_varint_put(dst, capacity, offset, run);
}

static bool hbprobe_la_word_rle_emit_16x4_channel_u64(
    const uint8_t *raw, uint32_t group_count, uint32_t channel,
    uint8_t *dst, size_t capacity, size_t *encoded_len,
    uint8_t *initial_level, uint32_t *run_count)
{
    if ((group_count & 15U) != 0U || group_count == 0U) {
        return false;
    }

    const uint32_t pair = channel >> 1;
    const bool odd = (channel & 1U) != 0U;
    const uint32_t word_count = group_count / 16U;
    size_t offset = 0;
    uint32_t current_lo = 0;
    uint32_t current_hi = 0;
    uint32_t run = 0;
    uint32_t runs = 0;

    *initial_level = (uint8_t)((raw[pair] >> ((channel & 1U) << 2U)) & 1U);
    for (uint32_t word = 0; word < word_count; word++) {
        uint32_t lo = 0;
        uint32_t hi = 0;
        hbprobe_la_word_rle_pair_u64_split(raw + word * 128U, pair, odd,
                                           &lo, &hi);
        if (run == 0U) {
            current_lo = lo;
            current_hi = hi;
            run = 1U;
        } else if (lo == current_lo && hi == current_hi && run < UINT32_MAX) {
            run++;
        } else {
            if (!hbprobe_la_word_rle_put_u64_run(dst, capacity, &offset,
                                                 current_lo, current_hi, run)) {
                return false;
            }
            runs++;
            current_lo = lo;
            current_hi = hi;
            run = 1U;
        }
    }

    if (!hbprobe_la_word_rle_put_u64_run(dst, capacity, &offset,
                                         current_lo, current_hi, run)) {
        return false;
    }
    runs++;

    *encoded_len = offset;
    *run_count = runs;
    return true;
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_word_rle_emit_16x4_pair_u64(
    const uint8_t *raw, uint32_t group_count, uint32_t pair,
    uint8_t *dst, size_t capacity, size_t *encoded_len,
    uint8_t *initial_level, uint32_t *run_count, bool *aborted)
{
    if ((group_count & 7U) != 0U || group_count == 0U ||
        pair >= HBPROBE_LA_CHANNEL_COUNT / 2U) {
        return false;
    }

    const uint32_t raw_pair_len = group_count;
    const uint32_t word_count = group_count / 8U;
    size_t offset = 0;
    uint32_t run = 0;
    uint32_t runs = 0;
    uint64_t current = 0;

    *encoded_len = 0;
    *initial_level = raw[pair] & 1U;
    *run_count = 0;
    *aborted = false;

    const uint8_t *p = raw + pair;
    current = (uint64_t)p[0U] |
              ((uint64_t)p[8U] << 8U) |
              ((uint64_t)p[16U] << 16U) |
              ((uint64_t)p[24U] << 24U) |
              ((uint64_t)p[32U] << 32U) |
              ((uint64_t)p[40U] << 40U) |
              ((uint64_t)p[48U] << 48U) |
              ((uint64_t)p[56U] << 56U);
    run = 1U;
    p += 64U;

    for (uint32_t word = 1; word < word_count; word++, p += 64U) {
        const uint64_t value =
            (uint64_t)p[0U] |
            ((uint64_t)p[8U] << 8U) |
            ((uint64_t)p[16U] << 16U) |
            ((uint64_t)p[24U] << 24U) |
            ((uint64_t)p[32U] << 32U) |
            ((uint64_t)p[40U] << 40U) |
            ((uint64_t)p[48U] << 48U) |
            ((uint64_t)p[56U] << 56U);
        if (value == current && run < UINT32_MAX) {
            run++;
        } else {
            if (!hbprobe_la_word_rle_put_u64_run(dst, capacity, &offset,
                                                 (uint32_t)current,
                                                 (uint32_t)(current >> 32U),
                                                 run)) {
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

    if (!hbprobe_la_word_rle_put_u64_run(dst, capacity, &offset,
                                         (uint32_t)current,
                                         (uint32_t)(current >> 32U),
                                         run)) {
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

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_pair_entropy_raw_precheck(
    const uint8_t *raw, uint32_t group_count, uint32_t pair)
{
    if ((group_count & 7U) != 0U || group_count == 0U ||
        pair >= HBPROBE_LA_CHANNEL_COUNT / 2U) {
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

    const uint32_t start = esp_cpu_get_cycle_count();
    hbprobe_la_prle_cache_sample_t cache_start = { 0 };
    const bool cache_sample =
        hbprobe_la_prle_cache_begin(&cache_start);
    const uint8_t *p = raw + pair;
    uint64_t current =
        (uint64_t)p[0U] |
        ((uint64_t)p[8U] << 8U) |
        ((uint64_t)p[16U] << 16U) |
        ((uint64_t)p[24U] << 24U) |
        ((uint64_t)p[32U] << 32U) |
        ((uint64_t)p[40U] << 40U) |
        ((uint64_t)p[48U] << 48U) |
        ((uint64_t)p[56U] << 56U);
    p += 64U;

    uint32_t transitions = 0U;
    for (uint32_t word = 1; word < sample_words; word++, p += 64U) {
        const uint64_t value =
            (uint64_t)p[0U] |
            ((uint64_t)p[8U] << 8U) |
            ((uint64_t)p[16U] << 16U) |
            ((uint64_t)p[24U] << 24U) |
            ((uint64_t)p[32U] << 32U) |
            ((uint64_t)p[40U] << 40U) |
            ((uint64_t)p[48U] << 48U) |
            ((uint64_t)p[56U] << 56U);
        if (value != current) {
            transitions++;
            current = value;
        }
    }

    hbprobe_la_prle_hot_note_cycles(
        HBPROBE_LA_PRLE_HOT_PAIR_ENTROPY_PRECHECK,
        esp_cpu_get_cycle_count() - start);
    if (cache_sample) {
        hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_ENTROPY,
                                  &cache_start);
    }
    const uint32_t possible_transitions = sample_words - 1U;
    const bool force_raw =
        transitions * HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_DEN >=
        possible_transitions * HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_NUM;
    if (!hbprobe_la_prle_block_worker_mode()) {
        s_prle_entropy_precheck_count++;
        if (force_raw) {
            s_prle_entropy_precheck_raw_forced_count++;
        } else {
            s_prle_entropy_precheck_rle_allowed_count++;
        }
    }
    return force_raw;
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_pair_entropy_raw_precheck_effective(
    const uint8_t *raw, uint32_t group_count, uint32_t pair)
{
    if (s_prle_requested_force_rle_validation != 0U) {
        return false;
    }
    return hbprobe_la_prle_pair_entropy_raw_precheck(raw, group_count, pair);
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_emit_16x4_pair_raw(
    const uint8_t *raw, uint32_t group_count, uint32_t pair,
    uint8_t *dst, size_t capacity, size_t *encoded_len,
    uint8_t *initial_level)
{
    if (raw == NULL || dst == NULL || encoded_len == NULL ||
        initial_level == NULL || group_count == 0U ||
        pair >= HBPROBE_LA_CHANNEL_COUNT / 2U ||
        capacity < group_count) {
        return false;
    }

    const uint8_t *src = raw + pair;
    *initial_level = src[0] & 1U;
    for (uint32_t group = 0; group < group_count; group++) {
        dst[group] = src[group * (HBPROBE_LA_CHANNEL_COUNT / 2U)];
    }
    *encoded_len = group_count;
    return true;
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_measure_16x4_pair_u64(
    const uint8_t *raw, uint32_t group_count, uint32_t pair,
    size_t *encoded_len, uint8_t *initial_level, uint32_t *run_count,
    bool *aborted)
{
    if (raw == NULL || encoded_len == NULL || initial_level == NULL ||
        run_count == NULL || aborted == NULL ||
        (group_count & 7U) != 0U || group_count == 0U ||
        pair >= HBPROBE_LA_CHANNEL_COUNT / 2U) {
        return false;
    }

    const uint32_t raw_pair_len = group_count;
    const uint32_t word_count = group_count / 8U;
    size_t offset = 0U;
    uint32_t run = 0U;
    uint32_t runs = 0U;
    uint64_t current = 0ULL;

    *encoded_len = 0U;
    *initial_level = raw[pair] & 1U;
    *run_count = 0U;
    *aborted = false;

    const uint8_t *p = raw + pair;
    current = (uint64_t)p[0U] |
              ((uint64_t)p[8U] << 8U) |
              ((uint64_t)p[16U] << 16U) |
              ((uint64_t)p[24U] << 24U) |
              ((uint64_t)p[32U] << 32U) |
              ((uint64_t)p[40U] << 40U) |
              ((uint64_t)p[48U] << 48U) |
              ((uint64_t)p[56U] << 56U);
    run = 1U;
    p += 64U;

    for (uint32_t word = 1U; word < word_count; word++, p += 64U) {
        const uint64_t value =
            (uint64_t)p[0U] |
            ((uint64_t)p[8U] << 8U) |
            ((uint64_t)p[16U] << 16U) |
            ((uint64_t)p[24U] << 24U) |
            ((uint64_t)p[32U] << 32U) |
            ((uint64_t)p[40U] << 40U) |
            ((uint64_t)p[48U] << 48U) |
            ((uint64_t)p[56U] << 56U);
        if (value == current && run < UINT32_MAX) {
            run++;
        } else {
            offset += HBPROBE_LA_WORD_RLE_UNIT_BYTES +
                      hbprobe_la_varint_len(run);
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

    offset += HBPROBE_LA_WORD_RLE_UNIT_BYTES + hbprobe_la_varint_len(run);
    runs++;
    *encoded_len = offset;
    *run_count = runs;
    if (offset >= raw_pair_len) {
        *aborted = true;
    }
    return true;
}

static inline uint32_t hbprobe_la_prle_direct_raw_pair(uint32_t logical_pair)
{
    if (s_prle_runtime_bs_program_valid != 0U) {
        return logical_pair;
    }
    /*
     * Direct PARLIO payload pair lanes are observed rotated by one 16-bit word:
     * logical pair0 is in raw pair7, logical pair1 is in raw pair0, etc.
     * The runtime PRLE BitScrambler program precompensates this. Keep the
     * legacy remap only for static BitScrambler captures.
     */
    return (logical_pair + ((HBPROBE_LA_CHANNEL_COUNT / 2U) - 1U)) &
           ((HBPROBE_LA_CHANNEL_COUNT / 2U) - 1U);
}

static inline uint32_t hbprobe_la_prle_user_raw_force_mask(uint32_t active_pairs)
{
    if (active_pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U) {
        return s_prle_requested_pair_raw_mask &
               ((1UL << (HBPROBE_LA_CHANNEL_COUNT / 2U)) - 1UL);
    }
    return s_prle_requested_pair_raw_mask & ((1UL << active_pairs) - 1UL);
}

static inline void hbprobe_la_prle_note_raw_policy(uint32_t active_pairs,
                                                   uint32_t entropy_raw_mask)
{
    const uint32_t all_pairs_mask =
        active_pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
        ((1UL << (HBPROBE_LA_CHANNEL_COUNT / 2U)) - 1UL) :
        ((1UL << active_pairs) - 1UL);
    const uint32_t user_raw_mask =
        hbprobe_la_prle_user_raw_force_mask(active_pairs);
    s_prle_info.pair_policy_raw_mask = user_raw_mask & all_pairs_mask;
    s_prle_info.pair_policy_mix_mask = all_pairs_mask & ~user_raw_mask;
    s_prle_info.last_entropy_raw_mask = entropy_raw_mask & all_pairs_mask;
    s_prle_info.last_user_raw_mask = user_raw_mask & all_pairs_mask;
}

static inline uint32_t hbprobe_la_prle_apply_user_raw_mask(uint32_t active_pairs,
                                                           uint32_t entropy_raw_mask)
{
    hbprobe_la_prle_note_raw_policy(active_pairs, entropy_raw_mask);
    return entropy_raw_mask | hbprobe_la_prle_user_raw_force_mask(active_pairs);
}

static HBPROBE_LA_PRLE_HOT_ATTR esp_err_t hbprobe_la_prle_pair_encode_range(
    hbprobe_la_prle_pair_prod_ctx_t *ctx)
{
    if (ctx == NULL || ctx->raw == NULL || ctx->dst == NULL ||
        ctx->records == NULL || ctx->slot_capacity == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t pair_end = ctx->pair_end;
    if (pair_end > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        pair_end = HBPROBE_LA_CHANNEL_COUNT / 2U;
    }
    const uint32_t pair_stride = ctx->pair_stride != 0U ? ctx->pair_stride : 1U;
    for (uint32_t pair = ctx->pair_begin; pair < pair_end; pair += pair_stride) {
        hbprobe_la_prle_pair_record_t *rec = &ctx->records[pair];
        const uint32_t raw_pair = hbprobe_la_prle_direct_raw_pair(pair);
        size_t encoded_len = 0;
        uint8_t initial_level = 0;
        uint32_t run_count = 0;
        bool aborted = false;
        bool entropy_force_raw = false;
        if ((ctx->entropy_checked_mask & (1UL << pair)) != 0U) {
            entropy_force_raw =
                (ctx->entropy_raw_force_mask & (1UL << pair)) != 0U;
        } else {
            entropy_force_raw =
                hbprobe_la_prle_pair_entropy_raw_precheck_effective(
                    ctx->raw, ctx->group_count, raw_pair);
        }
        bool use_raw = entropy_force_raw;
        bool rle_ok = false;
        if (!use_raw) {
            const uint32_t rle_start = esp_cpu_get_cycle_count();
            hbprobe_la_prle_cache_sample_t cache_start = { 0 };
            const bool cache_sample =
                hbprobe_la_prle_cache_begin(&cache_start);
            rle_ok = hbprobe_la_word_rle_emit_16x4_pair_u64(
                ctx->raw, ctx->group_count, raw_pair,
                ctx->dst + rec->payload_off, ctx->slot_capacity,
                &encoded_len, &initial_level, &run_count, &aborted);
            hbprobe_la_prle_hot_note_cycles(
                HBPROBE_LA_PRLE_HOT_PAIR_RLE_EMIT,
                esp_cpu_get_cycle_count() - rle_start);
            if (cache_sample) {
                hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_RLE_EMIT,
                                          &cache_start);
            }
            hbprobe_la_prle_profile_add(&s_prle_profile_pair_rle_emit_count, 1U);
            if (!rle_ok || aborted || encoded_len >= ctx->group_count) {
                hbprobe_la_prle_profile_add(&s_prle_profile_pair_rle_abort_count, 1U);
                use_raw = true;
            }
        }
        if (use_raw) {
            encoded_len = 0;
            run_count = 0;
            aborted = false;
            const uint32_t raw_start = esp_cpu_get_cycle_count();
            hbprobe_la_prle_cache_sample_t cache_start = { 0 };
            const bool cache_sample =
                hbprobe_la_prle_cache_begin(&cache_start);
            if (!hbprobe_la_prle_emit_16x4_pair_raw(ctx->raw, ctx->group_count,
                                                    raw_pair,
                                                    ctx->dst + rec->payload_off,
                                                    ctx->slot_capacity,
                                                    &encoded_len,
                                                    &initial_level)) {
                if (cache_sample) {
                    hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_RAW_EMIT,
                                              &cache_start);
                }
                rec->ok = false;
                return ESP_ERR_INVALID_SIZE;
            }
            hbprobe_la_prle_hot_note_cycles(
                HBPROBE_LA_PRLE_HOT_PAIR_RAW_EMIT,
                esp_cpu_get_cycle_count() - raw_start);
            if (cache_sample) {
                hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_RAW_EMIT,
                                          &cache_start);
            }
            hbprobe_la_prle_profile_add(&s_prle_profile_pair_raw_emit_count, 1U);
            if (entropy_force_raw) {
                hbprobe_la_prle_profile_add(&s_prle_profile_pair_raw_entropy_count, 1U);
            }
            rec->encoded_len = (uint32_t)encoded_len;
            rec->initial_level = initial_level;
            rec->run_count = 0U;
            rec->encoding = HBPROBE_LA_ENCODING_RAW;
            rec->aux = 0U;
            rec->aborted = false;
            rec->ok = true;
            continue;
        }
        rec->encoded_len = (uint32_t)encoded_len;
        rec->initial_level = initial_level;
        rec->run_count = run_count;
        rec->encoding = HBPROBE_LA_ENCODING_WORD_RLE;
        rec->aux = HBPROBE_LA_WORD_RLE_UNIT_BYTES;
        rec->aborted = aborted;
        rec->ok = true;
    }
    return ESP_OK;
}

static HBPROBE_LA_PRLE_HOT_ATTR uint32_t hbprobe_la_prle_entropy_force_mask(
    const uint8_t *raw, uint32_t group_count, uint32_t active_pairs)
{
    uint32_t force_mask = 0U;
    if (s_prle_requested_force_rle_validation != 0U) {
        return 0U;
    }
    if (raw == NULL || active_pairs > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        return 0U;
    }
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        const uint32_t raw_pair = hbprobe_la_prle_direct_raw_pair(pair);
        if (hbprobe_la_prle_pair_entropy_raw_precheck(raw, group_count,
                                                      raw_pair)) {
            force_mask |= (1UL << pair);
        }
    }
    return force_mask;
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_pair_layout_info(
    uint32_t raw_len, uint32_t active_channels, uint32_t *group_count,
    uint32_t *sample_count, uint32_t *active_pairs, uint32_t *all_pairs_mask)
{
    if (raw_len == 0U || (raw_len & 63U) != 0U ||
        active_channels < HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS ||
        active_channels > HBPROBE_LA_PRLE_BENCH_MAX_ACTIVE_CHANNELS) {
        return false;
    }

    const uint32_t groups = raw_len / 8U;
    const uint32_t pairs = (active_channels + 1U) / 2U;
    const uint32_t mask = pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
        0xFFU : ((1UL << pairs) - 1UL);
    if (group_count != NULL) {
        *group_count = groups;
    }
    if (sample_count != NULL) {
        *sample_count = groups * 4U;
    }
    if (active_pairs != NULL) {
        *active_pairs = pairs;
    }
    if (all_pairs_mask != NULL) {
        *all_pairs_mask = mask;
    }
    return pairs != 0U;
}

static void hbprobe_la_prle_pair_worker(void *arg)
{
    hbprobe_la_prle_pair_prod_ctx_t *ctx =
        (hbprobe_la_prle_pair_prod_ctx_t *)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (ctx->stop) {
            if (ctx->owner != NULL) {
                xTaskNotifyGive(ctx->owner);
            }
            vTaskDelete(NULL);
        }
        ctx->result = hbprobe_la_prle_pair_encode_range(ctx);
        xTaskNotifyGive(ctx->owner);
    }
}

static bool hbprobe_la_prle_ensure_pair_workers(void)
{
    if (s_prle_pair_worker0 != NULL) {
        if (s_prle_pair_worker1 != NULL) {
            vTaskDelete(s_prle_pair_worker1);
            s_prle_pair_worker1 = NULL;
            memset(&s_prle_pair_ctx1, 0, sizeof(s_prle_pair_ctx1));
        }
        return true;
    }
    if (s_prle_pair_worker1 != NULL) {
        vTaskDelete(s_prle_pair_worker1);
        s_prle_pair_worker1 = NULL;
    }
    memset(&s_prle_pair_ctx0, 0, sizeof(s_prle_pair_ctx0));
    memset(&s_prle_pair_ctx1, 0, sizeof(s_prle_pair_ctx1));

    const BaseType_t pair_core = 0;
    BaseType_t ok0 = xTaskCreatePinnedToCore(hbprobe_la_prle_pair_worker,
                                             "la_prle0", 3072,
                                             &s_prle_pair_ctx0,
                                             HBPROBE_LA_PRLE_PAIR_TASK_PRIORITY,
                                             &s_prle_pair_worker0, pair_core);
    if (ok0 == pdPASS) {
        return true;
    }
    if (s_prle_pair_worker0 != NULL) {
        vTaskDelete(s_prle_pair_worker0);
        s_prle_pair_worker0 = NULL;
    }
    if (s_prle_pair_worker1 != NULL) {
        vTaskDelete(s_prle_pair_worker1);
        s_prle_pair_worker1 = NULL;
    }
    memset(&s_prle_pair_ctx0, 0, sizeof(s_prle_pair_ctx0));
    memset(&s_prle_pair_ctx1, 0, sizeof(s_prle_pair_ctx1));
    return false;
}

static void hbprobe_la_prle_destroy_pair_workers(void)
{
    if (s_prle_pair_worker0 == NULL && s_prle_pair_worker1 == NULL) {
        memset(&s_prle_pair_ctx0, 0, sizeof(s_prle_pair_ctx0));
        memset(&s_prle_pair_ctx1, 0, sizeof(s_prle_pair_ctx1));
        return;
    }

    TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    s_prle_pair_ctx0.owner = owner;
    s_prle_pair_ctx1.owner = owner;
    s_prle_pair_ctx0.stop = true;
    s_prle_pair_ctx1.stop = true;
    (void)ulTaskNotifyTake(pdTRUE, 0);
    if (s_prle_pair_worker0 != NULL) {
        xTaskNotifyGive(s_prle_pair_worker0);
    }
    if (s_prle_pair_worker1 != NULL) {
        xTaskNotifyGive(s_prle_pair_worker1);
    }
    if (s_prle_pair_worker0 != NULL) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        s_prle_pair_worker0 = NULL;
    }
    if (s_prle_pair_worker1 != NULL) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        s_prle_pair_worker1 = NULL;
    }
    memset(&s_prle_pair_ctx0, 0, sizeof(s_prle_pair_ctx0));
    memset(&s_prle_pair_ctx1, 0, sizeof(s_prle_pair_ctx1));
}

static bool hbprobe_la_prle_start_block_workers(void)
{
    if (s_prle_block_workers[0] != NULL) {
        return true;
    }
#if HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT
    if (!hbprobe_la_prle_ensure_pair_workers()) {
        return false;
    }
#endif
    s_prle_block_worker_stop = false;
    s_prle_block_worker_active_count = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT; i++) {
        char name[16];
        snprintf(name, sizeof(name), "la_prle_blk%u", (unsigned)i);
        BaseType_t ok = xTaskCreatePinnedToCore(
            hbprobe_la_prle_block_encode_task, name, 8192,
            (void *)(uintptr_t)i, HBPROBE_LA_PRLE_PAIR_TASK_PRIORITY,
            &s_prle_block_workers[i],
            HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT ? 1 :
            (HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT == 1U ?
             (BaseType_t)HBPROBE_LA_PRLE_BLOCK_WORKER_CORE :
             (BaseType_t)(i & 1U)));
        if (ok != pdPASS) {
            s_prle_block_worker_stop = true;
            for (uint32_t j = 0; j < i; j++) {
                while (s_prle_block_workers[j] != NULL) {
                    vTaskDelay(pdMS_TO_TICKS(1));
                }
            }
            return false;
        }
    }
    uint32_t waited = 0U;
    while (s_prle_block_worker_active_count <
               HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT &&
           waited < 100U) {
        vTaskDelay(pdMS_TO_TICKS(1));
        waited++;
    }
    if (s_prle_block_worker_active_count <
        HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT) {
        s_prle_block_worker_stop = true;
        for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT; i++) {
            while (s_prle_block_workers[i] != NULL) {
                vTaskDelay(pdMS_TO_TICKS(1));
            }
        }
        return false;
    }
    return true;
}

static bool hbprobe_la_prle_wait_direct_block_drain(uint32_t timeout_ms)
{
    uint32_t waited = 0U;
    while (waited < timeout_ms) {
        uint32_t completed = s_prle_direct_completed_blocks;
        uint32_t encoded = s_prle_direct_encoded_blocks;
        if (encoded >= completed) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        waited++;
    }
    return s_prle_direct_encoded_blocks >= s_prle_direct_completed_blocks;
}

static void hbprobe_la_prle_stop_block_workers(uint32_t timeout_ms)
{
    s_prle_block_worker_stop = true;
    uint32_t waited = 0U;
    while (waited < timeout_ms) {
        bool any = false;
        for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
            if (s_prle_block_workers[i] != NULL) {
                any = true;
                break;
            }
        }
        if (!any) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        waited++;
    }
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
        if (s_prle_block_workers[i] != NULL) {
            s_prle_info.last_error = (uint32_t)ESP_ERR_TIMEOUT;
            s_prle_info.encode_overflow++;
        }
        (void)hbprobe_la_prle_worker_dma2d_complete_all(
            i, pdMS_TO_TICKS(100), true);
    }
}

static HBPROBE_LA_PRLE_HOT_ATTR void hbprobe_la_prle_write_pair_frame_header(
    uint8_t *dst, uint32_t sequence, uint32_t sample_count, uint32_t pair_mask,
    uint32_t payload_len, uint32_t raw_len, uint32_t flags)
{
    hbprobe_la_put_u32(dst + 0, HBPROBE_LA_PRLE_PAIR_FRAME_MAGIC);
    hbprobe_la_put_u16(dst + 4, HBPROBE_LA_VERSION);
    hbprobe_la_put_u16(dst + 6, HBPROBE_LA_FRAME_HEADER_SIZE);
    hbprobe_la_put_u32(dst + 8, sequence);
    hbprobe_la_put_u32(dst + 12, s_sample_rate_hz);
    hbprobe_la_put_u32(dst + 16, pair_mask);
    hbprobe_la_put_u32(dst + 20, sample_count);
    hbprobe_la_put_u32(dst + 24, payload_len);
    hbprobe_la_put_u32(dst + 28, flags);
    hbprobe_la_put_u32(dst + 32, raw_len);
    hbprobe_la_put_u32(dst + 36, s_prle_info.raw_overflow);
    hbprobe_la_put_u64(dst + 40, s_prle_info.bytes_observed);
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_encode_group_raw_frame_with_capacity(
    const uint8_t *raw, uint32_t raw_len, hbprobe_la_comp_block_t *block,
    uint32_t frame_capacity, uint32_t sample_count, uint32_t pair_mask)
{
    if (raw == NULL || block == NULL || block->data == NULL ||
        raw_len == 0U ||
        HBPROBE_LA_FRAME_HEADER_SIZE + raw_len > frame_capacity) {
        return false;
    }

    uint8_t *dst = block->data;
    hbprobe_la_prle_write_pair_frame_header(
        dst, block->sequence, sample_count, pair_mask, raw_len, raw_len,
        HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT |
        HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S);
    hbprobe_la_prle_cache_sample_t cache_start = { 0 };
    const bool cache_sample =
        hbprobe_la_prle_cache_begin(&cache_start);
    memcpy(dst + HBPROBE_LA_FRAME_HEADER_SIZE, raw, raw_len);
    if (cache_sample) {
        hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_GROUP_RAW_APPEND,
                                  &cache_start);
    }
    block->len = HBPROBE_LA_FRAME_HEADER_SIZE + raw_len;
    s_prle_info.last_rle_mask = 0U;
    s_prle_info.last_raw_mask = pair_mask;
    return true;
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_encode_group_raw_frame(
    const uint8_t *raw, uint32_t raw_len, hbprobe_la_comp_block_t *block,
    uint32_t sample_count, uint32_t pair_mask)
{
    return hbprobe_la_prle_encode_group_raw_frame_with_capacity(
        raw, raw_len, block, s_prle_frame_bytes, sample_count, pair_mask);
}

static bool hbprobe_la_prle_encode_pair_word_rle_frame_with_capacity(
    const uint8_t *raw, uint32_t raw_len, hbprobe_la_comp_block_t *block,
    uint32_t frame_capacity, uint32_t active_channels, bool entropy_valid,
    uint32_t entropy_raw_force_mask, uint32_t pair_encode_extra_cycles)
{
    if (raw == NULL || block == NULL || block->data == NULL ||
        !hbprobe_la_prle_pair_layout_info(raw_len, active_channels, NULL, NULL,
                                          NULL, NULL)) {
        return false;
    }

    uint32_t group_count = 0U;
    uint32_t sample_count = 0U;
    uint32_t active_pairs = 0U;
    uint32_t all_pairs_mask = 0U;
    if (!hbprobe_la_prle_pair_layout_info(raw_len, active_channels, &group_count,
                                          &sample_count, &active_pairs,
                                          &all_pairs_mask)) {
        return false;
    }
    uint32_t rle_mask = 0U;
    uint32_t raw_mask = 0U;
    uint32_t flags = HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT;
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;
    uint8_t *dst = block->data;
    const size_t capacity = frame_capacity;

    if (capacity < HBPROBE_LA_FRAME_HEADER_SIZE) {
        return false;
    }

    hbprobe_la_prle_pair_record_t records[HBPROBE_LA_CHANNEL_COUNT / 2U];
    memset(records, 0, sizeof(records));
    const size_t slot_base =
        HBPROBE_LA_FRAME_HEADER_SIZE +
        active_pairs * HBPROBE_LA_CHANNEL_HEADER_SIZE;
    if (slot_base >= capacity || active_pairs == 0U) {
        return false;
    }
    const size_t slot_capacity = (capacity - slot_base) / active_pairs;
    if (slot_capacity < HBPROBE_LA_WORD_RLE_UNIT_BYTES + 1U) {
        return false;
    }
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        records[pair].payload_off = (uint32_t)(slot_base + pair * slot_capacity);
    }

    const uint32_t pair_encode_start = esp_cpu_get_cycle_count();
    const uint32_t entropy_checked_mask = all_pairs_mask;
    uint32_t entropy_only_raw_mask = entropy_raw_force_mask;
    if (s_prle_requested_force_group_raw_validation != 0U) {
        entropy_only_raw_mask = all_pairs_mask;
    } else if (!entropy_valid) {
        entropy_only_raw_mask =
            hbprobe_la_prle_entropy_force_mask(raw, group_count, active_pairs);
    }
    entropy_raw_force_mask =
        hbprobe_la_prle_apply_user_raw_mask(active_pairs, entropy_only_raw_mask) &
        all_pairs_mask;
    if (entropy_raw_force_mask == all_pairs_mask) {
        bool ok = hbprobe_la_prle_encode_group_raw_frame_with_capacity(
            raw, raw_len, block, frame_capacity, sample_count, all_pairs_mask);
        if (ok) {
            hbprobe_la_prle_profile_add(&s_prle_profile_group_raw_fast_count, 1U);
        }
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_PAIR_ENCODE,
                                        pair_encode_extra_cycles +
                                        esp_cpu_get_cycle_count() -
                                        pair_encode_start);
        return ok;
    }

    esp_err_t encode_ret = ESP_OK;
    if (s_prle_pair_worker0 != NULL) {
        s_prle_hot_pair_worker_used = 1U;
        TaskHandle_t owner = xTaskGetCurrentTaskHandle();
        const bool interleave_pairs =
            HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT && hbprobe_la_prle_block_worker_mode();
        const uint32_t split_pair = interleave_pairs ? active_pairs :
            (active_pairs + 1U) / 2U;
        s_prle_pair_ctx0 = (hbprobe_la_prle_pair_prod_ctx_t) {
            .raw = raw,
            .group_count = group_count,
            .pair_begin = 0U,
            .pair_end = split_pair,
            .pair_stride = interleave_pairs ? 2U : 1U,
            .dst = dst,
            .slot_capacity = slot_capacity,
            .records = records,
            .entropy_checked_mask = entropy_checked_mask,
            .entropy_raw_force_mask = entropy_raw_force_mask,
            .owner = owner,
            .stop = false,
            .result = ESP_OK,
        };
        hbprobe_la_prle_pair_prod_ctx_t local_ctx = {
            .raw = raw,
            .group_count = group_count,
            .pair_begin = interleave_pairs ? 1U : split_pair,
            .pair_end = active_pairs,
            .pair_stride = interleave_pairs ? 2U : 1U,
            .dst = dst,
            .slot_capacity = slot_capacity,
            .records = records,
            .entropy_checked_mask = entropy_checked_mask,
            .entropy_raw_force_mask = entropy_raw_force_mask,
            .owner = owner,
            .stop = false,
            .result = ESP_OK,
        };

        uint32_t wait_count = 0U;
        (void)ulTaskNotifyTake(pdTRUE, 0);
        if (s_prle_pair_ctx0.pair_begin < s_prle_pair_ctx0.pair_end) {
            wait_count++;
            xTaskNotifyGive(s_prle_pair_worker0);
        }
        uint32_t local_start = esp_cpu_get_cycle_count();
        if (local_ctx.pair_begin < local_ctx.pair_end) {
            encode_ret = hbprobe_la_prle_pair_encode_range(&local_ctx);
        }
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_PAIR_LOCAL,
                                        esp_cpu_get_cycle_count() - local_start);
        uint32_t wait_start = esp_cpu_get_cycle_count();
        uint32_t done = 0U;
        while (done < wait_count) {
            uint32_t count = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
            if (count == 0U) {
                encode_ret = ESP_ERR_TIMEOUT;
                s_prle_hot_pair_worker_timeout_count++;
                break;
            }
            done += count;
        }
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_PAIR_WAIT,
                                        esp_cpu_get_cycle_count() - wait_start);
        if (encode_ret == ESP_OK &&
            s_prle_pair_ctx0.result != ESP_OK) {
            encode_ret = s_prle_pair_ctx0.result;
        }
    } else {
        hbprobe_la_prle_pair_prod_ctx_t ctx = {
            .raw = raw,
            .group_count = group_count,
            .pair_begin = 0U,
            .pair_end = active_pairs,
            .dst = dst,
            .slot_capacity = slot_capacity,
            .records = records,
            .entropy_checked_mask = entropy_checked_mask,
            .entropy_raw_force_mask = entropy_raw_force_mask,
            .owner = xTaskGetCurrentTaskHandle(),
            .stop = false,
            .result = ESP_OK,
        };
        uint32_t local_start = esp_cpu_get_cycle_count();
        encode_ret = hbprobe_la_prle_pair_encode_range(&ctx);
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_PAIR_LOCAL,
                                        esp_cpu_get_cycle_count() - local_start);
    }
    hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_PAIR_ENCODE,
                                    pair_encode_extra_cycles +
                                    esp_cpu_get_cycle_count() - pair_encode_start);
    if (encode_ret != ESP_OK) {
        return false;
    }

    const uint32_t compact_start = esp_cpu_get_cycle_count();
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        hbprobe_la_prle_pair_record_t *rec = &records[pair];
        if (!rec->ok || rec->encoded_len == 0U ||
            off + HBPROBE_LA_CHANNEL_HEADER_SIZE + rec->encoded_len > capacity) {
            return false;
        }
        if (rec->encoding != HBPROBE_LA_ENCODING_WORD_RLE &&
            rec->encoding != HBPROBE_LA_ENCODING_RAW) {
            return false;
        }

        hbprobe_la_write_channel_header_ex(dst + off, (uint8_t)pair,
                                           rec->encoding,
                                           rec->initial_level,
                                           rec->aux,
                                           rec->encoded_len, rec->run_count);
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;
        hbprobe_la_prle_profile_add(&s_prle_profile_compact_memmove_count, 1U);
        hbprobe_la_prle_profile_add(&s_prle_profile_compact_memmove_bytes,
                                    rec->encoded_len);
        memmove(dst + off, dst + rec->payload_off, rec->encoded_len);
        off += rec->encoded_len;
        if (rec->encoding == HBPROBE_LA_ENCODING_WORD_RLE) {
            rle_mask |= (1UL << pair);
        } else {
            raw_mask |= (1UL << pair);
        }
    }

    hbprobe_la_prle_write_pair_frame_header(dst, block->sequence, sample_count,
                                            all_pairs_mask,
                                            (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE),
                                            raw_len, flags);
    hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_FRAME_COMPACT,
                                    esp_cpu_get_cycle_count() - compact_start);
    block->len = off;
    s_prle_info.last_rle_mask = rle_mask;
    s_prle_info.last_raw_mask = raw_mask;
    return true;
}

static bool hbprobe_la_prle_encode_pair_word_rle_frame(const uint8_t *raw,
                                                       uint32_t raw_len,
                                                       hbprobe_la_comp_block_t *block,
                                                       uint32_t active_channels,
                                                       bool entropy_valid,
                                                       uint32_t entropy_raw_force_mask,
                                                       uint32_t pair_encode_extra_cycles)
{
    return hbprobe_la_prle_encode_pair_word_rle_frame_with_capacity(
        raw, raw_len, block, s_prle_frame_bytes, active_channels, entropy_valid,
        entropy_raw_force_mask, pair_encode_extra_cycles);
}

static HBPROBE_LA_PRLE_HOT_ATTR bool hbprobe_la_prle_encode_pair_word_rle_frame_direct(
    const uint8_t *raw, uint32_t raw_len, uint8_t *dst, uint32_t capacity,
    uint32_t sequence, uint32_t active_channels, bool entropy_valid,
    uint32_t entropy_raw_force_mask, uint32_t *frame_len,
    uint32_t *rle_mask_out, uint32_t *raw_mask_out, uint32_t *sample_count_out)
{
    if (frame_len != NULL) {
        *frame_len = 0U;
    }
    if (rle_mask_out != NULL) {
        *rle_mask_out = 0U;
    }
    if (raw_mask_out != NULL) {
        *raw_mask_out = 0U;
    }
    if (sample_count_out != NULL) {
        *sample_count_out = 0U;
    }
    if (raw == NULL || dst == NULL ||
        !hbprobe_la_prle_pair_layout_info(raw_len, active_channels, NULL, NULL,
                                          NULL, NULL)) {
        return false;
    }

    uint32_t group_count = 0U;
    uint32_t sample_count = 0U;
    uint32_t active_pairs = 0U;
    uint32_t all_pairs_mask = 0U;
    if (!hbprobe_la_prle_pair_layout_info(raw_len, active_channels, &group_count,
                                          &sample_count, &active_pairs,
                                          &all_pairs_mask) ||
        active_pairs == 0U ||
        capacity < HBPROBE_LA_FRAME_HEADER_SIZE) {
        return false;
    }

    uint32_t entropy_only_raw_mask = entropy_raw_force_mask;
    if (s_prle_requested_force_group_raw_validation != 0U) {
        entropy_only_raw_mask = all_pairs_mask;
    } else if (!entropy_valid) {
        entropy_only_raw_mask =
            hbprobe_la_prle_entropy_force_mask(raw, group_count, active_pairs);
    }
    entropy_raw_force_mask =
        hbprobe_la_prle_apply_user_raw_mask(active_pairs, entropy_only_raw_mask) &
        all_pairs_mask;

    if (entropy_raw_force_mask == all_pairs_mask) {
        if (capacity < HBPROBE_LA_FRAME_HEADER_SIZE + raw_len) {
            return false;
        }
        hbprobe_la_prle_write_pair_frame_header(
            dst, sequence, sample_count, all_pairs_mask, raw_len, raw_len,
            HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT |
            HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S);
        hbprobe_la_prle_cache_sample_t cache_start = { 0 };
        const bool cache_sample =
            hbprobe_la_prle_cache_begin(&cache_start);
        memcpy(dst + HBPROBE_LA_FRAME_HEADER_SIZE, raw, raw_len);
        if (cache_sample) {
            hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_GROUP_RAW_APPEND,
                                      &cache_start);
        }
        if (frame_len != NULL) {
            *frame_len = HBPROBE_LA_FRAME_HEADER_SIZE + raw_len;
        }
        if (raw_mask_out != NULL) {
            *raw_mask_out = all_pairs_mask;
        }
        if (sample_count_out != NULL) {
            *sample_count_out = sample_count;
        }
        hbprobe_la_prle_profile_add(&s_prle_profile_group_raw_fast_count, 1U);
        return true;
    }

    uint32_t rle_mask = 0U;
    uint32_t raw_mask = 0U;
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        const uint32_t raw_pair = hbprobe_la_prle_direct_raw_pair(pair);
        if (off + HBPROBE_LA_CHANNEL_HEADER_SIZE > capacity) {
            return false;
        }
        uint8_t *channel_header = dst + off;
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;

        bool use_raw = (entropy_raw_force_mask & (1UL << pair)) != 0U;
        bool rle_ok = false;
        bool aborted = false;
        size_t encoded_len = 0U;
        uint8_t initial_level = 0U;
        uint32_t run_count = 0U;
        if (!use_raw) {
            const uint32_t rle_start = esp_cpu_get_cycle_count();
            hbprobe_la_prle_cache_sample_t cache_start = { 0 };
            const bool cache_sample =
                hbprobe_la_prle_cache_begin(&cache_start);
            rle_ok = hbprobe_la_word_rle_emit_16x4_pair_u64(
                raw, group_count, raw_pair, dst + off, capacity - off,
                &encoded_len, &initial_level, &run_count, &aborted);
            hbprobe_la_prle_hot_note_cycles(
                HBPROBE_LA_PRLE_HOT_PAIR_RLE_EMIT,
                esp_cpu_get_cycle_count() - rle_start);
            if (cache_sample) {
                hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_RLE_EMIT,
                                          &cache_start);
            }
            hbprobe_la_prle_profile_add(&s_prle_profile_pair_rle_emit_count, 1U);
            if (!rle_ok || aborted || encoded_len >= group_count) {
                hbprobe_la_prle_profile_add(&s_prle_profile_pair_rle_abort_count, 1U);
                use_raw = true;
            }
        }
        if (use_raw) {
            const uint32_t raw_start = esp_cpu_get_cycle_count();
            hbprobe_la_prle_cache_sample_t cache_start = { 0 };
            const bool cache_sample =
                hbprobe_la_prle_cache_begin(&cache_start);
            encoded_len = 0U;
            run_count = 0U;
            if (!hbprobe_la_prle_emit_16x4_pair_raw(raw, group_count, raw_pair,
                                                    dst + off, capacity - off,
                                                    &encoded_len,
                                                    &initial_level)) {
                if (cache_sample) {
                    hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_RAW_EMIT,
                                              &cache_start);
                }
                return false;
            }
            hbprobe_la_prle_hot_note_cycles(
                HBPROBE_LA_PRLE_HOT_PAIR_RAW_EMIT,
                esp_cpu_get_cycle_count() - raw_start);
            if (cache_sample) {
                hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_RAW_EMIT,
                                          &cache_start);
            }
            hbprobe_la_prle_profile_add(&s_prle_profile_pair_raw_emit_count, 1U);
            if ((entropy_raw_force_mask & (1UL << pair)) != 0U) {
                hbprobe_la_prle_profile_add(&s_prle_profile_pair_raw_entropy_count, 1U);
            }
            hbprobe_la_write_channel_header_ex(channel_header, (uint8_t)pair,
                                               HBPROBE_LA_ENCODING_RAW,
                                               initial_level, 0U,
                                               (uint32_t)encoded_len, 0U);
            raw_mask |= (1UL << pair);
        } else {
            hbprobe_la_write_channel_header_ex(channel_header, (uint8_t)pair,
                                               HBPROBE_LA_ENCODING_WORD_RLE,
                                               initial_level,
                                               HBPROBE_LA_WORD_RLE_UNIT_BYTES,
                                               (uint32_t)encoded_len,
                                               run_count);
            rle_mask |= (1UL << pair);
        }
        if (encoded_len == 0U || encoded_len > capacity - off) {
            return false;
        }
        off += encoded_len;
    }

    hbprobe_la_prle_write_pair_frame_header(
        dst, sequence, sample_count, all_pairs_mask,
        (uint32_t)(off - HBPROBE_LA_FRAME_HEADER_SIZE), raw_len,
        HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT);
    if (frame_len != NULL) {
        *frame_len = (uint32_t)off;
    }
    if (rle_mask_out != NULL) {
        *rle_mask_out = rle_mask;
    }
    if (raw_mask_out != NULL) {
        *raw_mask_out = raw_mask;
    }
    if (sample_count_out != NULL) {
        *sample_count_out = sample_count;
    }
    return true;
}

static bool hbprobe_la_prle_encode_pair_word_rle_frame_exact(
    const uint8_t *raw, uint32_t raw_len, hbprobe_la_comp_block_t *block,
    uint32_t active_channels, bool entropy_valid,
    uint32_t entropy_raw_force_mask, uint32_t *plan_us, uint32_t *emit_us)
{
    if (plan_us != NULL) {
        *plan_us = 0U;
    }
    if (emit_us != NULL) {
        *emit_us = 0U;
    }
    if (raw == NULL || block == NULL || block->data == NULL ||
        !hbprobe_la_prle_pair_layout_info(raw_len, active_channels, NULL, NULL,
                                          NULL, NULL)) {
        return false;
    }

    uint32_t group_count = 0U;
    uint32_t sample_count = 0U;
    uint32_t active_pairs = 0U;
    uint32_t all_pairs_mask = 0U;
    if (!hbprobe_la_prle_pair_layout_info(raw_len, active_channels, &group_count,
                                          &sample_count, &active_pairs,
                                          &all_pairs_mask)) {
        return false;
    }

    uint8_t *dst = block->data;
    const size_t capacity = s_prle_frame_bytes;
    if (capacity < HBPROBE_LA_FRAME_HEADER_SIZE || active_pairs == 0U ||
        active_pairs > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        return false;
    }

    hbprobe_la_prle_pair_record_t records[HBPROBE_LA_CHANNEL_COUNT / 2U];
    memset(records, 0, sizeof(records));
    uint32_t rle_mask = 0U;
    uint32_t raw_mask = 0U;
    uint32_t payload_len = 0U;
    const uint32_t plan_start = esp_cpu_get_cycle_count();

    uint32_t entropy_only_raw_mask = entropy_raw_force_mask;
    if (s_prle_requested_force_group_raw_validation != 0U) {
        entropy_only_raw_mask = all_pairs_mask;
    } else if (!entropy_valid) {
        entropy_only_raw_mask =
            hbprobe_la_prle_entropy_force_mask(raw, group_count, active_pairs);
    }
    entropy_raw_force_mask =
        hbprobe_la_prle_apply_user_raw_mask(active_pairs, entropy_only_raw_mask) &
        all_pairs_mask;
    if (entropy_raw_force_mask == all_pairs_mask) {
        bool ok = hbprobe_la_prle_encode_group_raw_frame(raw, raw_len, block,
                                                         sample_count,
                                                         all_pairs_mask);
        if (plan_us != NULL) {
            *plan_us = hbprobe_la_prle_hot_cycles_to_us(
                esp_cpu_get_cycle_count() - plan_start, esp_clk_cpu_freq());
        }
        if (emit_us != NULL) {
            *emit_us = 0U;
        }
        return ok;
    }

    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        hbprobe_la_prle_pair_record_t *rec = &records[pair];
        const uint32_t raw_pair = hbprobe_la_prle_direct_raw_pair(pair);
        bool use_raw = (entropy_raw_force_mask & (1UL << pair)) != 0U;
        size_t encoded_len = 0U;
        uint8_t initial_level = 0U;
        uint32_t run_count = 0U;
        bool aborted = false;

        if (!use_raw) {
            if (!hbprobe_la_prle_measure_16x4_pair_u64(
                    raw, group_count, raw_pair, &encoded_len,
                    &initial_level, &run_count, &aborted) ||
                aborted || encoded_len >= group_count) {
                use_raw = true;
            }
        }
        if (use_raw) {
            encoded_len = group_count;
            run_count = 0U;
            initial_level = raw[raw_pair] & 1U;
            rec->encoding = HBPROBE_LA_ENCODING_RAW;
            rec->aux = 0U;
            raw_mask |= (1UL << pair);
        } else {
            rec->encoding = HBPROBE_LA_ENCODING_WORD_RLE;
            rec->aux = HBPROBE_LA_WORD_RLE_UNIT_BYTES;
            rle_mask |= (1UL << pair);
        }
        if (encoded_len == 0U ||
            encoded_len > UINT32_MAX - payload_len -
            HBPROBE_LA_CHANNEL_HEADER_SIZE) {
            return false;
        }
        rec->encoded_len = (uint32_t)encoded_len;
        rec->initial_level = initial_level;
        rec->run_count = run_count;
        rec->ok = true;
        payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + rec->encoded_len;
    }

    if (payload_len > UINT32_MAX - HBPROBE_LA_FRAME_HEADER_SIZE ||
        HBPROBE_LA_FRAME_HEADER_SIZE + payload_len > capacity) {
        return false;
    }

    const uint32_t plan_cycles = esp_cpu_get_cycle_count() - plan_start;
    const uint32_t emit_start = esp_cpu_get_cycle_count();
    hbprobe_la_prle_write_pair_frame_header(dst, block->sequence, sample_count,
                                            all_pairs_mask, payload_len,
                                            raw_len,
                                            HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT);
    size_t off = HBPROBE_LA_FRAME_HEADER_SIZE;
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        const hbprobe_la_prle_pair_record_t *rec = &records[pair];
        const uint32_t raw_pair = hbprobe_la_prle_direct_raw_pair(pair);
        if (!rec->ok ||
            off + HBPROBE_LA_CHANNEL_HEADER_SIZE + rec->encoded_len > capacity) {
            return false;
        }
        hbprobe_la_write_channel_header_ex(dst + off, (uint8_t)pair,
                                           rec->encoding,
                                           rec->initial_level,
                                           rec->aux,
                                           rec->encoded_len,
                                           rec->run_count);
        off += HBPROBE_LA_CHANNEL_HEADER_SIZE;
        size_t actual_len = 0U;
        uint8_t actual_initial = 0U;
        if (rec->encoding == HBPROBE_LA_ENCODING_RAW) {
            if (!hbprobe_la_prle_emit_16x4_pair_raw(raw, group_count, raw_pair,
                                                    dst + off,
                                                    capacity - off,
                                                    &actual_len,
                                                    &actual_initial)) {
                return false;
            }
            if (actual_initial != rec->initial_level) {
                return false;
            }
        } else {
            uint32_t actual_runs = 0U;
            bool aborted = false;
            if (!hbprobe_la_word_rle_emit_16x4_pair_u64(
                    raw, group_count, raw_pair, dst + off, capacity - off,
                    &actual_len, &actual_initial, &actual_runs, &aborted) ||
                aborted || actual_runs != rec->run_count ||
                actual_initial != rec->initial_level) {
                return false;
            }
        }
        if (actual_len != rec->encoded_len) {
            return false;
        }
        off += rec->encoded_len;
    }

    block->len = off;
    s_prle_info.last_rle_mask = rle_mask;
    s_prle_info.last_raw_mask = raw_mask;
    if (plan_us != NULL) {
        *plan_us = hbprobe_la_prle_hot_cycles_to_us(plan_cycles,
                                                    esp_clk_cpu_freq());
    }
    if (emit_us != NULL) {
        *emit_us = hbprobe_la_prle_hot_cycles_to_us(
            esp_cpu_get_cycle_count() - emit_start, esp_clk_cpu_freq());
    }
    return true;
}

static esp_err_t hbprobe_la_word_rle_prod_encode_range(hbprobe_la_word_rle_prod_ctx_t *ctx)
{
    if (ctx == NULL || ctx->raw == NULL || ctx->records == NULL || ctx->dst == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint32_t raw_channel_len = (ctx->group_count + 1U) / 2U;
    uint32_t pair_end = ctx->pair_end;
    if (pair_end > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        pair_end = HBPROBE_LA_CHANNEL_COUNT / 2U;
    }
    for (uint32_t pair = ctx->pair_begin; pair < pair_end; pair++) {
        for (uint32_t lane = 0; lane < 2U; lane++) {
            const uint32_t ch = pair * 2U + lane;
            if ((ctx->channel_mask & (1UL << ch)) == 0U) {
                continue;
            }
            hbprobe_la_word_rle_channel_record_t *rec = &ctx->records[ch];
            size_t encoded_len = 0;
            uint8_t initial_level = 0;
            uint32_t run_count = 0;
            bool ok = hbprobe_la_word_rle_emit_16x4_channel_u64(
                ctx->raw, ctx->group_count, ch, ctx->dst + rec->payload_off,
                rec->payload_capacity, &encoded_len, &initial_level, &run_count);
            if (ok && encoded_len < raw_channel_len) {
                rec->encoding = HBPROBE_LA_ENCODING_WORD_RLE;
                rec->initial_level = initial_level;
                rec->encoded_len = (uint32_t)encoded_len;
                rec->run_count = run_count;
                rec->fallback_raw = false;
                rec->ok = true;
                continue;
            }

            size_t raw_len = 0;
            ok = hbprobe_la_pack_raw_channel_fast(ctx->raw, ctx->group_count, ch,
                                                  ctx->dst + rec->payload_off,
                                                  rec->payload_capacity, &raw_len,
                                                  &initial_level);
            if (!ok) {
                rec->ok = false;
                return ESP_ERR_INVALID_SIZE;
            }
            rec->encoding = HBPROBE_LA_ENCODING_RAW;
            rec->initial_level = initial_level;
            rec->encoded_len = (uint32_t)raw_len;
            rec->run_count = 0;
            rec->fallback_raw = true;
            rec->ok = true;
        }
    }
    return ESP_OK;
}

static void hbprobe_la_word_rle_prod_worker(void *arg)
{
    hbprobe_la_word_rle_prod_ctx_t *ctx = (hbprobe_la_word_rle_prod_ctx_t *)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (ctx->stop) {
            if (ctx->owner != NULL) {
                xTaskNotifyGive(ctx->owner);
            }
            vTaskDelete(NULL);
        }
        ctx->result = hbprobe_la_word_rle_prod_encode_range(ctx);
        xTaskNotifyGive(ctx->owner);
    }
}

static bool hbprobe_la_word_rle_ensure_prod_workers(void)
{
    if (s_word_rle_prod_worker0 != NULL && s_word_rle_prod_worker1 != NULL) {
        return true;
    }
    if (s_word_rle_prod_worker0 != NULL) {
        vTaskDelete(s_word_rle_prod_worker0);
        s_word_rle_prod_worker0 = NULL;
    }
    if (s_word_rle_prod_worker1 != NULL) {
        vTaskDelete(s_word_rle_prod_worker1);
        s_word_rle_prod_worker1 = NULL;
    }

    s_word_rle_prod_ctx0.stop = false;
    s_word_rle_prod_ctx0.owner = NULL;
    s_word_rle_prod_ctx1.stop = false;
    s_word_rle_prod_ctx1.owner = NULL;

    BaseType_t ok0 = xTaskCreatePinnedToCore(hbprobe_la_word_rle_prod_worker,
                                             "la_wrle0", 3072,
                                             &s_word_rle_prod_ctx0, 8,
                                             &s_word_rle_prod_worker0, 0);
    BaseType_t ok1 = xTaskCreatePinnedToCore(hbprobe_la_word_rle_prod_worker,
                                             "la_wrle1", 3072,
                                             &s_word_rle_prod_ctx1, 8,
                                             &s_word_rle_prod_worker1, 1);
    if (ok0 == pdPASS && ok1 == pdPASS) {
        return true;
    }

    if (s_word_rle_prod_worker0 != NULL) {
        vTaskDelete(s_word_rle_prod_worker0);
        s_word_rle_prod_worker0 = NULL;
    }
    if (s_word_rle_prod_worker1 != NULL) {
        vTaskDelete(s_word_rle_prod_worker1);
        s_word_rle_prod_worker1 = NULL;
    }
    return false;
}

static void hbprobe_la_word_rle_destroy_prod_workers(void)
{
    if (s_word_rle_prod_busy) {
        s_counters.word_rle_worker_timeout_count++;
        return;
    }
    if (s_word_rle_prod_worker0 != NULL) {
        vTaskDelete(s_word_rle_prod_worker0);
        s_word_rle_prod_worker0 = NULL;
    }
    if (s_word_rle_prod_worker1 != NULL) {
        vTaskDelete(s_word_rle_prod_worker1);
        s_word_rle_prod_worker1 = NULL;
    }
    memset(&s_word_rle_prod_ctx0, 0, sizeof(s_word_rle_prod_ctx0));
    memset(&s_word_rle_prod_ctx1, 0, sizeof(s_word_rle_prod_ctx1));
}

static void hbprobe_la_word_rle_scan_16x4_group_words(
    const uint8_t *raw, uint32_t group_count, uint32_t word_bits,
    uint32_t active_channels, hbprobe_la_word_rle_channel_stats_t *stats);

static HBPROBE_LA_HOT_ATTR uint32_t hbprobe_la_word_rle_estimate_16x4_u64_mask(
    const uint8_t *raw, uint32_t group_count, uint32_t active_channels)
{
    if (active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    uint32_t sample_groups = HBPROBE_LA_WORD_RLE_ENTROPY_SAMPLE_WORDS * 16U;
    if (sample_groups > group_count) {
        sample_groups = group_count;
    }
    sample_groups &= ~15U;
    if (sample_groups == 0U) {
        return active_channels >= HBPROBE_LA_CHANNEL_COUNT ?
            HBPROBE_LA_DEFAULT_CHANNEL_MASK : ((1UL << active_channels) - 1UL);
    }

    hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT];
    memset(stats, 0, sizeof(stats));
    for (uint32_t ch = 0; ch < active_channels; ch++) {
        stats[ch].word_bytes = 8U;
    }
    hbprobe_la_word_rle_scan_16x4_group_words(raw, sample_groups, 64U,
                                              active_channels, stats);
    for (uint32_t ch = 0; ch < active_channels; ch++) {
        hbprobe_la_word_rle_finalize(&stats[ch]);
    }

    const uint32_t sample_words = sample_groups / 16U;
    const uint32_t raw_threshold = (sample_words * 3U + 3U) / 4U;
    uint32_t rle_mask = 0U;
    for (uint32_t ch = 0; ch < active_channels; ch++) {
        if (stats[ch].run_count <= raw_threshold) {
            rle_mask |= (1UL << ch);
        }
    }
    return rle_mask;
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_16x4_group_words(
    const uint8_t *raw, uint32_t group_count, uint32_t word_bits,
    uint32_t active_channels, hbprobe_la_word_rle_channel_stats_t *stats)
{
    if (active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    const uint32_t groups_per_word = word_bits / 4U;
    if (groups_per_word == 0U) {
        return;
    }
    const uint32_t word_count = group_count / groups_per_word;
    const uint32_t active_pairs = (active_channels + 1U) / 2U;
    const uint64_t all_one_mask = word_bits == 64U ?
        UINT64_MAX : ((1ULL << word_bits) - 1ULL);

    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        hbprobe_la_word_rle_channel_stats_t *even_stats = &stats[pair * 2U];
        hbprobe_la_word_rle_channel_stats_t *odd_stats = even_stats + 1;
        const bool have_odd = (pair * 2U + 1U) < active_channels;
        for (uint32_t word = 0; word < word_count; word++) {
            const uint8_t *src = raw + word * groups_per_word * 8U + pair;
            uint64_t even = 0;
            uint64_t odd = 0;
            for (uint32_t group = 0; group < groups_per_word; group++) {
                const uint8_t b = src[group * 8U];
                const uint32_t shift = group * 4U;
                even |= (uint64_t)(b & 0x0FU) << shift;
                odd |= (uint64_t)(b >> 4U) << shift;
            }
            hbprobe_la_word_rle_feed(even_stats, even, all_one_mask);
            if (have_odd) {
                hbprobe_la_word_rle_feed(odd_stats, odd, all_one_mask);
            }
        }
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_16x4_pair_words(
    const uint8_t *raw, uint32_t group_count, uint32_t word_bits,
    uint32_t active_pairs, uint32_t pair_mask,
    hbprobe_la_word_rle_channel_stats_t *stats)
{
    if (active_pairs > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        active_pairs = HBPROBE_LA_CHANNEL_COUNT / 2U;
    }
    const uint32_t groups_per_word = word_bits / 8U;
    if (groups_per_word == 0U) {
        return;
    }
    const uint32_t word_count = group_count / groups_per_word;
    const uint64_t all_one_mask = word_bits == 64U ?
        UINT64_MAX : ((1ULL << word_bits) - 1ULL);

    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        if ((pair_mask & (1UL << pair)) == 0U) {
            continue;
        }
        hbprobe_la_word_rle_channel_stats_t *pair_stats = &stats[pair];
        for (uint32_t word = 0; word < word_count; word++) {
            const uint8_t *src = raw + word * groups_per_word * 8U + pair;
            uint64_t value = 0;
            for (uint32_t group = 0; group < groups_per_word; group++) {
                value |= (uint64_t)src[group * 8U] << (group * 8U);
            }
            hbprobe_la_word_rle_feed(pair_stats, value, all_one_mask);
        }
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_16x4_pair_u64_fast_range(
    const uint8_t *raw, uint32_t group_count, uint32_t pair_begin, uint32_t pair_end,
    uint32_t pair_mask, hbprobe_la_word_rle_channel_stats_t *stats)
{
    const uint32_t word_count = group_count / 8U;
    if (pair_end > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        pair_end = HBPROBE_LA_CHANNEL_COUNT / 2U;
    }
    if (pair_begin >= pair_end) {
        return;
    }

    for (uint32_t word = 0; word < word_count; word++) {
        const uint8_t *base = raw + word * 64U;
        for (uint32_t pair = pair_begin; pair < pair_end; pair++) {
            if ((pair_mask & (1UL << pair)) == 0U) {
                continue;
            }
            const uint8_t *p = base + pair;
            const uint64_t value =
                (uint64_t)p[0U] |
                ((uint64_t)p[8U] << 8U) |
                ((uint64_t)p[16U] << 16U) |
                ((uint64_t)p[24U] << 24U) |
                ((uint64_t)p[32U] << 32U) |
                ((uint64_t)p[40U] << 40U) |
                ((uint64_t)p[48U] << 48U) |
                ((uint64_t)p[56U] << 56U);
            hbprobe_la_word_rle_feed(&stats[pair], value, UINT64_MAX);
        }
    }
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_scan_16x4_quad_u64_fast_range(
    const uint8_t *raw, uint32_t group_count, uint32_t quad_begin, uint32_t quad_end,
    uint32_t quad_mask, hbprobe_la_word_rle_channel_stats_t *stats)
{
    const uint32_t word_count = group_count / 4U;
    if (quad_end > HBPROBE_LA_CHANNEL_COUNT / 4U) {
        quad_end = HBPROBE_LA_CHANNEL_COUNT / 4U;
    }
    if (quad_begin >= quad_end) {
        return;
    }

    for (uint32_t word = 0; word < word_count; word++) {
        const uint8_t *base = raw + word * 32U;
        for (uint32_t quad = quad_begin; quad < quad_end; quad++) {
            if ((quad_mask & (1UL << quad)) == 0U) {
                continue;
            }
            const uint32_t pair0 = quad * 2U;
            const uint32_t pair1 = pair0 + 1U;
            const uint8_t *g0 = base;
            const uint8_t *g1 = base + 8U;
            const uint8_t *g2 = base + 16U;
            const uint8_t *g3 = base + 24U;
            const uint64_t u0 =
                (uint64_t)g0[pair0] | ((uint64_t)g0[pair1] << 8U);
            const uint64_t u1 =
                (uint64_t)g1[pair0] | ((uint64_t)g1[pair1] << 8U);
            const uint64_t u2 =
                (uint64_t)g2[pair0] | ((uint64_t)g2[pair1] << 8U);
            const uint64_t u3 =
                (uint64_t)g3[pair0] | ((uint64_t)g3[pair1] << 8U);
            const uint64_t value =
                u0 | (u1 << 16U) | (u2 << 32U) | (u3 << 48U);
            hbprobe_la_word_rle_feed(&stats[quad], value, UINT64_MAX);
        }
    }
}

static HBPROBE_LA_HOT_ATTR uint32_t hbprobe_la_word_rle_estimate_16x4_pair_u64_mask(
    const uint8_t *raw, uint32_t group_count, uint32_t active_pairs)
{
    if (active_pairs > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        active_pairs = HBPROBE_LA_CHANNEL_COUNT / 2U;
    }
    uint32_t sample_groups = HBPROBE_LA_WORD_RLE_ENTROPY_SAMPLE_WORDS * 8U;
    if (sample_groups > group_count) {
        sample_groups = group_count;
    }
    sample_groups &= ~7U;
    if (sample_groups == 0U) {
        return active_pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
            0xFFU : ((1UL << active_pairs) - 1UL);
    }

    hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT / 2U];
    memset(stats, 0, sizeof(stats));
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        stats[pair].word_bytes = 8U;
    }
    const uint32_t all_pairs_mask = active_pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
        0xFFU : ((1UL << active_pairs) - 1UL);
    hbprobe_la_word_rle_scan_16x4_pair_words(raw, sample_groups, 64U,
                                             active_pairs, all_pairs_mask, stats);
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        hbprobe_la_word_rle_finalize(&stats[pair]);
    }

    const uint32_t sample_words = sample_groups / 8U;
    const uint32_t raw_threshold = (sample_words * 3U + 3U) / 4U;
    uint32_t rle_mask = 0U;
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        if (stats[pair].run_count <= raw_threshold) {
            rle_mask |= (1UL << pair);
        }
    }
    return rle_mask;
}

static HBPROBE_LA_HOT_ATTR uint32_t hbprobe_la_word_rle_estimate_16x4_quad_u64_mask(
    const uint8_t *raw, uint32_t group_count, uint32_t active_quads)
{
    if (active_quads > HBPROBE_LA_CHANNEL_COUNT / 4U) {
        active_quads = HBPROBE_LA_CHANNEL_COUNT / 4U;
    }
    uint32_t sample_groups = HBPROBE_LA_WORD_RLE_ENTROPY_SAMPLE_WORDS * 4U;
    if (sample_groups > group_count) {
        sample_groups = group_count;
    }
    sample_groups &= ~3U;
    if (sample_groups == 0U) {
        return active_quads >= HBPROBE_LA_CHANNEL_COUNT / 4U ?
            0x0FU : ((1UL << active_quads) - 1UL);
    }

    hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT / 4U];
    memset(stats, 0, sizeof(stats));
    for (uint32_t quad = 0; quad < active_quads; quad++) {
        stats[quad].word_bytes = 8U;
    }
    const uint32_t all_quads_mask = active_quads >= HBPROBE_LA_CHANNEL_COUNT / 4U ?
        0x0FU : ((1UL << active_quads) - 1UL);
    hbprobe_la_word_rle_scan_16x4_quad_u64_fast_range(
        raw, sample_groups, 0U, active_quads, all_quads_mask, stats);
    for (uint32_t quad = 0; quad < active_quads; quad++) {
        hbprobe_la_word_rle_finalize(&stats[quad]);
    }

    const uint32_t sample_words = sample_groups / 4U;
    const uint32_t raw_threshold = (sample_words * 3U + 3U) / 4U;
    uint32_t rle_mask = 0U;
    for (uint32_t quad = 0; quad < active_quads; quad++) {
        if (stats[quad].run_count <= raw_threshold) {
            rle_mask |= (1UL << quad);
        }
    }
    return rle_mask;
}

static uint32_t hbprobe_la_word_rle_alignment_bytes(uint32_t layout, uint32_t word_bits)
{
    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
        return 8U * (word_bits / 8U);
    }
    return 8U * (word_bits / 4U);
}

static uint32_t hbprobe_la_word_rle_channel_bytes(uint32_t layout, uint32_t group_count)
{
    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
        return group_count;
    }
    return group_count / 2U;
}

static uint32_t hbprobe_la_rate_u32(uint64_t bytes, uint64_t elapsed_us)
{
    if (elapsed_us == 0ULL) {
        return 0U;
    }
    uint64_t rate = (bytes * 1000000ULL) / elapsed_us;
    return rate > UINT32_MAX ? UINT32_MAX : (uint32_t)rate;
}

typedef struct {
    SemaphoreHandle_t done_sem;
    bool marker_on_done;
} hbprobe_la_dma2d_wait_ctx_t;

typedef struct {
    intptr_t tx_desc_base_addr;
    intptr_t rx_desc_base_addr;
    dma2d_transfer_ability_t ability;
    hbprobe_la_dma2d_wait_ctx_t *wait_ctx;
} hbprobe_la_dma2d_m2m_config_t;

typedef struct hbprobe_la_dma2d_transaction {
    hbprobe_la_dma2d_m2m_config_t config;
    dma2d_trans_config_t transaction;
    uint8_t transaction_placeholder[];
} hbprobe_la_dma2d_transaction_t;

static hbprobe_la_dma2d_transaction_t *s_prle_dma2d_transaction;
static SemaphoreHandle_t s_prle_dma2d_done_sem;
static hbprobe_la_dma2d_transaction_t *s_prle_worker_dma2d_transaction
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];
static hbprobe_la_dma2d_wait_ctx_t s_prle_worker_dma2d_wait_ctx
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];
static SemaphoreHandle_t s_prle_worker_dma2d_done_sem
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];
static uint8_t *s_prle_worker_dma2d_tx_desc
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];
static uint8_t *s_prle_worker_dma2d_rx_desc
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];
static bool s_prle_worker_dma2d_inflight
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];
static uint32_t s_prle_worker_dma2d_stage_idx
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT] = {
        { UINT32_MAX, UINT32_MAX },
        { UINT32_MAX, UINT32_MAX },
};
static int64_t s_prle_worker_dma2d_start_us
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];
static uint32_t s_prle_worker_dma2d_len
    [HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT][HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT];

static bool IRAM_ATTR hbprobe_la_dma2d_done_cb(dma2d_channel_handle_t dma2d_chan,
                                               dma2d_event_data_t *event_data,
                                               void *user_data)
{
    (void)dma2d_chan;
    (void)event_data;
    hbprobe_la_dma2d_transaction_t *transaction =
        (hbprobe_la_dma2d_transaction_t *)user_data;
    BaseType_t hp_task_woken = pdFALSE;
    if (transaction != NULL && transaction->config.wait_ctx != NULL &&
        transaction->config.wait_ctx->done_sem != NULL) {
        if (transaction->config.wait_ctx->marker_on_done) {
            hbprobe_la_dma_marker_end();
        }
        xSemaphoreGiveFromISR(transaction->config.wait_ctx->done_sem,
                              &hp_task_woken);
    }
    return hp_task_woken == pdTRUE;
}

static bool hbprobe_la_dma2d_on_picked(uint32_t channel_num,
                                       const dma2d_trans_channel_info_t *dma2d_chans,
                                       void *user_config)
{
    if (channel_num != 2U || dma2d_chans == NULL || user_config == NULL) {
        return false;
    }

    hbprobe_la_dma2d_transaction_t *transaction =
        (hbprobe_la_dma2d_transaction_t *)user_config;
    dma2d_channel_handle_t tx_chan = NULL;
    dma2d_channel_handle_t rx_chan = NULL;
    for (uint32_t i = 0; i < channel_num; i++) {
        if (dma2d_chans[i].dir == DMA2D_CHANNEL_DIRECTION_TX) {
            tx_chan = dma2d_chans[i].chan;
        } else {
            rx_chan = dma2d_chans[i].chan;
        }
    }
    if (tx_chan == NULL || rx_chan == NULL) {
        return false;
    }

    dma2d_trigger_t trigger = {
        .periph = DMA2D_TRIG_PERIPH_M2M,
        .periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_TX,
    };
    (void)dma2d_connect(tx_chan, &trigger);
    trigger.periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_RX;
    (void)dma2d_connect(rx_chan, &trigger);

    (void)dma2d_set_transfer_ability(tx_chan, &transaction->config.ability);
    (void)dma2d_set_transfer_ability(rx_chan, &transaction->config.ability);

    dma2d_rx_event_callbacks_t rx_callbacks = {
        .on_recv_eof = hbprobe_la_dma2d_done_cb,
    };
    (void)dma2d_register_rx_event_callbacks(rx_chan, &rx_callbacks, transaction);
    (void)dma2d_set_desc_addr(tx_chan, transaction->config.tx_desc_base_addr);
    (void)dma2d_set_desc_addr(rx_chan, transaction->config.rx_desc_base_addr);
    (void)dma2d_start(tx_chan);
    (void)dma2d_start(rx_chan);
    return false;
}

static esp_err_t hbprobe_la_dma2d_m2m_blocking(dma2d_pool_handle_t pool,
                                               intptr_t tx_desc_base_addr,
                                               intptr_t rx_desc_base_addr,
                                               const dma2d_transfer_ability_t *ability)
{
    if (pool == NULL || tx_desc_base_addr == 0 || rx_desc_base_addr == 0 ||
        ability == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    hbprobe_la_dma2d_transaction_t *transaction =
        heap_caps_calloc(1, sizeof(*transaction) + SIZEOF_DMA2D_TRANS_T,
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (transaction == NULL) {
        return ESP_ERR_NO_MEM;
    }

    hbprobe_la_dma2d_wait_ctx_t wait_ctx = {
        .done_sem = xSemaphoreCreateBinary(),
    };
    if (wait_ctx.done_sem == NULL) {
        heap_caps_free(transaction);
        return ESP_ERR_NO_MEM;
    }

    transaction->config.tx_desc_base_addr = tx_desc_base_addr;
    transaction->config.rx_desc_base_addr = rx_desc_base_addr;
    transaction->config.ability = *ability;
    transaction->config.wait_ctx = &wait_ctx;
    transaction->transaction = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .on_job_picked = hbprobe_la_dma2d_on_picked,
        .user_config = transaction,
    };

    esp_err_t ret = dma2d_enqueue(pool, &transaction->transaction,
                                  (dma2d_trans_t *)transaction->transaction_placeholder);
    if (ret == ESP_OK &&
        xSemaphoreTake(wait_ctx.done_sem, pdMS_TO_TICKS(2000)) != pdTRUE) {
        bool need_yield = false;
        (void)dma2d_force_end((dma2d_trans_t *)transaction->transaction_placeholder,
                              &need_yield);
        ret = ESP_ERR_TIMEOUT;
    }

    vSemaphoreDelete(wait_ctx.done_sem);
    heap_caps_free(transaction);
    return ret;
}

static esp_err_t hbprobe_la_dma2d_m2m_blocking_prepared(
    dma2d_pool_handle_t pool,
    intptr_t tx_desc_base_addr,
    intptr_t rx_desc_base_addr,
    const dma2d_transfer_ability_t *ability,
    hbprobe_la_dma2d_transaction_t *transaction,
    SemaphoreHandle_t done_sem)
{
    if (pool == NULL || tx_desc_base_addr == 0 || rx_desc_base_addr == 0 ||
        ability == NULL || transaction == NULL || done_sem == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    while (xSemaphoreTake(done_sem, 0) == pdTRUE) {
    }
    memset(transaction, 0, sizeof(*transaction) + SIZEOF_DMA2D_TRANS_T);

    hbprobe_la_dma2d_wait_ctx_t wait_ctx = {
        .done_sem = done_sem,
    };
    transaction->config.tx_desc_base_addr = tx_desc_base_addr;
    transaction->config.rx_desc_base_addr = rx_desc_base_addr;
    transaction->config.ability = *ability;
    transaction->config.wait_ctx = &wait_ctx;
    transaction->transaction = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .on_job_picked = hbprobe_la_dma2d_on_picked,
        .user_config = transaction,
    };

    esp_err_t ret = dma2d_enqueue(pool, &transaction->transaction,
                                  (dma2d_trans_t *)transaction->transaction_placeholder);
    if (ret == ESP_OK &&
        xSemaphoreTake(done_sem, pdMS_TO_TICKS(2000)) != pdTRUE) {
        bool need_yield = false;
        (void)dma2d_force_end((dma2d_trans_t *)transaction->transaction_placeholder,
                              &need_yield);
        ret = ESP_ERR_TIMEOUT;
    }
    return ret;
}

static esp_err_t hbprobe_la_dma2d_m2m_submit_prepared(
    dma2d_pool_handle_t pool,
    intptr_t tx_desc_base_addr,
    intptr_t rx_desc_base_addr,
    const dma2d_transfer_ability_t *ability,
    hbprobe_la_dma2d_transaction_t *transaction,
    hbprobe_la_dma2d_wait_ctx_t *wait_ctx,
    SemaphoreHandle_t done_sem,
    bool marker_on_done)
{
    if (pool == NULL || tx_desc_base_addr == 0 || rx_desc_base_addr == 0 ||
        ability == NULL || transaction == NULL || wait_ctx == NULL ||
        done_sem == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    while (xSemaphoreTake(done_sem, 0) == pdTRUE) {
    }
    memset(transaction, 0, sizeof(*transaction) + SIZEOF_DMA2D_TRANS_T);
    wait_ctx->done_sem = done_sem;
    wait_ctx->marker_on_done = marker_on_done;
    transaction->config.tx_desc_base_addr = tx_desc_base_addr;
    transaction->config.rx_desc_base_addr = rx_desc_base_addr;
    transaction->config.ability = *ability;
    transaction->config.wait_ctx = wait_ctx;
    transaction->transaction = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .on_job_picked = hbprobe_la_dma2d_on_picked,
        .user_config = transaction,
    };

    return dma2d_enqueue(pool, &transaction->transaction,
                         (dma2d_trans_t *)transaction->transaction_placeholder);
}

static esp_err_t hbprobe_la_dma2d_m2m_wait_prepared(
    hbprobe_la_dma2d_transaction_t *transaction,
    SemaphoreHandle_t done_sem,
    TickType_t timeout_ticks,
    bool force_on_timeout)
{
    if (transaction == NULL || done_sem == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(done_sem, timeout_ticks) == pdTRUE) {
        return ESP_OK;
    }
    if (force_on_timeout) {
        bool need_yield = false;
        (void)dma2d_force_end((dma2d_trans_t *)transaction->transaction_placeholder,
                              &need_yield);
    }
    return ESP_ERR_TIMEOUT;
}

static dma2d_descriptor_t *hbprobe_la_dma2d_desc_at(uint8_t *base, uint32_t index)
{
    return (dma2d_descriptor_t *)(void *)(base + index * HBPROBE_LA_CACHE_LINE_SIZE);
}

static void hbprobe_la_dma2d_init_desc_2d(dma2d_descriptor_t *desc,
                                          dma2d_descriptor_t *next,
                                          void *buffer,
                                          uint32_t ha,
                                          uint32_t va,
                                          uint32_t hb,
                                          uint32_t vb,
                                          uint32_t eof,
                                          uint32_t pbyte,
                                          uint32_t mode,
                                          uint32_t x,
                                          uint32_t y)
{
    memset(desc, 0, sizeof(*desc));
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->suc_eof = eof;
    desc->dma2d_en = 1U;
    desc->err_eof = 0U;
    desc->hb_length = hb;
    desc->vb_size = vb;
    desc->pbyte = pbyte;
    desc->ha_length = ha;
    desc->va_size = va;
    desc->mode = mode;
    desc->x = x;
    desc->y = y;
    desc->buffer = buffer;
    desc->next = next;
}

static void hbprobe_la_dma2d_init_desc_linear(dma2d_descriptor_t *desc,
                                              dma2d_descriptor_t *next,
                                              void *buffer,
                                              uint32_t length,
                                              bool tx_eof)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = length & 0x3FFFU;
    desc->hb_length = length & 0x3FFFU;
    desc->va_size = (length >> 14) & 0x3FFFU;
    desc->ha_length = (length >> 14) & 0x3FFFU;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->suc_eof = tx_eof ? 1U : 0U;
    desc->dma2d_en = 0U;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = buffer;
    desc->next = next;
}

static esp_err_t hbprobe_la_dma2d_copy_linear(dma2d_pool_handle_t pool,
                                              uint8_t *tx_desc_base,
                                              uint8_t *rx_desc_base,
                                              const void *src,
                                              void *dst,
                                              uint32_t len)
{
    if (pool == NULL || tx_desc_base == NULL || rx_desc_base == NULL ||
        src == NULL || dst == NULL || len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    dma2d_descriptor_t *tx = hbprobe_la_dma2d_desc_at(tx_desc_base, 0);
    dma2d_descriptor_t *rx = hbprobe_la_dma2d_desc_at(rx_desc_base, 0);
    hbprobe_la_dma2d_init_desc_linear(tx, NULL, (void *)src, len, true);
    hbprobe_la_dma2d_init_desc_linear(rx, NULL, dst, len, false);

    (void)esp_cache_msync((void *)src, hbprobe_la_cache_sync_len(len),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(dst, hbprobe_la_cache_sync_len(len),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(tx_desc_base, HBPROBE_LA_CACHE_LINE_SIZE,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(rx_desc_base, HBPROBE_LA_CACHE_LINE_SIZE,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    dma2d_transfer_ability_t ability = {
        .desc_burst_en = true,
        .data_burst_length = 128,
        .access_ext_mem = true,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    if (pool == s_prle_dma2d_pool &&
        s_prle_dma2d_transaction != NULL &&
        s_prle_dma2d_done_sem != NULL) {
        return hbprobe_la_dma2d_m2m_blocking_prepared(
            pool, (intptr_t)tx, (intptr_t)rx, &ability,
            s_prle_dma2d_transaction, s_prle_dma2d_done_sem);
    }
    return hbprobe_la_dma2d_m2m_blocking(pool,
                                         (intptr_t)tx,
                                         (intptr_t)rx,
                                         &ability);
}

static esp_err_t hbprobe_la_dma2d_gather_4bpp_columns(dma2d_pool_handle_t pool,
                                                      uint8_t *tx_desc_base,
                                                      uint8_t *rx_desc_base,
                                                      const uint8_t *raw,
                                                      uint8_t *channel_major,
                                                      uint32_t group_count,
                                                      uint32_t active_channels)
{
    if (pool == NULL || tx_desc_base == NULL || rx_desc_base == NULL ||
        raw == NULL || channel_major == NULL || group_count == 0U ||
        active_channels == 0U || active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (group_count > 0x3FFFU || (group_count & 1U) != 0U) {
        return ESP_ERR_INVALID_SIZE;
    }

    const uint32_t channel_bytes = group_count / 2U;
    const uint32_t pbyte = DMA2D_DESCRIPTOR_PBYTE_0B5_PER_PIXEL;
    const uint32_t mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    for (uint32_t ch = 0; ch < active_channels; ch++) {
        dma2d_descriptor_t *tx = hbprobe_la_dma2d_desc_at(tx_desc_base, ch);
        dma2d_descriptor_t *rx = hbprobe_la_dma2d_desc_at(rx_desc_base, ch);
        dma2d_descriptor_t *tx_next = (ch + 1U) < active_channels ?
            hbprobe_la_dma2d_desc_at(tx_desc_base, ch + 1U) : NULL;
        dma2d_descriptor_t *rx_next = (ch + 1U) < active_channels ?
            hbprobe_la_dma2d_desc_at(rx_desc_base, ch + 1U) : NULL;
        const uint32_t eof = (ch + 1U) == active_channels ? 1U : 0U;
        hbprobe_la_dma2d_init_desc_2d(tx, tx_next, (void *)raw,
                                      HBPROBE_LA_CHANNEL_COUNT, group_count,
                                      1U, group_count, eof, pbyte, mode, ch, 0U);
        hbprobe_la_dma2d_init_desc_2d(rx, rx_next,
                                      channel_major + ch * channel_bytes,
                                      1U, group_count, 1U, group_count,
                                      eof, pbyte, mode, 0U, 0U);
    }

    const uint32_t raw_len = group_count * 8U;
    const uint32_t channel_major_bytes = channel_bytes * active_channels;
    esp_cache_msync((void *)raw, raw_len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(channel_major, channel_major_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(tx_desc_base,
                    active_channels * HBPROBE_LA_CACHE_LINE_SIZE,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(rx_desc_base,
                    active_channels * HBPROBE_LA_CACHE_LINE_SIZE,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    dma2d_transfer_ability_t ability = {
        .desc_burst_en = true,
        .data_burst_length = 128,
        .access_ext_mem = false,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    esp_err_t ret = hbprobe_la_dma2d_m2m_blocking(pool,
                                                  (intptr_t)hbprobe_la_dma2d_desc_at(tx_desc_base, 0),
                                                  (intptr_t)hbprobe_la_dma2d_desc_at(rx_desc_base, 0),
                                                  &ability);
    if (ret == ESP_OK) {
        esp_cache_msync(channel_major, channel_major_bytes,
                        ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
    return ret;
}

static esp_err_t hbprobe_la_dma2d_gather_8bpp_pairs(dma2d_pool_handle_t pool,
                                                    uint8_t *tx_desc_base,
                                                    uint8_t *rx_desc_base,
                                                    const uint8_t *raw,
                                                    uint8_t *pair_major,
                                                    uint32_t group_count,
                                                    uint32_t active_channels)
{
    if (pool == NULL || tx_desc_base == NULL || rx_desc_base == NULL ||
        raw == NULL || pair_major == NULL || group_count == 0U ||
        active_channels == 0U || active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (group_count > 0x3FFFU || (group_count & 1U) != 0U) {
        return ESP_ERR_INVALID_SIZE;
    }

    const uint32_t active_pairs = (active_channels + 1U) / 2U;
    const uint32_t pbyte = DMA2D_DESCRIPTOR_PBYTE_1B0_PER_PIXEL;
    const uint32_t mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        dma2d_descriptor_t *tx = hbprobe_la_dma2d_desc_at(tx_desc_base, pair);
        dma2d_descriptor_t *rx = hbprobe_la_dma2d_desc_at(rx_desc_base, pair);
        dma2d_descriptor_t *tx_next = (pair + 1U) < active_pairs ?
            hbprobe_la_dma2d_desc_at(tx_desc_base, pair + 1U) : NULL;
        dma2d_descriptor_t *rx_next = (pair + 1U) < active_pairs ?
            hbprobe_la_dma2d_desc_at(rx_desc_base, pair + 1U) : NULL;
        const uint32_t eof = (pair + 1U) == active_pairs ? 1U : 0U;
        hbprobe_la_dma2d_init_desc_2d(tx, tx_next, (void *)raw,
                                      HBPROBE_LA_CHANNEL_COUNT / 2U, group_count,
                                      1U, group_count, eof, pbyte, mode, pair, 0U);
        hbprobe_la_dma2d_init_desc_2d(rx, rx_next,
                                      pair_major + pair * group_count,
                                      1U, group_count, 1U, group_count,
                                      eof, pbyte, mode, 0U, 0U);
    }

    const uint32_t raw_len = group_count * 8U;
    const uint32_t pair_major_bytes = active_pairs * group_count;
    esp_cache_msync((void *)raw, raw_len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(pair_major, pair_major_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(tx_desc_base,
                    active_pairs * HBPROBE_LA_CACHE_LINE_SIZE,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(rx_desc_base,
                    active_pairs * HBPROBE_LA_CACHE_LINE_SIZE,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    dma2d_transfer_ability_t ability = {
        .desc_burst_en = true,
        .data_burst_length = 128,
        .access_ext_mem = false,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    esp_err_t ret = hbprobe_la_dma2d_m2m_blocking(pool,
                                                  (intptr_t)hbprobe_la_dma2d_desc_at(tx_desc_base, 0),
                                                  (intptr_t)hbprobe_la_dma2d_desc_at(rx_desc_base, 0),
                                                  &ability);
    if (ret == ESP_OK) {
        esp_cache_msync(pair_major, pair_major_bytes,
                        ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
    return ret;
}

static HBPROBE_LA_HOT_ATTR void hbprobe_la_word_rle_build_16x4_from_pair_major(
    const uint8_t *pair_major, uint8_t *channel_major, uint32_t group_count,
    uint32_t active_channels)
{
    if (active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    const uint32_t channel_bytes = group_count / 2U;
    const uint32_t active_pairs = (active_channels + 1U) / 2U;
    for (uint32_t pair = 0; pair < active_pairs; pair++) {
        const uint8_t *src = pair_major + pair * group_count;
        uint8_t *even = channel_major + (pair * 2U) * channel_bytes;
        uint8_t *odd = even + channel_bytes;
        for (uint32_t out = 0; out < channel_bytes; out++) {
            const uint8_t b0 = src[out * 2U];
            const uint8_t b1 = src[out * 2U + 1U];
            even[out] = (uint8_t)((b0 & 0x0FU) | ((b1 & 0x0FU) << 4U));
            if (pair * 2U + 1U < active_channels) {
                odd[out] = (uint8_t)((b0 >> 4U) | (b1 & 0xF0U));
            }
        }
    }
}

static bool hbprobe_la_mem_equal_report(const uint8_t *expected,
                                        const uint8_t *actual,
                                        uint32_t len,
                                        uint32_t *mismatch_index,
                                        uint8_t *expected_byte,
                                        uint8_t *actual_byte)
{
    for (uint32_t i = 0; i < len; i++) {
        if (expected[i] != actual[i]) {
            if (mismatch_index != NULL) {
                *mismatch_index = i;
            }
            if (expected_byte != NULL) {
                *expected_byte = expected[i];
            }
            if (actual_byte != NULL) {
                *actual_byte = actual[i];
            }
            return false;
        }
    }
    if (mismatch_index != NULL) {
        *mismatch_index = UINT32_MAX;
    }
    return true;
}

static esp_err_t hbprobe_la_run_word_rle_cpu_deint_bs_bench(
    hbprobe_la_word_rle_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_WORD_RLE_BENCH_MAGIC;
    info->version = 1U;
    info->data_width = HBPROBE_LA_CHANNEL_COUNT;
    info->layout = HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S;
    info->word_bits = s_word_rle_bench_word_bits;
    info->iterations = s_word_rle_bench_iterations;
    info->sample_rate_hz = s_rle_bench_sample_rate_hz ?
        s_rle_bench_sample_rate_hz : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
    info->active_channels = s_rle_bench_active_channels ?
        s_rle_bench_active_channels : HBPROBE_LA_CHANNEL_COUNT;
    info->word_path = HBPROBE_LA_WORD_RLE_PATH_CPU_DEINTERLEAVE_BS;
    info->transform_match = 1U;
    info->transform_mismatch_index = UINT32_MAX;
    if (info->active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        info->active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    info->group_bytes = 16U;
    info->samples_per_group = 8U;

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (info->active_channels != HBPROBE_LA_CHANNEL_COUNT ||
        (s_word_rle_bench_word_bits != 8U &&
         s_word_rle_bench_word_bits != 16U &&
         s_word_rle_bench_word_bits != 32U &&
         s_word_rle_bench_word_bits != 64U)) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t bytes_scanned = s_word_rle_bench_internal_bytes ?
        s_word_rle_bench_internal_bytes : HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
    if (bytes_scanned > HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES) {
        bytes_scanned = HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES;
    }
    bytes_scanned = (bytes_scanned + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    bytes_scanned &= ~15U;
    if (bytes_scanned == 0U) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t iterations = s_word_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;

    const uint32_t sample_count = bytes_scanned / 2U;
    const uint32_t lane_bytes = sample_count;
    const uint32_t lane_padded_bytes =
        (lane_bytes + 7U + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
        ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    const uint32_t group_count = sample_count / 8U;
    const uint32_t channel_bytes = group_count;
    const uint32_t word_bytes = s_word_rle_bench_word_bits / 8U;
    const uint32_t word_count_per_channel = channel_bytes / word_bytes;

    uint8_t *raw16 = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                             bytes_scanned,
                                             MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *lane_in = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                               lane_padded_bytes,
                                               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                               MALLOC_CAP_8BIT);
    uint8_t *lane_out = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                lane_padded_bytes,
                                                MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                                MALLOC_CAP_8BIT);
    bitscrambler_handle_t bs = NULL;
    esp_err_t ret = ESP_OK;

    if (raw16 == NULL || lane_in == NULL || lane_out == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto out;
    }
    memset(lane_in + lane_bytes, 0, lane_padded_bytes - lane_bytes);

    hbprobe_la_word_rle_fill_spi_sample16(raw16, bytes_scanned, info->sample_rate_hz,
                                          s_rle_bench_spi_clock_hz,
                                          info->active_channels,
                                          s_rle_bench_spi_burst_bytes,
                                          s_rle_bench_spi_gap_bits);

    ret = bitscrambler_loopback_create(&bs, SOC_BITSCRAMBLER_ATTACH_GPSPI2,
                                       lane_padded_bytes);
    if (ret != ESP_OK) {
        goto out;
    }
    ret = bitscrambler_load_program(bs, s_la_rx_chmajor_8s_8ch_program);
    if (ret != ESP_OK) {
        goto out;
    }

    uint32_t checksum = hbprobe_la_checksum32(raw16, bytes_scanned);
    for (uint32_t byte_index = 0; byte_index < 2U; byte_index++) {
        size_t written = 0;
        uint32_t mismatch_index = UINT32_MAX;
        uint8_t expected = 0;
        uint8_t actual = 0;
        hbprobe_la_word_rle_deinterleave_sample16_lane(raw16, lane_in,
                                                       sample_count, byte_index);
        memset(lane_out, 0, lane_padded_bytes);
        ret = bitscrambler_loopback_run(bs, lane_in, lane_padded_bytes, lane_out,
                                        lane_padded_bytes, &written);
        info->bytes_scanned = bytes_scanned;
        info->payload_size = lane_bytes;
        info->bytes_observed = (uint32_t)written;
        info->descriptor_wrap_count = byte_index;
        info->group_count = group_count;
        info->sample_count = sample_count;
        info->checksum = hbprobe_la_checksum32(lane_out, lane_bytes);
        if (ret != ESP_OK ||
            !hbprobe_la_word_rle_validate_8x8_loopback(lane_in, lane_out,
                                                       sample_count,
                                                       &mismatch_index,
                                                       &expected, &actual)) {
            info->word_change_count = mismatch_index;
            info->ch0_runs = expected;
            info->ch1_runs = actual;
            ret = ret == ESP_OK ? ESP_ERR_INVALID_RESPONSE : ret;
            goto out;
        }
        checksum ^= (uint32_t)((byte_index + 1U) *
                               hbprobe_la_checksum32(lane_out, lane_bytes));
    }

    uint64_t total_us = 0;
    uint64_t deint_total_us = 0;
    uint64_t bs_total_us = 0;
    uint32_t total_max_us = 0;
    uint32_t deint_max_us = 0;
    uint32_t bs_max_us = 0;

    for (uint32_t iter = 0; iter < iterations; iter++) {
        uint32_t iter_deint_us = 0;
        uint32_t iter_bs_us = 0;
        const int64_t iter_start = esp_timer_get_time();
        for (uint32_t byte_index = 0; byte_index < 2U; byte_index++) {
            size_t written = 0;
            const int64_t deint_start = esp_timer_get_time();
            hbprobe_la_word_rle_deinterleave_sample16_lane(raw16, lane_in,
                                                           sample_count, byte_index);
            iter_deint_us += (uint32_t)(esp_timer_get_time() - deint_start);

            const int64_t bs_start = esp_timer_get_time();
            ret = bitscrambler_loopback_run(bs, lane_in, lane_padded_bytes, lane_out,
                                            lane_padded_bytes, &written);
            iter_bs_us += (uint32_t)(esp_timer_get_time() - bs_start);
            if (ret != ESP_OK) {
                goto out;
            }
        }
        const uint32_t iter_total_us = (uint32_t)(esp_timer_get_time() - iter_start);
        deint_total_us += iter_deint_us;
        bs_total_us += iter_bs_us;
        total_us += iter_total_us;
        if (iter_deint_us > deint_max_us) {
            deint_max_us = iter_deint_us;
        }
        if (iter_bs_us > bs_max_us) {
            bs_max_us = iter_bs_us;
        }
        if (iter_total_us > total_max_us) {
            total_max_us = iter_total_us;
        }
    }

    info->bytes_scanned = bytes_scanned;
    info->payload_size = bytes_scanned;
    info->bytes_observed = bytes_scanned;
    info->descriptor_wrap_count = 0;
    info->edata_out_of_range_count = 0;
    info->group_count = group_count;
    info->sample_count = sample_count;
    info->channel_bytes = channel_bytes;
    info->word_bytes = word_bytes;
    info->word_count_per_channel = word_count_per_channel;
    info->total_words = word_count_per_channel * info->active_channels;
    info->raw_channel_count = info->active_channels;
    info->raw_channel_mask = 0x0000FFFFU;
    info->raw_payload_len =
        info->active_channels * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes);
    info->rle_payload_len = info->raw_payload_len;
    info->compression_ratio_x1000 = 1000U;
    info->scan_total_us = total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)total_us;
    info->scan_avg_us = iterations ? (uint32_t)(total_us / iterations) : 0U;
    info->scan_max_us = total_max_us;
    info->scan_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, total_us);
    info->internal_chunk_bytes = bytes_scanned;
    info->copy_avg_us = iterations ? (uint32_t)(deint_total_us / iterations) : 0U;
    info->copy_max_us = deint_max_us;
    info->copy_total_us = deint_total_us > UINT32_MAX ?
        UINT32_MAX : (uint32_t)deint_total_us;
    info->copy_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, deint_total_us);
    info->rle_only_avg_us = iterations ? (uint32_t)(bs_total_us / iterations) : 0U;
    info->rle_only_max_us = bs_max_us;
    info->rle_only_total_us = bs_total_us > UINT32_MAX ?
        UINT32_MAX : (uint32_t)bs_total_us;
    info->rle_only_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, bs_total_us);
    const uint64_t input_bps = (uint64_t)info->sample_rate_hz * 2ULL;
    info->block_interval_us = input_bps ?
        (uint32_t)(((uint64_t)bytes_scanned * 1000000ULL + input_bps - 1ULL) /
                   input_bps) : 0U;
    info->realtime_margin_x1000 = info->scan_avg_us ?
        (uint32_t)(((uint64_t)info->block_interval_us * 1000ULL) /
                   info->scan_avg_us) : 0U;
    info->checksum = checksum;

out:
    if (bs != NULL) {
        bitscrambler_free(bs);
    }
    heap_caps_free(raw16);
    heap_caps_free(lane_in);
    heap_caps_free(lane_out);
    if (ret != ESP_OK) {
        info->last_error = (uint32_t)ret;
    }
    return ret;
}

static esp_err_t hbprobe_la_run_word_rle_cpu_channel_major_pack_bench(
    hbprobe_la_word_rle_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_WORD_RLE_BENCH_MAGIC;
    info->version = 1U;
    info->data_width = HBPROBE_LA_CHANNEL_COUNT;
    info->layout = HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S;
    info->word_bits = s_word_rle_bench_word_bits;
    info->iterations = s_word_rle_bench_iterations;
    info->sample_rate_hz = s_rle_bench_sample_rate_hz ?
        s_rle_bench_sample_rate_hz : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
    info->active_channels = s_rle_bench_active_channels ?
        s_rle_bench_active_channels : HBPROBE_LA_CHANNEL_COUNT;
    info->group_bytes = 8U;
    info->samples_per_group = 4U;
    info->word_path = HBPROBE_LA_WORD_RLE_PATH_CPU_CHANNEL_MAJOR_PACK;
    info->transform_match = 1U;
    info->transform_mismatch_index = UINT32_MAX;
    if (info->active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        info->active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (info->active_channels == 0U ||
        (s_word_rle_bench_word_bits != 8U &&
         s_word_rle_bench_word_bits != 16U &&
         s_word_rle_bench_word_bits != 32U &&
         s_word_rle_bench_word_bits != 64U)) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t word_bytes = s_word_rle_bench_word_bits / 8U;
    const uint32_t alignment =
        hbprobe_la_word_rle_alignment_bytes(HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                            s_word_rle_bench_word_bits);
    uint32_t bytes_scanned = s_word_rle_bench_internal_bytes ?
        s_word_rle_bench_internal_bytes : HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
    if (bytes_scanned > HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES) {
        bytes_scanned = HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES;
    }
    bytes_scanned = (bytes_scanned + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    bytes_scanned &= ~(alignment - 1U);
    const uint32_t group_count = bytes_scanned / 8U;
    if (bytes_scanned == 0U || group_count == 0U ||
        (group_count & 1U) != 0U) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t iterations = s_word_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;

    const uint32_t sample_count = group_count * info->samples_per_group;
    const uint32_t channel_bytes = group_count / 2U;
    const uint32_t word_count_per_channel = channel_bytes / word_bytes;
    const uint32_t channel_major_bytes = channel_bytes * info->active_channels;

    uint8_t *raw = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                           bytes_scanned,
                                           MALLOC_CAP_INTERNAL |
                                           MALLOC_CAP_8BIT);
    uint8_t *channel_major = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     channel_major_bytes,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_8BIT);
    if (raw == NULL || channel_major == NULL) {
        heap_caps_free(raw);
        heap_caps_free(channel_major);
        info->last_error = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }

    hbprobe_la_rle_bench_fill_spi(raw, bytes_scanned,
                                  HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                  info->sample_rate_hz, s_rle_bench_spi_clock_hz,
                                  info->active_channels, s_rle_bench_spi_burst_bytes,
                                  s_rle_bench_spi_gap_bits);

    uint64_t total_us = 0;
    uint64_t pack_total_us = 0;
    uint64_t rle_total_us = 0;
    uint32_t total_max_us = 0;
    uint32_t pack_max_us = 0;
    uint32_t rle_max_us = 0;
    hbprobe_la_word_rle_bench_info_t last = *info;

    for (uint32_t iter = 0; iter < iterations; iter++) {
        hbprobe_la_word_rle_bench_info_t current = *info;
        current.bytes_scanned = bytes_scanned;
        current.payload_size = bytes_scanned;
        current.bytes_observed = bytes_scanned;
        current.group_count = group_count;
        current.sample_count = sample_count;
        current.channel_bytes = channel_bytes;
        current.word_bytes = word_bytes;
        current.word_count_per_channel = word_count_per_channel;
        current.total_words = word_count_per_channel * current.active_channels;
        current.min_channel_runs = UINT32_MAX;
        current.raw_payload_len =
            current.active_channels * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes);
        current.internal_chunk_bytes = bytes_scanned;

        const int64_t pack_start = esp_timer_get_time();
        hbprobe_la_word_rle_build_16x4_channel_major(raw, channel_major,
                                                     group_count,
                                                     current.active_channels);
        const uint32_t pack_us = (uint32_t)(esp_timer_get_time() - pack_start);

        hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT];
        memset(stats, 0, sizeof(stats));
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            stats[ch].word_bytes = word_bytes;
        }

        const int64_t rle_start = esp_timer_get_time();
        hbprobe_la_word_rle_scan_channel_major(channel_major, channel_bytes,
                                               s_word_rle_bench_word_bits,
                                               current.active_channels, stats);
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            hbprobe_la_word_rle_finalize(&stats[ch]);
        }
        const uint32_t rle_us = (uint32_t)(esp_timer_get_time() - rle_start);

        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            current.all_zero_words += stats[ch].all_zero_words;
            current.all_one_words += stats[ch].all_one_words;
            current.mixed_words += stats[ch].mixed_words;
            current.total_run_count += stats[ch].run_count;
            if (stats[ch].run_count < current.min_channel_runs) {
                current.min_channel_runs = stats[ch].run_count;
            }
            if (stats[ch].run_count > current.max_channel_runs) {
                current.max_channel_runs = stats[ch].run_count;
            }
            if (ch == 0U) {
                current.ch0_runs = stats[ch].run_count;
            } else if (ch == 1U) {
                current.ch1_runs = stats[ch].run_count;
            } else if (ch == 2U) {
                current.ch2_runs = stats[ch].run_count;
            } else if (ch == 3U) {
                current.ch3_runs = stats[ch].run_count;
            }
            if (stats[ch].rle_len < channel_bytes) {
                current.rle_channel_count++;
                current.rle_channel_mask |= (1UL << ch);
                current.rle_payload_len +=
                    HBPROBE_LA_CHANNEL_HEADER_SIZE + stats[ch].rle_len;
            } else {
                current.raw_channel_count++;
                current.raw_channel_mask |= (1UL << ch);
                current.rle_payload_len +=
                    HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes;
            }
        }
        if (current.min_channel_runs == UINT32_MAX) {
            current.min_channel_runs = 0U;
        }
        current.word_change_count = current.total_run_count > current.active_channels ?
            current.total_run_count - current.active_channels : 0U;
        current.compression_ratio_x1000 = current.rle_payload_len ?
            (uint32_t)(((uint64_t)current.raw_payload_len * 1000ULL) /
                       current.rle_payload_len) : 0U;

        const uint32_t iter_total_us = pack_us + rle_us;
        pack_total_us += pack_us;
        rle_total_us += rle_us;
        total_us += iter_total_us;
        if (pack_us > pack_max_us) {
            pack_max_us = pack_us;
        }
        if (rle_us > rle_max_us) {
            rle_max_us = rle_us;
        }
        if (iter_total_us > total_max_us) {
            total_max_us = iter_total_us;
        }
        last = current;
    }

    *info = last;
    info->word_path = HBPROBE_LA_WORD_RLE_PATH_CPU_CHANNEL_MAJOR_PACK;
    info->transform_match = 1U;
    info->transform_mismatch_index = UINT32_MAX;
    info->checksum = hbprobe_la_checksum32(channel_major, channel_major_bytes) ^
                     hbprobe_la_checksum32(raw, bytes_scanned);
    info->scan_total_us = total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)total_us;
    info->scan_avg_us = iterations ? (uint32_t)(total_us / iterations) : 0U;
    info->scan_max_us = total_max_us;
    info->scan_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, total_us);
    info->copy_avg_us = iterations ? (uint32_t)(pack_total_us / iterations) : 0U;
    info->copy_max_us = pack_max_us;
    info->copy_total_us = pack_total_us > UINT32_MAX ?
        UINT32_MAX : (uint32_t)pack_total_us;
    info->copy_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, pack_total_us);
    info->rle_only_avg_us = iterations ? (uint32_t)(rle_total_us / iterations) : 0U;
    info->rle_only_max_us = rle_max_us;
    info->rle_only_total_us = rle_total_us > UINT32_MAX ?
        UINT32_MAX : (uint32_t)rle_total_us;
    info->rle_only_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, rle_total_us);
    const uint64_t input_bps = (uint64_t)info->sample_rate_hz * 2ULL;
    info->block_interval_us = input_bps ?
        (uint32_t)(((uint64_t)bytes_scanned * 1000000ULL + input_bps - 1ULL) /
                   input_bps) : 0U;
    info->realtime_margin_x1000 = info->scan_avg_us ?
        (uint32_t)(((uint64_t)info->block_interval_us * 1000ULL) /
                   info->scan_avg_us) : 0U;

    heap_caps_free(raw);
    heap_caps_free(channel_major);
    return ESP_OK;
}

static esp_err_t hbprobe_la_run_word_rle_dma2d_4bpp_bench(
    hbprobe_la_word_rle_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_WORD_RLE_BENCH_MAGIC;
    info->version = 1U;
    info->data_width = HBPROBE_LA_CHANNEL_COUNT;
    info->layout = HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S;
    info->word_bits = s_word_rle_bench_word_bits;
    info->iterations = s_word_rle_bench_iterations;
    info->sample_rate_hz = s_rle_bench_sample_rate_hz ?
        s_rle_bench_sample_rate_hz : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
    info->active_channels = s_rle_bench_active_channels ?
        s_rle_bench_active_channels : HBPROBE_LA_CHANNEL_COUNT;
    if (info->active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        info->active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    info->group_bytes = 8U;
    info->samples_per_group = 4U;
    info->word_path = HBPROBE_LA_WORD_RLE_PATH_DMA2D_4BPP_GATHER;
    info->dma2d_pbyte = DMA2D_DESCRIPTOR_PBYTE_0B5_PER_PIXEL;
    info->dma2d_mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE;
    info->dma2d_descriptor_count = info->active_channels * 2U;

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (info->active_channels == 0U ||
        (s_word_rle_bench_word_bits != 8U &&
         s_word_rle_bench_word_bits != 16U &&
         s_word_rle_bench_word_bits != 32U &&
         s_word_rle_bench_word_bits != 64U)) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t word_bytes = s_word_rle_bench_word_bits / 8U;
    const uint32_t alignment =
        hbprobe_la_word_rle_alignment_bytes(HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                            s_word_rle_bench_word_bits);
    uint32_t bytes_scanned = s_word_rle_bench_internal_bytes ?
        s_word_rle_bench_internal_bytes : HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
    if (bytes_scanned > HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES) {
        bytes_scanned = HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES;
    }
    bytes_scanned = (bytes_scanned + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    bytes_scanned &= ~(alignment - 1U);
    const uint32_t group_count = bytes_scanned / 8U;
    if (bytes_scanned == 0U || group_count == 0U || group_count > 0x3FFFU ||
        (group_count & 1U) != 0U) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t iterations = s_word_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;

    const uint32_t sample_count = group_count * info->samples_per_group;
    const uint32_t channel_bytes = group_count / 2U;
    const uint32_t word_count_per_channel = channel_bytes / word_bytes;
    const uint32_t channel_major_bytes = channel_bytes * info->active_channels;
    const uint32_t desc_bytes =
        HBPROBE_LA_WORD_RLE_DMA2D_DESC_COUNT * HBPROBE_LA_CACHE_LINE_SIZE;

    uint8_t *raw = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                           bytes_scanned,
                                           MALLOC_CAP_INTERNAL |
                                           MALLOC_CAP_DMA |
                                           MALLOC_CAP_8BIT);
    uint8_t *channel_major = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     channel_major_bytes,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA |
                                                     MALLOC_CAP_8BIT);
    uint8_t *expected = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                channel_major_bytes,
                                                MALLOC_CAP_INTERNAL |
                                                MALLOC_CAP_8BIT);
    uint8_t *tx_desc_base = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     desc_bytes, 1U,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA |
                                                     MALLOC_CAP_8BIT);
    uint8_t *rx_desc_base = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     desc_bytes, 1U,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA |
                                                     MALLOC_CAP_8BIT);
    dma2d_pool_handle_t pool = NULL;
    esp_err_t ret = ESP_OK;

    if (raw == NULL || channel_major == NULL || expected == NULL ||
        tx_desc_base == NULL || rx_desc_base == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto out;
    }

    hbprobe_la_rle_bench_fill_spi(raw, bytes_scanned,
                                  HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                  info->sample_rate_hz, s_rle_bench_spi_clock_hz,
                                  info->active_channels, s_rle_bench_spi_burst_bytes,
                                  s_rle_bench_spi_gap_bits);
    hbprobe_la_word_rle_build_16x4_channel_major(raw, expected, group_count,
                                                 info->active_channels);
    memset(channel_major, 0, channel_major_bytes);

    dma2d_pool_config_t pool_config = {
        .pool_id = 0,
    };
    ret = dma2d_acquire_pool(&pool_config, &pool);
    if (ret != ESP_OK) {
        goto out;
    }

    ret = hbprobe_la_dma2d_gather_4bpp_columns(pool, tx_desc_base, rx_desc_base,
                                               raw, channel_major, group_count,
                                               info->active_channels);
    if (ret != ESP_OK) {
        goto out;
    }

    uint32_t mismatch_index = UINT32_MAX;
    uint8_t expected_byte = 0;
    uint8_t actual_byte = 0;
    info->transform_match =
        hbprobe_la_mem_equal_report(expected, channel_major, channel_major_bytes,
                                    &mismatch_index, &expected_byte,
                                    &actual_byte) ? 1U : 0U;
    info->transform_mismatch_index = mismatch_index;
    info->transform_expected = expected_byte;
    info->transform_actual = actual_byte;
    if (info->transform_match == 0U) {
        ret = ESP_ERR_INVALID_RESPONSE;
        goto out;
    }

    uint64_t total_us = 0;
    uint64_t dma2d_total_us = 0;
    uint64_t rle_total_us = 0;
    uint32_t max_us = 0;
    uint32_t dma2d_max_us = 0;
    uint32_t rle_max_us = 0;
    hbprobe_la_word_rle_bench_info_t last = *info;

    for (uint32_t iter = 0; iter < iterations; iter++) {
        hbprobe_la_word_rle_bench_info_t current = *info;
        current.bytes_scanned = bytes_scanned;
        current.payload_size = bytes_scanned;
        current.bytes_observed = bytes_scanned;
        current.group_count = group_count;
        current.sample_count = sample_count;
        current.channel_bytes = channel_bytes;
        current.word_bytes = word_bytes;
        current.word_count_per_channel = word_count_per_channel;
        current.total_words = word_count_per_channel * current.active_channels;
        current.min_channel_runs = UINT32_MAX;
        current.raw_payload_len =
            current.active_channels * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes);
        current.internal_chunk_bytes = bytes_scanned;

        memset(channel_major, 0, channel_major_bytes);
        const int64_t dma2d_start = esp_timer_get_time();
        ret = hbprobe_la_dma2d_gather_4bpp_columns(pool, tx_desc_base, rx_desc_base,
                                                   raw, channel_major, group_count,
                                                   current.active_channels);
        const uint32_t dma2d_us = (uint32_t)(esp_timer_get_time() - dma2d_start);
        if (ret != ESP_OK) {
            break;
        }

        hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT];
        memset(stats, 0, sizeof(stats));
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            stats[ch].word_bytes = word_bytes;
        }

        const int64_t rle_start = esp_timer_get_time();
        hbprobe_la_word_rle_scan_channel_major(channel_major, channel_bytes,
                                               s_word_rle_bench_word_bits,
                                               current.active_channels, stats);
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            hbprobe_la_word_rle_finalize(&stats[ch]);
        }
        const uint32_t rle_us = (uint32_t)(esp_timer_get_time() - rle_start);

        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            current.all_zero_words += stats[ch].all_zero_words;
            current.all_one_words += stats[ch].all_one_words;
            current.mixed_words += stats[ch].mixed_words;
            current.total_run_count += stats[ch].run_count;
            if (stats[ch].run_count < current.min_channel_runs) {
                current.min_channel_runs = stats[ch].run_count;
            }
            if (stats[ch].run_count > current.max_channel_runs) {
                current.max_channel_runs = stats[ch].run_count;
            }
            if (ch == 0U) {
                current.ch0_runs = stats[ch].run_count;
            } else if (ch == 1U) {
                current.ch1_runs = stats[ch].run_count;
            } else if (ch == 2U) {
                current.ch2_runs = stats[ch].run_count;
            } else if (ch == 3U) {
                current.ch3_runs = stats[ch].run_count;
            }
            if (stats[ch].rle_len < channel_bytes) {
                current.rle_channel_count++;
                current.rle_channel_mask |= (1UL << ch);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + stats[ch].rle_len;
            } else {
                current.raw_channel_count++;
                current.raw_channel_mask |= (1UL << ch);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes;
            }
        }
        if (current.min_channel_runs == UINT32_MAX) {
            current.min_channel_runs = 0U;
        }
        current.word_change_count = current.total_run_count > current.active_channels ?
            current.total_run_count - current.active_channels : 0U;
        current.compression_ratio_x1000 = current.rle_payload_len ?
            (uint32_t)(((uint64_t)current.raw_payload_len * 1000ULL) /
                       current.rle_payload_len) : 0U;

        const uint32_t elapsed_us = dma2d_us + rle_us;
        dma2d_total_us += dma2d_us;
        rle_total_us += rle_us;
        total_us += elapsed_us;
        if (dma2d_us > dma2d_max_us) {
            dma2d_max_us = dma2d_us;
        }
        if (rle_us > rle_max_us) {
            rle_max_us = rle_us;
        }
        if (elapsed_us > max_us) {
            max_us = elapsed_us;
        }
        last = current;
    }

    if (ret == ESP_OK) {
        *info = last;
        info->word_path = HBPROBE_LA_WORD_RLE_PATH_DMA2D_4BPP_GATHER;
        info->transform_match = 1U;
        info->transform_mismatch_index = UINT32_MAX;
        info->dma2d_descriptor_count = last.active_channels * 2U;
        info->dma2d_pbyte = DMA2D_DESCRIPTOR_PBYTE_0B5_PER_PIXEL;
        info->dma2d_mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE;
        info->checksum = hbprobe_la_checksum32(channel_major, channel_major_bytes) ^
                         hbprobe_la_checksum32(raw, bytes_scanned);
        info->scan_total_us = total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)total_us;
        info->scan_avg_us = iterations ? (uint32_t)(total_us / iterations) : 0U;
        info->scan_max_us = max_us;
        info->scan_bytes_per_sec =
            hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, total_us);
        info->copy_avg_us = iterations ? (uint32_t)(dma2d_total_us / iterations) : 0U;
        info->copy_max_us = dma2d_max_us;
        info->copy_total_us = dma2d_total_us > UINT32_MAX ?
            UINT32_MAX : (uint32_t)dma2d_total_us;
        info->copy_bytes_per_sec =
            hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, dma2d_total_us);
        info->rle_only_avg_us = iterations ? (uint32_t)(rle_total_us / iterations) : 0U;
        info->rle_only_max_us = rle_max_us;
        info->rle_only_total_us = rle_total_us > UINT32_MAX ?
            UINT32_MAX : (uint32_t)rle_total_us;
        info->rle_only_bytes_per_sec =
            hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, rle_total_us);
        const uint64_t input_bps = (uint64_t)info->sample_rate_hz * 2ULL;
        info->block_interval_us = input_bps ?
            (uint32_t)(((uint64_t)bytes_scanned * 1000000ULL + input_bps - 1ULL) /
                       input_bps) : 0U;
        info->realtime_margin_x1000 = info->scan_avg_us ?
            (uint32_t)(((uint64_t)info->block_interval_us * 1000ULL) /
                       info->scan_avg_us) : 0U;
    }

out:
    if (pool != NULL) {
        (void)dma2d_release_pool(pool);
    }
    heap_caps_free(raw);
    heap_caps_free(channel_major);
    heap_caps_free(expected);
    heap_caps_free(tx_desc_base);
    heap_caps_free(rx_desc_base);
    if (ret != ESP_OK) {
        info->last_error = (uint32_t)ret;
    }
    return ret;
}

static esp_err_t hbprobe_la_run_word_rle_dma2d_pair_bench(
    hbprobe_la_word_rle_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_WORD_RLE_BENCH_MAGIC;
    info->version = 1U;
    info->data_width = HBPROBE_LA_CHANNEL_COUNT;
    info->layout = HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S;
    info->word_bits = s_word_rle_bench_word_bits;
    info->iterations = s_word_rle_bench_iterations;
    info->sample_rate_hz = s_rle_bench_sample_rate_hz ?
        s_rle_bench_sample_rate_hz : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
    info->active_channels = s_rle_bench_active_channels ?
        s_rle_bench_active_channels : HBPROBE_LA_CHANNEL_COUNT;
    if (info->active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        info->active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    info->group_bytes = 8U;
    info->samples_per_group = 4U;
    info->word_path = HBPROBE_LA_WORD_RLE_PATH_DMA2D_PAIR_GATHER;
    info->dma2d_pbyte = DMA2D_DESCRIPTOR_PBYTE_1B0_PER_PIXEL;
    info->dma2d_mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE;
    info->dma2d_descriptor_count = ((info->active_channels + 1U) / 2U) * 2U;

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (info->active_channels == 0U ||
        (s_word_rle_bench_word_bits != 8U &&
         s_word_rle_bench_word_bits != 16U &&
         s_word_rle_bench_word_bits != 32U &&
         s_word_rle_bench_word_bits != 64U)) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t word_bytes = s_word_rle_bench_word_bits / 8U;
    const uint32_t alignment =
        hbprobe_la_word_rle_alignment_bytes(HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                            s_word_rle_bench_word_bits);
    uint32_t bytes_scanned = s_word_rle_bench_internal_bytes ?
        s_word_rle_bench_internal_bytes : HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
    if (bytes_scanned > HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES) {
        bytes_scanned = HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES;
    }
    bytes_scanned = (bytes_scanned + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    bytes_scanned &= ~(alignment - 1U);
    const uint32_t group_count = bytes_scanned / 8U;
    if (bytes_scanned == 0U || group_count == 0U || group_count > 0x3FFFU ||
        (group_count & 1U) != 0U) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t iterations = s_word_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;

    const uint32_t active_pairs = (info->active_channels + 1U) / 2U;
    const uint32_t sample_count = group_count * info->samples_per_group;
    const uint32_t channel_bytes = group_count / 2U;
    const uint32_t word_count_per_channel = channel_bytes / word_bytes;
    const uint32_t channel_major_bytes = channel_bytes * info->active_channels;
    const uint32_t pair_major_bytes = active_pairs * group_count;
    const uint32_t desc_bytes =
        HBPROBE_LA_WORD_RLE_DMA2D_DESC_COUNT * HBPROBE_LA_CACHE_LINE_SIZE;

    uint8_t *raw = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                           bytes_scanned,
                                           MALLOC_CAP_INTERNAL |
                                           MALLOC_CAP_DMA |
                                           MALLOC_CAP_8BIT);
    uint8_t *pair_major = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                  pair_major_bytes,
                                                  MALLOC_CAP_INTERNAL |
                                                  MALLOC_CAP_DMA |
                                                  MALLOC_CAP_8BIT);
    uint8_t *channel_major = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     channel_major_bytes,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA |
                                                     MALLOC_CAP_8BIT);
    uint8_t *expected = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                channel_major_bytes,
                                                MALLOC_CAP_SPIRAM |
                                                MALLOC_CAP_8BIT);
    uint8_t *tx_desc_base = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     desc_bytes, 1U,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA |
                                                     MALLOC_CAP_8BIT);
    uint8_t *rx_desc_base = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     desc_bytes, 1U,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA |
                                                     MALLOC_CAP_8BIT);
    dma2d_pool_handle_t pool = NULL;
    esp_err_t ret = ESP_OK;

    if (raw == NULL || pair_major == NULL || channel_major == NULL ||
        expected == NULL || tx_desc_base == NULL || rx_desc_base == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto out;
    }

    hbprobe_la_rle_bench_fill_spi(raw, bytes_scanned,
                                  HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                  info->sample_rate_hz, s_rle_bench_spi_clock_hz,
                                  info->active_channels, s_rle_bench_spi_burst_bytes,
                                  s_rle_bench_spi_gap_bits);
    hbprobe_la_word_rle_build_16x4_channel_major(raw, expected, group_count,
                                                 info->active_channels);

    dma2d_pool_config_t pool_config = {
        .pool_id = 0,
    };
    ret = dma2d_acquire_pool(&pool_config, &pool);
    if (ret != ESP_OK) {
        goto out;
    }

    memset(pair_major, 0, pair_major_bytes);
    memset(channel_major, 0, channel_major_bytes);
    ret = hbprobe_la_dma2d_gather_8bpp_pairs(pool, tx_desc_base, rx_desc_base,
                                             raw, pair_major, group_count,
                                             info->active_channels);
    if (ret != ESP_OK) {
        goto out;
    }
    hbprobe_la_word_rle_build_16x4_from_pair_major(pair_major, channel_major,
                                                   group_count,
                                                   info->active_channels);

    uint32_t mismatch_index = UINT32_MAX;
    uint8_t expected_byte = 0;
    uint8_t actual_byte = 0;
    info->transform_match =
        hbprobe_la_mem_equal_report(expected, channel_major, channel_major_bytes,
                                    &mismatch_index, &expected_byte,
                                    &actual_byte) ? 1U : 0U;
    info->transform_mismatch_index = mismatch_index;
    info->transform_expected = expected_byte;
    info->transform_actual = actual_byte;
    if (info->transform_match == 0U) {
        ret = ESP_ERR_INVALID_RESPONSE;
        goto out;
    }

    uint64_t total_us = 0;
    uint64_t transform_total_us = 0;
    uint64_t rle_total_us = 0;
    uint32_t max_us = 0;
    uint32_t transform_max_us = 0;
    uint32_t rle_max_us = 0;
    hbprobe_la_word_rle_bench_info_t last = *info;

    for (uint32_t iter = 0; iter < iterations; iter++) {
        hbprobe_la_word_rle_bench_info_t current = *info;
        current.bytes_scanned = bytes_scanned;
        current.payload_size = bytes_scanned;
        current.bytes_observed = bytes_scanned;
        current.group_count = group_count;
        current.sample_count = sample_count;
        current.channel_bytes = channel_bytes;
        current.word_bytes = word_bytes;
        current.word_count_per_channel = word_count_per_channel;
        current.total_words = word_count_per_channel * current.active_channels;
        current.min_channel_runs = UINT32_MAX;
        current.raw_payload_len =
            current.active_channels * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes);
        current.internal_chunk_bytes = bytes_scanned;

        const int64_t transform_start = esp_timer_get_time();
        ret = hbprobe_la_dma2d_gather_8bpp_pairs(pool, tx_desc_base, rx_desc_base,
                                                 raw, pair_major, group_count,
                                                 current.active_channels);
        if (ret != ESP_OK) {
            break;
        }
        hbprobe_la_word_rle_build_16x4_from_pair_major(pair_major, channel_major,
                                                       group_count,
                                                       current.active_channels);
        const uint32_t transform_us =
            (uint32_t)(esp_timer_get_time() - transform_start);

        hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT];
        memset(stats, 0, sizeof(stats));
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            stats[ch].word_bytes = word_bytes;
        }

        const int64_t rle_start = esp_timer_get_time();
        hbprobe_la_word_rle_scan_channel_major(channel_major, channel_bytes,
                                               s_word_rle_bench_word_bits,
                                               current.active_channels, stats);
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            hbprobe_la_word_rle_finalize(&stats[ch]);
        }
        const uint32_t rle_us = (uint32_t)(esp_timer_get_time() - rle_start);

        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            current.all_zero_words += stats[ch].all_zero_words;
            current.all_one_words += stats[ch].all_one_words;
            current.mixed_words += stats[ch].mixed_words;
            current.total_run_count += stats[ch].run_count;
            if (stats[ch].run_count < current.min_channel_runs) {
                current.min_channel_runs = stats[ch].run_count;
            }
            if (stats[ch].run_count > current.max_channel_runs) {
                current.max_channel_runs = stats[ch].run_count;
            }
            if (ch == 0U) {
                current.ch0_runs = stats[ch].run_count;
            } else if (ch == 1U) {
                current.ch1_runs = stats[ch].run_count;
            } else if (ch == 2U) {
                current.ch2_runs = stats[ch].run_count;
            } else if (ch == 3U) {
                current.ch3_runs = stats[ch].run_count;
            }
            if (stats[ch].rle_len < channel_bytes) {
                current.rle_channel_count++;
                current.rle_channel_mask |= (1UL << ch);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + stats[ch].rle_len;
            } else {
                current.raw_channel_count++;
                current.raw_channel_mask |= (1UL << ch);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes;
            }
        }
        if (current.min_channel_runs == UINT32_MAX) {
            current.min_channel_runs = 0U;
        }
        current.word_change_count = current.total_run_count > current.active_channels ?
            current.total_run_count - current.active_channels : 0U;
        current.compression_ratio_x1000 = current.rle_payload_len ?
            (uint32_t)(((uint64_t)current.raw_payload_len * 1000ULL) /
                       current.rle_payload_len) : 0U;

        const uint32_t elapsed_us = transform_us + rle_us;
        transform_total_us += transform_us;
        rle_total_us += rle_us;
        total_us += elapsed_us;
        if (transform_us > transform_max_us) {
            transform_max_us = transform_us;
        }
        if (rle_us > rle_max_us) {
            rle_max_us = rle_us;
        }
        if (elapsed_us > max_us) {
            max_us = elapsed_us;
        }
        last = current;
    }

    if (ret == ESP_OK) {
        *info = last;
        info->word_path = HBPROBE_LA_WORD_RLE_PATH_DMA2D_PAIR_GATHER;
        info->transform_match = 1U;
        info->transform_mismatch_index = UINT32_MAX;
        info->dma2d_descriptor_count = active_pairs * 2U;
        info->dma2d_pbyte = DMA2D_DESCRIPTOR_PBYTE_1B0_PER_PIXEL;
        info->dma2d_mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE;
        info->checksum = hbprobe_la_checksum32(channel_major, channel_major_bytes) ^
                         hbprobe_la_checksum32(pair_major, pair_major_bytes) ^
                         hbprobe_la_checksum32(raw, bytes_scanned);
        info->scan_total_us = total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)total_us;
        info->scan_avg_us = iterations ? (uint32_t)(total_us / iterations) : 0U;
        info->scan_max_us = max_us;
        info->scan_bytes_per_sec =
            hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, total_us);
        info->copy_avg_us = iterations ? (uint32_t)(transform_total_us / iterations) : 0U;
        info->copy_max_us = transform_max_us;
        info->copy_total_us = transform_total_us > UINT32_MAX ?
            UINT32_MAX : (uint32_t)transform_total_us;
        info->copy_bytes_per_sec =
            hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations,
                                transform_total_us);
        info->rle_only_avg_us = iterations ? (uint32_t)(rle_total_us / iterations) : 0U;
        info->rle_only_max_us = rle_max_us;
        info->rle_only_total_us = rle_total_us > UINT32_MAX ?
            UINT32_MAX : (uint32_t)rle_total_us;
        info->rle_only_bytes_per_sec =
            hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, rle_total_us);
        const uint64_t input_bps = (uint64_t)info->sample_rate_hz * 2ULL;
        info->block_interval_us = input_bps ?
            (uint32_t)(((uint64_t)bytes_scanned * 1000000ULL + input_bps - 1ULL) /
                       input_bps) : 0U;
        info->realtime_margin_x1000 = info->scan_avg_us ?
            (uint32_t)(((uint64_t)info->block_interval_us * 1000ULL) /
                       info->scan_avg_us) : 0U;
    }

out:
    if (pool != NULL) {
        (void)dma2d_release_pool(pool);
    }
    heap_caps_free(raw);
    heap_caps_free(pair_major);
    heap_caps_free(channel_major);
    heap_caps_free(expected);
    heap_caps_free(tx_desc_base);
    heap_caps_free(rx_desc_base);
    if (ret != ESP_OK) {
        info->last_error = (uint32_t)ret;
    }
    return ret;
}

static esp_err_t hbprobe_la_run_word_rle_group_word_bench(
    hbprobe_la_word_rle_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_WORD_RLE_BENCH_MAGIC;
    info->version = 1U;
    info->data_width = HBPROBE_LA_CHANNEL_COUNT;
    info->layout = HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S;
    info->word_bits = s_word_rle_bench_word_bits;
    info->iterations = s_word_rle_bench_iterations;
    info->sample_rate_hz = s_rle_bench_sample_rate_hz ?
        s_rle_bench_sample_rate_hz : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
    info->active_channels = s_rle_bench_active_channels ?
        s_rle_bench_active_channels : HBPROBE_LA_CHANNEL_COUNT;
    if (info->active_channels > HBPROBE_LA_CHANNEL_COUNT) {
        info->active_channels = HBPROBE_LA_CHANNEL_COUNT;
    }
    info->group_bytes = 8U;
    info->samples_per_group = 4U;
    info->word_path = s_word_rle_bench_path;
    info->transform_match = 1U;
    info->transform_mismatch_index = UINT32_MAX;
    const bool request_pair =
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_PAIR_WORD_DIRECT ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_PAIR_WORD_DIRECT_DUAL_ENTROPY;
    const bool request_pair_dual =
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_PAIR_WORD_DIRECT_DUAL_ENTROPY;
    const bool request_quad =
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT_DUAL_ENTROPY;
    const bool request_quad_dual =
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT_DUAL_ENTROPY;

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (info->active_channels == 0U ||
        (s_word_rle_bench_word_bits != 8U &&
         s_word_rle_bench_word_bits != 16U &&
         s_word_rle_bench_word_bits != 32U &&
         s_word_rle_bench_word_bits != 64U)) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t word_bytes = s_word_rle_bench_word_bits / 8U;
    const uint32_t alignment =
        hbprobe_la_word_rle_alignment_bytes(HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                            s_word_rle_bench_word_bits);
    uint32_t bytes_scanned = s_word_rle_bench_internal_bytes ?
        s_word_rle_bench_internal_bytes : HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
    if (bytes_scanned > HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES) {
        bytes_scanned = HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES;
    }
    bytes_scanned = (bytes_scanned + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    bytes_scanned &= ~(alignment - 1U);
    if (bytes_scanned == 0U) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t iterations = s_word_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;

    const uint32_t group_count = bytes_scanned / 8U;
    const uint32_t sample_count = group_count * info->samples_per_group;
    const uint32_t active_pairs = (info->active_channels + 1U) / 2U;
    const uint32_t active_quads = (info->active_channels + 3U) / 4U;
    const uint32_t logical_lane_count = request_pair ? active_pairs :
        (request_quad ? active_quads : info->active_channels);
    const uint32_t channel_bytes = request_pair ? group_count :
        (request_quad ? group_count * 2U : group_count / 2U);
    const uint32_t word_count_per_channel = channel_bytes / word_bytes;

    uint8_t *raw = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                           bytes_scanned,
                                           MALLOC_CAP_INTERNAL |
                                           MALLOC_CAP_8BIT);
    if (raw == NULL) {
        info->last_error = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }

    hbprobe_la_rle_bench_fill_spi(raw, bytes_scanned,
                                  HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                  info->sample_rate_hz, s_rle_bench_spi_clock_hz,
                                  info->active_channels, s_rle_bench_spi_burst_bytes,
                                  s_rle_bench_spi_gap_bits);

    const bool request_dual =
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT_DUAL ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT_DUAL_ENTROPY;
    const bool request_entropy =
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT_DUAL_ENTROPY ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT_DUAL_ENTROPY;
    const bool can_use_u64_fast =
        s_word_rle_bench_word_bits == 64U &&
        info->active_channels == HBPROBE_LA_CHANNEL_COUNT &&
        (group_count % 16U) == 0U;
    const bool can_use_pair_u64_fast =
        s_word_rle_bench_word_bits == 64U &&
        (group_count % 8U) == 0U;
    const bool can_use_quad_u64_fast =
        s_word_rle_bench_word_bits == 64U &&
        (group_count % 4U) == 0U;
    TaskHandle_t worker0 = NULL;
    TaskHandle_t worker1 = NULL;
    hbprobe_la_word_rle_dual_ctx_t ctx0 = {0};
    hbprobe_la_word_rle_dual_ctx_t ctx1 = {0};
    esp_err_t ret = ESP_OK;

    if (request_dual && !can_use_u64_fast) {
        heap_caps_free(raw);
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }
    if (request_pair_dual && !can_use_pair_u64_fast) {
        heap_caps_free(raw);
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }
    if (request_quad_dual && !can_use_quad_u64_fast) {
        heap_caps_free(raw);
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }
    if (request_dual || request_pair_dual || request_quad_dual) {
        TaskHandle_t owner = xTaskGetCurrentTaskHandle();
        ctx0.owner = owner;
        ctx1.owner = owner;
        TaskFunction_t worker_fn = request_quad_dual ?
            hbprobe_la_word_rle_quad_dual_worker :
            (request_pair_dual ? hbprobe_la_word_rle_pair_dual_worker :
             hbprobe_la_word_rle_dual_worker);
        BaseType_t ok0 = xTaskCreatePinnedToCore(worker_fn,
                                                 "la_rle0", 4096, &ctx0,
                                                 configMAX_PRIORITIES - 3,
                                                 &worker0, 0);
        BaseType_t ok1 = xTaskCreatePinnedToCore(worker_fn,
                                                 "la_rle1", 4096, &ctx1,
                                                 configMAX_PRIORITIES - 3,
                                                 &worker1, 1);
        if (ok0 != pdPASS || ok1 != pdPASS) {
            ctx0.stop = true;
            ctx1.stop = true;
            if (worker0 != NULL) {
                xTaskNotifyGive(worker0);
            }
            if (worker1 != NULL) {
                xTaskNotifyGive(worker1);
            }
            heap_caps_free(raw);
            info->last_error = (uint32_t)ESP_ERR_NO_MEM;
            return ESP_ERR_NO_MEM;
        }
    }

    uint64_t total_us = 0;
    uint32_t max_us = 0;
    hbprobe_la_word_rle_bench_info_t last = *info;

    for (uint32_t iter = 0; iter < iterations; iter++) {
        hbprobe_la_word_rle_bench_info_t current = *info;
        current.bytes_scanned = bytes_scanned;
        current.payload_size = bytes_scanned;
        current.bytes_observed = bytes_scanned;
        current.group_count = group_count;
        current.sample_count = sample_count;
        current.channel_bytes = channel_bytes;
        current.word_bytes = word_bytes;
        current.word_count_per_channel = word_count_per_channel;
        current.total_words = word_count_per_channel * logical_lane_count;
        current.min_channel_runs = UINT32_MAX;
        current.raw_payload_len =
            logical_lane_count * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes);
        current.internal_chunk_bytes = bytes_scanned;

        hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT];
        memset(stats, 0, sizeof(stats));
        for (uint32_t lane = 0; lane < logical_lane_count; lane++) {
            stats[lane].word_bytes = word_bytes;
        }

        const bool use_u64_fast =
            can_use_u64_fast && !request_dual;
        uint32_t rle_mask = current.active_channels >= HBPROBE_LA_CHANNEL_COUNT ?
            HBPROBE_LA_DEFAULT_CHANNEL_MASK : ((1UL << current.active_channels) - 1UL);
        const int64_t scan_start = esp_timer_get_time();
        if (request_pair) {
            uint32_t pair_rle_mask = logical_lane_count >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
                0xFFU : ((1UL << logical_lane_count) - 1UL);
            if (s_word_rle_bench_word_bits == 64U) {
                pair_rle_mask = hbprobe_la_word_rle_estimate_16x4_pair_u64_mask(
                    raw, group_count, logical_lane_count);
            }
            for (uint32_t lane = 0; lane < logical_lane_count; lane++) {
                if ((pair_rle_mask & (1UL << lane)) == 0U) {
                    stats[lane].rle_len = channel_bytes;
                }
            }
            if (request_pair_dual) {
                ret = hbprobe_la_word_rle_scan_16x4_pair_u64_dual(
                    raw, group_count, pair_rle_mask, stats,
                    worker0, worker1, &ctx0, &ctx1);
                if (ret != ESP_OK) {
                    current.last_error = (uint32_t)ret;
                }
            } else if (can_use_pair_u64_fast) {
                hbprobe_la_word_rle_scan_16x4_pair_u64_fast_range(
                    raw, group_count, 0U, logical_lane_count,
                    pair_rle_mask, stats);
            } else {
                hbprobe_la_word_rle_scan_16x4_pair_words(
                    raw, group_count, s_word_rle_bench_word_bits,
                    logical_lane_count, pair_rle_mask, stats);
            }
            for (uint32_t lane = 0; lane < logical_lane_count; lane++) {
                if ((pair_rle_mask & (1UL << lane)) != 0U) {
                    hbprobe_la_word_rle_finalize(&stats[lane]);
                }
            }
        } else if (request_quad) {
            uint32_t quad_rle_mask = logical_lane_count >= HBPROBE_LA_CHANNEL_COUNT / 4U ?
                0x0FU : ((1UL << logical_lane_count) - 1UL);
            if (s_word_rle_bench_word_bits == 64U) {
                quad_rle_mask = hbprobe_la_word_rle_estimate_16x4_quad_u64_mask(
                    raw, group_count, logical_lane_count);
            }
            for (uint32_t lane = 0; lane < logical_lane_count; lane++) {
                if ((quad_rle_mask & (1UL << lane)) == 0U) {
                    stats[lane].rle_len = channel_bytes;
                }
            }
            if (request_quad_dual) {
                ret = hbprobe_la_word_rle_scan_16x4_quad_u64_dual(
                    raw, group_count, quad_rle_mask, stats,
                    worker0, worker1, &ctx0, &ctx1);
                if (ret != ESP_OK) {
                    current.last_error = (uint32_t)ret;
                }
            } else if (can_use_quad_u64_fast) {
                hbprobe_la_word_rle_scan_16x4_quad_u64_fast_range(
                    raw, group_count, 0U, logical_lane_count,
                    quad_rle_mask, stats);
            } else {
                current.last_error = (uint32_t)ESP_ERR_INVALID_ARG;
                ret = ESP_ERR_INVALID_ARG;
            }
            for (uint32_t lane = 0; lane < logical_lane_count; lane++) {
                if ((quad_rle_mask & (1UL << lane)) != 0U) {
                    hbprobe_la_word_rle_finalize(&stats[lane]);
                }
            }
        } else if (request_dual) {
            if (request_entropy) {
                rle_mask = hbprobe_la_word_rle_estimate_16x4_u64_mask(
                    raw, group_count, current.active_channels);
            }
            for (uint32_t ch = 0; ch < current.active_channels; ch++) {
                if ((rle_mask & (1UL << ch)) == 0U) {
                    stats[ch].rle_len = channel_bytes;
                }
            }
            ret = hbprobe_la_word_rle_scan_16x4_group_u64_dual(
                raw, group_count, rle_mask, stats, worker0, worker1, &ctx0, &ctx1);
            if (ret != ESP_OK) {
                current.last_error = (uint32_t)ret;
            }
        } else if (use_u64_fast) {
            hbprobe_la_word_rle_scan_16x4_group_u64_fast(raw, group_count, stats);
        } else {
            hbprobe_la_word_rle_scan_16x4_group_words(raw, group_count,
                                                      s_word_rle_bench_word_bits,
                                                      current.active_channels, stats);
            for (uint32_t ch = 0; ch < current.active_channels; ch++) {
                hbprobe_la_word_rle_finalize(&stats[ch]);
            }
        }
        const uint32_t scan_us = (uint32_t)(esp_timer_get_time() - scan_start);
        if (ret != ESP_OK) {
            last = current;
            break;
        }

        for (uint32_t lane = 0; lane < logical_lane_count; lane++) {
            current.all_zero_words += stats[lane].all_zero_words;
            current.all_one_words += stats[lane].all_one_words;
            current.mixed_words += stats[lane].mixed_words;
            current.total_run_count += stats[lane].run_count;
            if (stats[lane].run_count < current.min_channel_runs) {
                current.min_channel_runs = stats[lane].run_count;
            }
            if (stats[lane].run_count > current.max_channel_runs) {
                current.max_channel_runs = stats[lane].run_count;
            }
            if (lane == 0U) {
                current.ch0_runs = stats[lane].run_count;
            } else if (lane == 1U) {
                current.ch1_runs = stats[lane].run_count;
            } else if (lane == 2U) {
                current.ch2_runs = stats[lane].run_count;
            } else if (lane == 3U) {
                current.ch3_runs = stats[lane].run_count;
            }
            if (stats[lane].rle_len < channel_bytes) {
                current.rle_channel_count++;
                current.rle_channel_mask |= (1UL << lane);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + stats[lane].rle_len;
            } else {
                current.raw_channel_count++;
                current.raw_channel_mask |= (1UL << lane);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes;
            }
        }
        if (current.min_channel_runs == UINT32_MAX) {
            current.min_channel_runs = 0U;
        }
        current.word_change_count = current.total_run_count > current.active_channels ?
            current.total_run_count - current.active_channels : 0U;
        current.compression_ratio_x1000 = current.rle_payload_len ?
            (uint32_t)(((uint64_t)current.raw_payload_len * 1000ULL) /
                       current.rle_payload_len) : 0U;

        total_us += scan_us;
        if (scan_us > max_us) {
            max_us = scan_us;
        }
        last = current;
    }

    if (request_dual || request_pair_dual || request_quad_dual) {
        ctx0.stop = true;
        ctx1.stop = true;
        (void)ulTaskNotifyTake(pdTRUE, 0);
        xTaskNotifyGive(worker0);
        xTaskNotifyGive(worker1);
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    }

    *info = last;
    info->word_path = s_word_rle_bench_path;
    info->transform_match = 1U;
    info->transform_mismatch_index = UINT32_MAX;
    info->checksum = hbprobe_la_checksum32(raw, bytes_scanned);
    info->scan_total_us = total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)total_us;
    info->scan_avg_us = iterations ? (uint32_t)(total_us / iterations) : 0U;
    info->scan_max_us = max_us;
    info->scan_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, total_us);
    info->copy_avg_us = 0U;
    info->copy_max_us = 0U;
    info->copy_total_us = 0U;
    info->copy_bytes_per_sec = 0U;
    info->rle_only_avg_us = info->scan_avg_us;
    info->rle_only_max_us = info->scan_max_us;
    info->rle_only_total_us = info->scan_total_us;
    info->rle_only_bytes_per_sec = info->scan_bytes_per_sec;
    const uint64_t input_bps = (uint64_t)info->sample_rate_hz * 2ULL;
    info->block_interval_us = input_bps ?
        (uint32_t)(((uint64_t)bytes_scanned * 1000000ULL + input_bps - 1ULL) /
                   input_bps) : 0U;
    info->realtime_margin_x1000 = info->scan_avg_us ?
        (uint32_t)(((uint64_t)info->block_interval_us * 1000ULL) /
                   info->scan_avg_us) : 0U;

    heap_caps_free(raw);
    if (ret != ESP_OK) {
        info->last_error = (uint32_t)ret;
    }
    return ret;
}

static esp_err_t hbprobe_la_run_word_rle_prle_pair_frame_ab_bench(
    hbprobe_la_word_rle_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_WORD_RLE_BENCH_MAGIC;
    info->version = 1U;
    info->data_width = s_raw_mem_data_width;
    info->layout = s_raw_mem_bitscrambler_layout;
    info->word_bits = 64U;
    info->iterations = s_word_rle_bench_iterations;
    info->sample_rate_hz = s_rle_bench_sample_rate_hz ?
        s_rle_bench_sample_rate_hz : HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
    info->active_channels = s_rle_bench_active_channels ?
        s_rle_bench_active_channels : HBPROBE_LA_CHANNEL_COUNT;
    info->word_path = HBPROBE_LA_WORD_RLE_PATH_PRLE_PAIR_FRAME_AB;
    info->transform_match = 1U;
    info->transform_mismatch_index = UINT32_MAX;
    info->group_bytes = 8U;
    info->samples_per_group = 4U;

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_OK;
    }
    if (info->data_width != 16U ||
        info->layout != HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S ||
        info->active_channels < HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS ||
        info->active_channels > HBPROBE_LA_PRLE_BENCH_MAX_ACTIVE_CHANNELS) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_OK;
    }

    uint32_t bytes_scanned = s_word_rle_bench_internal_bytes ?
        s_word_rle_bench_internal_bytes : HBPROBE_LA_PRLE_ZC_BLOCK_BYTES;
    if (bytes_scanned > HBPROBE_LA_PRLE_ZC_BLOCK_BYTES) {
        bytes_scanned = HBPROBE_LA_PRLE_ZC_BLOCK_BYTES;
    }
    bytes_scanned = (bytes_scanned + 63U) & ~63U;
    if (bytes_scanned == 0U ||
        HBPROBE_LA_FRAME_HEADER_SIZE + bytes_scanned >
        HBPROBE_LA_PRLE_ZC_FRAME_BYTES) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
        return ESP_OK;
    }

    uint32_t iterations = s_word_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;

    uint8_t *raw = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                           bytes_scanned,
                                           MALLOC_CAP_INTERNAL |
                                           MALLOC_CAP_8BIT);
    uint8_t *frame = s_prle_static_frame;
    uint8_t *expected = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                HBPROBE_LA_PRLE_ZC_FRAME_BYTES,
                                                MALLOC_CAP_SPIRAM |
                                                MALLOC_CAP_8BIT);
    if (raw == NULL || frame == NULL || expected == NULL) {
        heap_caps_free(raw);
        heap_caps_free(expected);
        info->last_error = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_OK;
    }

    hbprobe_la_rle_bench_fill_spi(raw, bytes_scanned,
                                  HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S,
                                  info->sample_rate_hz,
                                  s_rle_bench_spi_clock_hz,
                                  info->active_channels,
                                  s_rle_bench_spi_burst_bytes,
                                  s_rle_bench_spi_gap_bits);
    info->bytes_scanned = bytes_scanned;
    info->payload_size = bytes_scanned;
    info->bytes_observed = bytes_scanned;
    info->group_count = bytes_scanned / 8U;
    info->sample_count = info->group_count * 4U;
    info->channel_bytes = info->group_count;
    info->word_bytes = 8U;
    info->word_count_per_channel = info->group_count / 8U;
    info->total_words = info->word_count_per_channel *
                        ((info->active_channels + 1U) / 2U);
    info->internal_chunk_bytes = bytes_scanned;
    info->raw_payload_len = bytes_scanned;
    info->checksum = hbprobe_la_checksum32(raw, bytes_scanned);

    const uint32_t saved_frame_bytes = s_prle_frame_bytes;
    const uint32_t saved_sample_rate = s_sample_rate_hz;
    hbprobe_la_prle_bench_info_t saved_prle_info = s_prle_info;
    s_prle_frame_bytes = HBPROBE_LA_PRLE_ZC_FRAME_BYTES;
    s_sample_rate_hz = info->sample_rate_hz;
    s_prle_info.raw_overflow = 0U;
    s_prle_info.bytes_observed = bytes_scanned;

    uint64_t current_total_us = 0ULL;
    uint64_t exact_total_us = 0ULL;
    uint64_t exact_plan_total_us = 0ULL;
    uint64_t exact_emit_total_us = 0ULL;
    uint32_t current_max_us = 0U;
    uint32_t exact_max_us = 0U;
    uint32_t exact_plan_max_us = 0U;
    uint32_t exact_emit_max_us = 0U;
    uint32_t current_len = 0U;
    uint32_t exact_len = 0U;
    uint32_t completed = 0U;

    for (uint32_t iter = 0; iter < iterations; iter++) {
        hbprobe_la_comp_block_t block = {
            .data = frame,
            .len = 0U,
            .sequence = iter,
        };
        memset(frame, 0, HBPROBE_LA_PRLE_ZC_FRAME_BYTES);
        const int64_t current_start = esp_timer_get_time();
        bool current_ok = hbprobe_la_prle_encode_pair_word_rle_frame(
            raw, bytes_scanned, &block, info->active_channels, false, 0U, 0U);
        const uint32_t current_us =
            (uint32_t)(esp_timer_get_time() - current_start);
        if (!current_ok || block.len == 0U ||
            block.len > HBPROBE_LA_PRLE_ZC_FRAME_BYTES) {
            info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
            break;
        }
        current_len = (uint32_t)block.len;
        memcpy(expected, frame, current_len);
        info->rle_channel_mask = s_prle_info.last_rle_mask;
        info->raw_channel_mask = s_prle_info.last_raw_mask;
        info->rle_channel_count = __builtin_popcount(info->rle_channel_mask);
        info->raw_channel_count = __builtin_popcount(info->raw_channel_mask);

        uint32_t plan_us = 0U;
        uint32_t emit_us = 0U;
        block.len = 0U;
        block.sequence = iter;
        memset(frame, 0, HBPROBE_LA_PRLE_ZC_FRAME_BYTES);
        const int64_t exact_start = esp_timer_get_time();
        bool exact_ok = hbprobe_la_prle_encode_pair_word_rle_frame_exact(
            raw, bytes_scanned, &block, info->active_channels, false, 0U,
            &plan_us, &emit_us);
        const uint32_t exact_us =
            (uint32_t)(esp_timer_get_time() - exact_start);
        if (!exact_ok || block.len == 0U ||
            block.len > HBPROBE_LA_PRLE_ZC_FRAME_BYTES) {
            info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
            info->transform_match = 0U;
            break;
        }
        exact_len = (uint32_t)block.len;
        if (exact_len != current_len ||
            memcmp(frame, expected, current_len) != 0) {
            info->transform_match = 0U;
            uint32_t mismatch = 0U;
            const uint32_t limit = exact_len < current_len ? exact_len : current_len;
            while (mismatch < limit && frame[mismatch] == expected[mismatch]) {
                mismatch++;
            }
            info->transform_mismatch_index = mismatch;
            info->transform_expected =
                mismatch < current_len ? expected[mismatch] : 0xFFFFFFFFU;
            info->transform_actual =
                mismatch < exact_len ? frame[mismatch] : 0xFFFFFFFFU;
            info->last_error = (uint32_t)ESP_ERR_INVALID_RESPONSE;
            break;
        }

        completed++;
        current_total_us += current_us;
        exact_total_us += exact_us;
        exact_plan_total_us += plan_us;
        exact_emit_total_us += emit_us;
        if (current_us > current_max_us) {
            current_max_us = current_us;
        }
        if (exact_us > exact_max_us) {
            exact_max_us = exact_us;
        }
        if (plan_us > exact_plan_max_us) {
            exact_plan_max_us = plan_us;
        }
        if (emit_us > exact_emit_max_us) {
            exact_emit_max_us = emit_us;
        }
    }

    s_prle_info = saved_prle_info;
    s_prle_frame_bytes = saved_frame_bytes;
    s_sample_rate_hz = saved_sample_rate;

    info->frame_current_len = current_len;
    info->frame_exact_len = exact_len;
    info->rle_payload_len = current_len > HBPROBE_LA_FRAME_HEADER_SIZE ?
        current_len - HBPROBE_LA_FRAME_HEADER_SIZE : 0U;
    info->compression_ratio_x1000 = current_len ?
        (uint32_t)(((uint64_t)bytes_scanned * 1000ULL) / current_len) : 0U;
    info->frame_current_total_us =
        current_total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)current_total_us;
    info->frame_current_avg_us = completed ?
        (uint32_t)(current_total_us / completed) : 0U;
    info->frame_current_max_us = current_max_us;
    info->frame_exact_total_us =
        exact_total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)exact_total_us;
    info->frame_exact_avg_us = completed ?
        (uint32_t)(exact_total_us / completed) : 0U;
    info->frame_exact_max_us = exact_max_us;
    info->frame_exact_plan_avg_us = completed ?
        (uint32_t)(exact_plan_total_us / completed) : 0U;
    info->frame_exact_plan_max_us = exact_plan_max_us;
    info->frame_exact_emit_avg_us = completed ?
        (uint32_t)(exact_emit_total_us / completed) : 0U;
    info->frame_exact_emit_max_us = exact_emit_max_us;
    info->frame_exact_speedup_x1000 = info->frame_exact_avg_us ?
        (uint32_t)(((uint64_t)info->frame_current_avg_us * 1000ULL) /
                   info->frame_exact_avg_us) : 0U;

    info->scan_total_us = info->frame_current_total_us;
    info->scan_avg_us = info->frame_current_avg_us;
    info->scan_max_us = info->frame_current_max_us;
    info->scan_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * completed,
                            current_total_us);
    info->copy_total_us = info->frame_exact_total_us;
    info->copy_avg_us = info->frame_exact_avg_us;
    info->copy_max_us = info->frame_exact_max_us;
    info->copy_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * completed,
                            exact_total_us);
    info->rle_only_total_us =
        exact_plan_total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)exact_plan_total_us;
    info->rle_only_avg_us = completed ?
        (uint32_t)(exact_plan_total_us / completed) : 0U;
    info->rle_only_max_us = exact_plan_max_us;
    info->rle_only_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * completed,
                            exact_plan_total_us);
    const uint64_t input_bps = (uint64_t)info->sample_rate_hz * 2ULL;
    info->block_interval_us = input_bps ?
        (uint32_t)(((uint64_t)bytes_scanned * 1000000ULL + input_bps - 1ULL) /
                   input_bps) : 0U;
    info->realtime_margin_x1000 = info->frame_exact_avg_us ?
        (uint32_t)(((uint64_t)info->block_interval_us * 1000ULL) /
                   info->frame_exact_avg_us) : 0U;

    heap_caps_free(raw);
    heap_caps_free(expected);
    return ESP_OK;
}

static esp_err_t hbprobe_la_run_word_rle_bench(hbprobe_la_word_rle_bench_info_t *info)
{
    if (s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_PRLE_PAIR_FRAME_AB) {
        return hbprobe_la_run_word_rle_prle_pair_frame_ab_bench(info);
    }
    if (s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT_DUAL ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_GROUP_WORD_DIRECT_DUAL_ENTROPY ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_PAIR_WORD_DIRECT ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_PAIR_WORD_DIRECT_DUAL_ENTROPY ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT ||
        s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_QUAD_WORD_DIRECT_DUAL_ENTROPY) {
        return hbprobe_la_run_word_rle_group_word_bench(info);
    }
    if (s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_DMA2D_PAIR_GATHER) {
        return hbprobe_la_run_word_rle_dma2d_pair_bench(info);
    }
    if (s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_DMA2D_4BPP_GATHER) {
        return hbprobe_la_run_word_rle_dma2d_4bpp_bench(info);
    }
    if (s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_CPU_DEINTERLEAVE_BS) {
        return hbprobe_la_run_word_rle_cpu_deint_bs_bench(info);
    }
    if (s_word_rle_bench_path == HBPROBE_LA_WORD_RLE_PATH_CPU_CHANNEL_MAJOR_PACK) {
        return hbprobe_la_run_word_rle_cpu_channel_major_pack_bench(info);
    }

    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_WORD_RLE_BENCH_MAGIC;
    info->version = 1U;
    info->data_width = s_raw_mem_data_width;
    info->layout = s_raw_mem_bitscrambler_layout;
    info->word_bits = s_word_rle_bench_word_bits;
    info->iterations = s_word_rle_bench_iterations;
    info->sample_rate_hz = s_rle_bench_sample_rate_hz;
    info->active_channels = s_rle_bench_active_channels;
    info->word_path = HBPROBE_LA_WORD_RLE_PATH_CHANNEL_MAJOR_DIRECT;
    info->transform_match = 1U;
    info->transform_mismatch_index = UINT32_MAX;
    info->group_bytes = 8U;
    info->samples_per_group = s_raw_mem_bitscrambler_layout ==
        HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S ? 8U : 4U;

    if (s_active) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (!hbprobe_la_raw_mem_format_valid(s_raw_mem_data_width,
                                         s_raw_mem_bitscrambler_layout)) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }
    if (s_word_rle_bench_word_bits != 8U &&
        s_word_rle_bench_word_bits != 16U &&
        s_word_rle_bench_word_bits != 32U &&
        s_word_rle_bench_word_bits != 64U) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t max_channels =
        hbprobe_la_rle_bench_layout_channels(s_raw_mem_bitscrambler_layout);
    if (info->active_channels == 0U || info->active_channels > max_channels) {
        info->active_channels = max_channels;
    }
    if (info->sample_rate_hz == 0U) {
        info->sample_rate_hz = HBPROBE_LA_RLE_BENCH_DEFAULT_SAMPLE_RATE_HZ;
    }
    const uint32_t word_bytes = s_word_rle_bench_word_bits / 8U;
    const uint32_t alignment =
        hbprobe_la_word_rle_alignment_bytes(s_raw_mem_bitscrambler_layout,
                                            s_word_rle_bench_word_bits);
    uint32_t bytes_scanned = s_word_rle_bench_internal_bytes ?
        s_word_rle_bench_internal_bytes : HBPROBE_LA_WORD_RLE_INTERNAL_CHUNK_BYTES;
    if (bytes_scanned > HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES) {
        bytes_scanned = HBPROBE_LA_WORD_RLE_INTERNAL_MAX_BYTES;
    }
    bytes_scanned = (bytes_scanned + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    bytes_scanned &= ~(alignment - 1U);
    if (bytes_scanned == 0U) {
        info->last_error = (uint32_t)ESP_ERR_INVALID_SIZE;
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t *raw = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                           bytes_scanned,
                                           MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (raw == NULL) {
        info->last_error = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }

    hbprobe_la_rle_bench_fill_spi(raw, bytes_scanned, s_raw_mem_bitscrambler_layout,
                                  info->sample_rate_hz, s_rle_bench_spi_clock_hz,
                                  info->active_channels, s_rle_bench_spi_burst_bytes,
                                  s_rle_bench_spi_gap_bits);
    info->payload_size = bytes_scanned;
    info->bytes_observed = bytes_scanned;
    info->checksum = hbprobe_la_checksum32(raw, bytes_scanned);

    uint64_t total_us = 0;
    uint64_t copy_total_us = 0;
    uint64_t rle_total_us = 0;
    uint32_t max_us = 0;
    uint32_t copy_max_us = 0;
    uint32_t rle_max_us = 0;
    uint32_t iterations = s_word_rle_bench_iterations;
    if (iterations == 0U) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_LA_WORD_RLE_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;

    const uint32_t group_count = bytes_scanned / 8U;
    const uint32_t sample_count = group_count * info->samples_per_group;
    const uint32_t channel_bytes =
        hbprobe_la_word_rle_channel_bytes(s_raw_mem_bitscrambler_layout,
                                          group_count);
    const uint32_t word_count_per_channel = channel_bytes / word_bytes;
    const uint32_t channel_major_bytes = channel_bytes * info->active_channels;
    uint8_t *channel_major = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                     channel_major_bytes,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_8BIT);
    if (channel_major == NULL) {
        heap_caps_free(raw);
        info->last_error = (uint32_t)ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }
    hbprobe_la_word_rle_bench_info_t last = *info;

    for (uint32_t iter = 0; iter < iterations; iter++) {
        hbprobe_la_word_rle_bench_info_t current = *info;
        current.bytes_scanned = bytes_scanned;
        current.group_count = group_count;
        current.sample_count = sample_count;
        current.channel_bytes = channel_bytes;
        current.word_bytes = word_bytes;
        current.word_count_per_channel = word_count_per_channel;
        current.total_words = word_count_per_channel * current.active_channels;
        current.min_channel_runs = UINT32_MAX;
        current.raw_payload_len =
            current.active_channels * (HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes);
        current.internal_chunk_bytes = bytes_scanned;

        const int64_t copy_start = esp_timer_get_time();
        if (s_raw_mem_bitscrambler_layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
            hbprobe_la_word_rle_build_8x8_channel_major(raw, channel_major,
                                                        group_count,
                                                        current.active_channels);
        } else {
            hbprobe_la_word_rle_build_16x4_channel_major(raw, channel_major,
                                                         group_count,
                                                         current.active_channels);
        }
        const uint32_t copy_us = (uint32_t)(esp_timer_get_time() - copy_start);

        hbprobe_la_word_rle_channel_stats_t stats[HBPROBE_LA_CHANNEL_COUNT];
        memset(stats, 0, sizeof(stats));
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            stats[ch].word_bytes = word_bytes;
        }

        const int64_t rle_start = esp_timer_get_time();
        hbprobe_la_word_rle_scan_channel_major(channel_major, channel_bytes,
                                               s_word_rle_bench_word_bits,
                                               current.active_channels, stats);
        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            hbprobe_la_word_rle_finalize(&stats[ch]);
        }
        const uint32_t rle_us = (uint32_t)(esp_timer_get_time() - rle_start);

        for (uint32_t ch = 0; ch < current.active_channels; ch++) {
            current.all_zero_words += stats[ch].all_zero_words;
            current.all_one_words += stats[ch].all_one_words;
            current.mixed_words += stats[ch].mixed_words;
            current.total_run_count += stats[ch].run_count;
            if (stats[ch].run_count < current.min_channel_runs) {
                current.min_channel_runs = stats[ch].run_count;
            }
            if (stats[ch].run_count > current.max_channel_runs) {
                current.max_channel_runs = stats[ch].run_count;
            }
            if (ch == 0U) {
                current.ch0_runs = stats[ch].run_count;
            } else if (ch == 1U) {
                current.ch1_runs = stats[ch].run_count;
            } else if (ch == 2U) {
                current.ch2_runs = stats[ch].run_count;
            } else if (ch == 3U) {
                current.ch3_runs = stats[ch].run_count;
            }
            if (stats[ch].rle_len < channel_bytes) {
                current.rle_channel_count++;
                current.rle_channel_mask |= (1UL << ch);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + stats[ch].rle_len;
            } else {
                current.raw_channel_count++;
                current.raw_channel_mask |= (1UL << ch);
                current.rle_payload_len += HBPROBE_LA_CHANNEL_HEADER_SIZE + channel_bytes;
            }
        }
        if (current.min_channel_runs == UINT32_MAX) {
            current.min_channel_runs = 0U;
        }
        current.word_change_count = current.total_run_count > current.active_channels ?
            current.total_run_count - current.active_channels : 0U;
        current.compression_ratio_x1000 = current.rle_payload_len ?
            (uint32_t)(((uint64_t)current.raw_payload_len * 1000ULL) /
                       current.rle_payload_len) : 0U;
        const uint32_t elapsed_us = copy_us + rle_us;
        copy_total_us += copy_us;
        rle_total_us += rle_us;
        if (copy_us > copy_max_us) {
            copy_max_us = copy_us;
        }
        if (rle_us > rle_max_us) {
            rle_max_us = rle_us;
        }
        total_us += elapsed_us;
        if (elapsed_us > max_us) {
            max_us = elapsed_us;
        }
        last = current;
    }

    *info = last;
    info->scan_total_us = total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)total_us;
    info->scan_avg_us = iterations ? (uint32_t)(total_us / iterations) : 0U;
    info->scan_max_us = max_us;
    info->scan_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, total_us);
    info->copy_avg_us = iterations ? (uint32_t)(copy_total_us / iterations) : 0U;
    info->copy_max_us = copy_max_us;
    info->copy_total_us = copy_total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)copy_total_us;
    info->copy_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, copy_total_us);
    info->rle_only_avg_us = iterations ? (uint32_t)(rle_total_us / iterations) : 0U;
    info->rle_only_max_us = rle_max_us;
    info->rle_only_total_us = rle_total_us > UINT32_MAX ? UINT32_MAX : (uint32_t)rle_total_us;
    info->rle_only_bytes_per_sec =
        hbprobe_la_rate_u32((uint64_t)bytes_scanned * iterations, rle_total_us);
    const uint64_t bytes_per_sample = ((uint64_t)info->data_width + 7ULL) / 8ULL;
    const uint64_t input_bps = info->sample_rate_hz ?
        (uint64_t)info->sample_rate_hz * bytes_per_sample : 0ULL;
    info->block_interval_us = input_bps ?
        (uint32_t)(((uint64_t)bytes_scanned * 1000000ULL + input_bps - 1ULL) /
                   input_bps) : 0U;
    info->realtime_margin_x1000 = info->scan_avg_us ?
        (uint32_t)(((uint64_t)info->block_interval_us * 1000ULL) /
                   info->scan_avg_us) : 0U;
    heap_caps_free(channel_major);
    heap_caps_free(raw);
    return ESP_OK;
}

static esp_err_t hbprobe_la_select_raw_pack_impl(void)
{
#if HBPROBE_LA_USE_REFERENCE_RAW_PACK
    s_raw_pack_selected_impl = HBPROBE_LA_RAW_PACK_IMPL_REFERENCE;
    s_raw_pack_validated = true;
    return ESP_OK;
#else
    if (s_raw_pack_validated) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(hbprobe_la_init_raw_pair_lut(), TAG, "init raw pack LUT failed");

    const uint32_t patterns[] = { 0U, 2U, 3U };
    uint64_t ref_total = 0;
    uint64_t direct_total = 0;
    uint64_t lut_total = 0;
    for (uint32_t i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
        hbprobe_la_pack_bench_info_t info;
        esp_err_t ret = hbprobe_la_run_pack_bench(patterns[i], 80U, &info);
        ESP_RETURN_ON_ERROR(ret, TAG, "raw pack benchmark failed");
        ESP_RETURN_ON_FALSE(info.direct_match == 1U && info.lut_match == 1U,
                            ESP_ERR_INVALID_RESPONSE, TAG,
                            "raw pack benchmark mismatch");
        ref_total += info.ref_avg_us;
        direct_total += info.direct_avg_us;
        lut_total += info.lut_avg_us;
    }

    uint32_t selected = HBPROBE_LA_RAW_PACK_IMPL_REFERENCE;
    uint64_t best = ref_total;
    if (direct_total < best) {
        selected = HBPROBE_LA_RAW_PACK_IMPL_DIRECT;
        best = direct_total;
    }
    if (lut_total < best) {
        selected = HBPROBE_LA_RAW_PACK_IMPL_LUT;
        best = lut_total;
    }

    s_raw_pack_selected_impl = selected;
    s_raw_pack_validated = true;
    s_counters.raw_pack_impl = selected;
    s_counters.raw_pack_validated = 1U;
    if (selected != HBPROBE_LA_RAW_PACK_IMPL_LUT) {
        hbprobe_la_free_raw_pair_lut();
    }
    ESP_LOGI(TAG, "raw pack selected impl=%" PRIu32
             " totals_us ref=%" PRIu64 " direct=%" PRIu64 " lut=%" PRIu64,
             selected, ref_total, direct_total, lut_total);
    return ESP_OK;
#endif
}

static void hbprobe_la_free_comp_block(uint32_t idx)
{
    if (idx >= HBPROBE_LA_COMP_BLOCK_COUNT) {
        return;
    }
    s_comp_blocks[idx].len = 0;
    s_comp_blocks[idx].state = HBPROBE_LA_BLOCK_FREE;
    hbprobe_la_note_comp_free();
    (void)xQueueSend(s_comp_free_q, &idx, 0);
}

static void hbprobe_la_free_usb_block(uint32_t idx)
{
    if (idx >= HBPROBE_LA_USB_BLOCK_COUNT) {
        return;
    }
    bool do_queue = true;
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_usb_blocks[idx].state == HBPROBE_LA_BLOCK_FREE) {
        s_counters.usb_double_free_detected++;
        do_queue = false;
    } else {
        s_usb_blocks[idx].len = 0;
        s_usb_blocks[idx].frames = 0;
        s_usb_blocks[idx].generation = 0;
        s_usb_blocks[idx].state = HBPROBE_LA_BLOCK_FREE;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
    if (!do_queue) {
        return;
    }
    hbprobe_la_note_usb_free();
    (void)xQueueSend(s_usb_free_q, &idx, 0);
}

static void hbprobe_la_free_raw_block(uint32_t idx)
{
    if (idx >= HBPROBE_LA_RAW_BLOCK_COUNT) {
        return;
    }
    s_raw_blocks[idx].len = 0;
    hbprobe_la_note_raw_free();
    (void)xQueueSend(s_raw_free_q, &idx, 0);
}

static esp_err_t hbprobe_la_wait_usb_idle(TickType_t timeout_ticks)
{
    const TickType_t start = xTaskGetTickCount();
    while (s_usb_inflight || s_usb_blocks_in_use != 0U) {
        if ((xTaskGetTickCount() - start) >= timeout_ticks) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return ESP_OK;
}

static void IRAM_ATTR hbprobe_la_raw_mem_request_stop_from_isr(uint32_t reason,
                                                              BaseType_t *hp_task_woken)
{
    if (s_raw_mem_stop_requested) {
        return;
    }
    hbprobe_la_marker_set(HBPROBE_LA_MARKER_STOP_LATENCY);
    s_raw_mem_stop_requested = true;
    s_raw_mem_stop_request_us = esp_timer_get_time();
    s_counters.raw_mem_stop_request_us = (uint64_t)s_raw_mem_stop_request_us;
    s_counters.raw_mem_stop_requested_from_isr = 1;
    s_counters.raw_mem_auto_stop_reason = reason;
    s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_AUTO_STOP_REQUESTED;
    if (s_raw_mem_stop_task != NULL) {
        vTaskNotifyGiveFromISR(s_raw_mem_stop_task, hp_task_woken);
    }
}

static void hbprobe_la_raw_mem_request_stop_from_task(uint32_t reason)
{
    if (s_raw_mem_stop_requested) {
        return;
    }
    s_raw_mem_stop_requested = true;
    s_raw_mem_stop_request_us = esp_timer_get_time();
    s_counters.raw_mem_stop_request_us = (uint64_t)s_raw_mem_stop_request_us;
    s_counters.raw_mem_auto_stop_reason = reason;
    s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_AUTO_STOP_REQUESTED;
    if (s_raw_mem_stop_task != NULL) {
        xTaskNotifyGive(s_raw_mem_stop_task);
    } else if (s_active) {
        (void)hbprobe_la_stop();
    }
}

static void IRAM_ATTR hbprobe_la_prle_request_stop_from_isr(BaseType_t *hp_task_woken)
{
    if (s_prle_stop_requested) {
        return;
    }
    s_prle_stop_requested = true;
    s_prle_info.stop_requested = 1U;
    if (s_prle_stop_task != NULL) {
        vTaskNotifyGiveFromISR(s_prle_stop_task, hp_task_woken);
    }
}

static void hbprobe_la_prle_request_stop_from_task(void)
{
    if (s_prle_stop_requested) {
        return;
    }
    s_prle_stop_requested = true;
    s_prle_info.stop_requested = 1U;
    if (s_prle_stop_task != NULL) {
        xTaskNotifyGive(s_prle_stop_task);
    } else if (s_active && s_bench_mode == HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM &&
               xTaskGetCurrentTaskHandle() != s_prle_encode_task) {
        (void)hbprobe_la_stop();
    }
}

static void hbprobe_la_prle_return_raw_block(uint32_t idx)
{
    if (idx >= HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT) {
        return;
    }
    s_prle_raw_blocks[idx].len = 0;
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_prle_raw_blocks_in_use > 0U) {
        s_prle_raw_blocks_in_use--;
    }
    portEXIT_CRITICAL(&s_la_state_lock);
    (void)xQueueSend(s_prle_raw_free_q, &idx, 0);
}

static void IRAM_ATTR hbprobe_la_prle_partial_from_isr(const parlio_rx_event_data_t *edata,
                                                       uint32_t *copied_bytes,
                                                       BaseType_t *hp_task_woken)
{
    if (copied_bytes != NULL) {
        *copied_bytes = 0;
    }
    if (edata == NULL || edata->data == NULL || edata->recv_bytes == 0U) {
        s_prle_info.raw_overflow++;
        s_counters.rx_overflow++;
        return;
    }

    const uint32_t recv_bytes = (uint32_t)edata->recv_bytes;
    s_prle_info.bytes_observed += recv_bytes;
    if (s_prle_stop_requested) {
        s_prle_info.late_callback_count++;
        return;
    }

    if (hbprobe_la_prle_direct_mode()) {
        hbprobe_la_marker_set(HBPROBE_LA_MARKER_CALLBACK);
        const uintptr_t data_addr = (uintptr_t)edata->data;
        const uintptr_t data_end = data_addr + edata->recv_bytes;
        const uintptr_t payload_addr = (uintptr_t)s_prle_direct_payload;
        const uintptr_t payload_end = payload_addr + s_prle_direct_payload_bytes;
        if (s_prle_direct_payload == NULL || s_prle_direct_payload_bytes == 0U ||
            data_end < data_addr || data_addr < payload_addr || data_end > payload_end) {
            s_prle_info.direct_edata_out_of_range_count++;
        }

        if (!s_prle_direct_origin_valid &&
            s_prle_direct_payload != NULL &&
            s_prle_direct_payload_bytes != 0U &&
            s_prle_direct_block_bytes != 0U &&
            s_prle_direct_block_count != 0U &&
            data_addr >= payload_addr && data_addr < payload_end) {
            const uint32_t origin_offset =
                (uint32_t)(data_addr - payload_addr);
            const uint32_t block_bytes = s_prle_direct_block_bytes;
            const uint32_t payload_bytes = s_prle_direct_payload_bytes;
            uint32_t next_start = origin_offset;
            if ((next_start % block_bytes) != 0U) {
                next_start = ((next_start / block_bytes) + 1U) * block_bytes;
                if (next_start >= payload_bytes) {
                    next_start = 0U;
                }
            }
            uint32_t next_end = next_start + block_bytes;
            if (next_end >= payload_bytes) {
                next_end -= payload_bytes;
            }
            uint32_t first_distance =
                (next_end + payload_bytes - origin_offset) % payload_bytes;
            if (first_distance == 0U) {
                first_distance = payload_bytes;
            }
            s_prle_direct_origin_offset = origin_offset;
            s_prle_direct_next_block_idx = next_start / block_bytes;
            s_prle_direct_next_block_byte =
                s_prle_direct_warmup_bytes + first_distance;
            s_prle_direct_origin_valid = true;
        }

        const uint32_t queue_start = esp_cpu_get_cycle_count();
        const uint32_t completed_before = s_prle_direct_completed_blocks;
        while (s_prle_direct_block_bytes != 0U &&
               s_prle_direct_origin_valid &&
               s_prle_info.bytes_observed >= s_prle_direct_next_block_byte) {
            const uint32_t block_seq = s_prle_direct_completed_blocks;
            const uint32_t block_idx =
                s_prle_direct_next_block_idx < s_prle_direct_block_count ?
                s_prle_direct_next_block_idx : 0U;
            const uint32_t outstanding =
                s_prle_direct_completed_blocks - s_prle_direct_encoded_blocks;
            if (outstanding >= s_prle_direct_block_count) {
                s_prle_info.direct_overwrite_risk_count++;
                s_prle_info.raw_overflow++;
                s_counters.rx_overflow++;
                break;
            }
            const bool block_worker_mode = hbprobe_la_prle_block_worker_mode();
            const uint32_t route_worker =
                (block_worker_mode &&
                 !HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT &&
                 !HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE &&
                 HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT > 1U) ?
                (block_seq % HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT) : 0U;
            QueueHandle_t ready_q = block_worker_mode ?
                s_prle_block_ready_q[route_worker] : s_prle_raw_ready_q;
            hbprobe_la_prle_block_work_item_t work_item = {
                .idx = block_idx,
                .sequence = block_seq,
            };
            if (ready_q == NULL ||
                (block_worker_mode ?
                 xQueueSendFromISR(ready_q, &work_item, hp_task_woken) :
                 xQueueSendFromISR(ready_q, &block_idx, hp_task_woken)) != pdTRUE) {
                s_prle_info.raw_overflow++;
                s_counters.rx_overflow++;
                break;
            }
            if (block_worker_mode) {
                uint32_t routed = __atomic_add_fetch(
                    &s_prle_block_worker_route_count[route_worker], 1U,
                    __ATOMIC_RELAXED);
                uint32_t consumed = HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE ?
                    (s_prle_block_worker_consumed_count[0] +
                     s_prle_block_worker_consumed_count[1]) :
                    s_prle_block_worker_consumed_count[route_worker];
                uint32_t pending = routed >= consumed ? routed - consumed : 0U;
                if (pending > s_prle_block_worker_queue_high_watermark[route_worker]) {
                    s_prle_block_worker_queue_high_watermark[route_worker] = pending;
                }
            }
            s_prle_direct_completed_blocks++;
            s_prle_info.direct_completed_blocks = s_prle_direct_completed_blocks;
            uint32_t queue_depth = s_prle_direct_completed_blocks - s_prle_direct_encoded_blocks;
            if (queue_depth > s_prle_info.raw_queue_high_watermark) {
                s_prle_info.raw_queue_high_watermark = queue_depth;
            }
            s_prle_direct_next_block_idx++;
            if (s_prle_direct_next_block_idx >= s_prle_direct_block_count) {
                s_prle_direct_next_block_idx = 0U;
            }
            s_prle_direct_next_block_byte += s_prle_direct_block_bytes;
        }
        hbprobe_la_prle_backlog_watermark_update_from_isr();
        if (s_prle_direct_completed_blocks != completed_before) {
            hbprobe_la_prle_hot_note_cycles(
                HBPROBE_LA_PRLE_HOT_ISR_DIRECT_QUEUE,
                esp_cpu_get_cycle_count() - queue_start);
        }

        const uint64_t stop_threshold = hbprobe_la_prle_observed_stop_threshold();
        if (stop_threshold != 0ULL &&
            s_prle_info.bytes_observed >= stop_threshold) {
            hbprobe_la_prle_request_stop_from_isr(hp_task_woken);
        }
        hbprobe_la_marker_clear(HBPROBE_LA_MARKER_CALLBACK);
        return;
    }

    uint32_t idx = 0;
    if (xQueueReceiveFromISR(s_prle_raw_free_q, &idx, hp_task_woken) != pdTRUE ||
        idx >= HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT ||
        s_prle_raw_blocks[idx].data == NULL) {
        s_prle_info.raw_overflow++;
        s_counters.rx_overflow++;
        if (s_prle_info.target_bytes != 0ULL &&
            s_prle_info.bytes_observed >= s_prle_info.target_bytes) {
            hbprobe_la_prle_request_stop_from_isr(hp_task_woken);
        }
        return;
    }

    portENTER_CRITICAL_ISR(&s_la_state_lock);
    s_prle_raw_blocks_in_use++;
    if (s_prle_raw_blocks_in_use > s_prle_info.raw_queue_high_watermark) {
        s_prle_info.raw_queue_high_watermark = s_prle_raw_blocks_in_use;
    }
    portEXIT_CRITICAL_ISR(&s_la_state_lock);

    size_t copy_len = edata->recv_bytes;
    if (copy_len > HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES) {
        copy_len = HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES;
        s_prle_info.raw_overflow++;
        s_counters.rx_overflow++;
    }
    copy_len &= ~(size_t)127U;
    if (copy_len > 0U) {
        memcpy(s_prle_raw_blocks[idx].data, edata->data, copy_len);
        s_prle_raw_blocks[idx].len = copy_len;
        s_prle_info.bytes_copied += copy_len;
        if (copied_bytes != NULL) {
            *copied_bytes = (uint32_t)copy_len;
        }
        if (xQueueSendFromISR(s_prle_raw_ready_q, &idx, hp_task_woken) != pdTRUE) {
            s_prle_info.raw_overflow++;
            s_counters.rx_overflow++;
            s_prle_raw_blocks[idx].len = 0;
            portENTER_CRITICAL_ISR(&s_la_state_lock);
            if (s_prle_raw_blocks_in_use > 0U) {
                s_prle_raw_blocks_in_use--;
            }
            portEXIT_CRITICAL_ISR(&s_la_state_lock);
            (void)xQueueSendFromISR(s_prle_raw_free_q, &idx, hp_task_woken);
        }
    } else {
        portENTER_CRITICAL_ISR(&s_la_state_lock);
        if (s_prle_raw_blocks_in_use > 0U) {
            s_prle_raw_blocks_in_use--;
        }
        portEXIT_CRITICAL_ISR(&s_la_state_lock);
        (void)xQueueSendFromISR(s_prle_raw_free_q, &idx, hp_task_woken);
    }

    const uint64_t stop_threshold = hbprobe_la_prle_observed_stop_threshold();
    if (stop_threshold != 0ULL &&
        s_prle_info.bytes_observed >= stop_threshold) {
        hbprobe_la_prle_request_stop_from_isr(hp_task_woken);
    }
}

static void hbprobe_la_prle_note_time(uint32_t total_us,
                                      uint32_t encode_us,
                                      uint32_t psram_us)
{
    s_prle_info.total_avg_us =
        s_prle_info.frame_count ?
        (uint32_t)(((uint64_t)s_prle_info.total_avg_us *
                    (s_prle_info.frame_count - 1U) + total_us) /
                   s_prle_info.frame_count) : total_us;
    s_prle_info.encode_avg_us =
        s_prle_info.frame_count ?
        (uint32_t)(((uint64_t)s_prle_info.encode_avg_us *
                    (s_prle_info.frame_count - 1U) + encode_us) /
                   s_prle_info.frame_count) : encode_us;
    s_prle_info.psram_write_avg_us =
        s_prle_info.frame_count ?
        (uint32_t)(((uint64_t)s_prle_info.psram_write_avg_us *
                    (s_prle_info.frame_count - 1U) + psram_us) /
                   s_prle_info.frame_count) : psram_us;
    if (total_us > s_prle_info.total_max_us) {
        s_prle_info.total_max_us = total_us;
    }
    if (encode_us > s_prle_info.encode_max_us) {
        s_prle_info.encode_max_us = encode_us;
    }
    if (psram_us > s_prle_info.psram_write_max_us) {
        s_prle_info.psram_write_max_us = psram_us;
    }
}

static bool hbprobe_la_prle_fixed_blocks_enabled(void)
{
    return s_prle_psram_block_bytes != 0U &&
           s_prle_output_stage_bytes != 0U &&
           s_prle_psram_block_payload_bytes != 0U &&
           s_prle_psram_block_count != 0U &&
           s_prle_psram_block_state != NULL &&
           s_prle_output_stage_free_q != NULL &&
           s_prle_output_stage_ready_q != NULL &&
           s_prle_output_stages[0].data != NULL &&
           s_prle_output_stages[1].data != NULL &&
           s_prle_psram != NULL;
}

static bool hbprobe_la_prle_block_filling_status(void);

static void hbprobe_la_prle_update_block_status_info(void)
{
    s_prle_info.psram_block_write_index = s_prle_psram_block_write_index;
    s_prle_info.psram_block_ready_count = s_prle_psram_block_ready_count;
    s_prle_info.psram_block_free_count = s_prle_psram_block_free_count;
    s_prle_info.psram_block_filling =
        hbprobe_la_prle_block_filling_status() ? 1U : 0U;
    s_prle_info.psram_block_finalized_count = s_prle_psram_block_finalized_count;
    s_prle_info.psram_block_header_write_count = s_prle_psram_block_header_write_count;
    s_prle_info.psram_block_header_error_count = s_prle_psram_block_header_error_count;
    s_prle_info.psram_block_frame_split_count = s_prle_psram_block_frame_split_count;
    s_prle_info.psram_block_padding_bytes = s_prle_psram_block_padding_bytes;
    s_prle_info.psram_block_overflow_count = s_prle_psram_block_overflow_count;
}

static bool hbprobe_la_prle_usb_blocks_valid(void)
{
    return s_prle_psram != NULL &&
           s_prle_psram_block_state != NULL &&
           s_prle_psram_block_bytes != 0U &&
           s_prle_psram_block_count != 0U;
}

static bool hbprobe_la_prle_any_worker_output_block_open(void)
{
    if (!HBPROBE_LA_PRLE_WORKER_BYTE_RING) {
        return false;
    }
    for (uint32_t worker = 0; worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; worker++) {
        if (s_prle_psram_worker_block_open[worker]) {
            return true;
        }
    }
    return false;
}

static bool hbprobe_la_prle_block_filling_status(void)
{
    return s_prle_psram_block_open ||
           hbprobe_la_prle_any_worker_output_block_open();
}

static uint32_t hbprobe_la_prle_worker_range_count(void)
{
    uint32_t count = HBPROBE_LA_PRLE_BLOCK_ACTIVE_WORKER_COUNT;
    if (count == 0U || count > HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        count = 1U;
    }
    return count;
}

static int hbprobe_la_prle_worker_for_block(uint32_t block_idx)
{
    const uint32_t worker_count = hbprobe_la_prle_worker_range_count();
    for (uint32_t worker = 0; worker < worker_count; worker++) {
        const uint32_t start = s_prle_psram_worker_block_start[worker];
        const uint32_t count = s_prle_psram_worker_block_count[worker];
        if (count != 0U &&
            block_idx >= start &&
            block_idx < start + count) {
            return (int)worker;
        }
    }
    return -1;
}

static void hbprobe_la_prle_note_block_alloc_locked(uint32_t block_idx)
{
    if (s_prle_psram_block_free_count > 0U) {
        s_prle_psram_block_free_count--;
    }
    int worker = hbprobe_la_prle_worker_for_block(block_idx);
    if (worker >= 0 &&
        s_prle_psram_worker_free_count[(uint32_t)worker] > 0U) {
        s_prle_psram_worker_free_count[(uint32_t)worker]--;
    }
}

static void hbprobe_la_prle_note_block_free_locked(uint32_t block_idx)
{
    if (s_prle_psram_block_free_count < s_prle_psram_block_count) {
        s_prle_psram_block_free_count++;
    }
    int worker = hbprobe_la_prle_worker_for_block(block_idx);
    if (worker >= 0) {
        const uint32_t w = (uint32_t)worker;
        if (s_prle_psram_worker_free_count[w] <
            s_prle_psram_worker_block_count[w]) {
            s_prle_psram_worker_free_count[w]++;
        }
    }
}

static void hbprobe_la_prle_configure_worker_block_ranges(uint32_t block_count)
{
    const uint32_t worker_count = hbprobe_la_prle_worker_range_count();
    uint32_t start = 0U;
    for (uint32_t worker = 0; worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; worker++) {
        uint32_t count = 0U;
        if (worker < worker_count) {
            const uint32_t remaining = block_count > start ? block_count - start : 0U;
            const uint32_t workers_left = worker_count - worker;
            count = workers_left != 0U ? remaining / workers_left : 0U;
            if (worker == 0U && remaining > count * workers_left) {
                count++;
            }
        }
        s_prle_psram_worker_block_start[worker] = start;
        s_prle_psram_worker_block_count[worker] = count;
        s_prle_psram_worker_write_index[worker] = start;
        s_prle_psram_worker_free_count[worker] = count;
        s_prle_psram_worker_open_block[worker] = UINT32_MAX;
        s_prle_psram_worker_payload_offset[worker] = 0U;
        s_prle_psram_worker_frame_count[worker] = 0U;
        s_prle_psram_worker_flags[worker] = 0U;
        s_prle_psram_worker_block_sequence[worker] = UINT64_MAX;
        s_prle_psram_worker_block_open[worker] = false;
        s_prle_usb_stream_worker_current_block[worker] = start;
        start += count;
    }
    s_prle_usb_stream_next_worker = 0U;
}

static bool hbprobe_la_prle_worker_block_valid(uint32_t worker)
{
    return worker < hbprobe_la_prle_worker_range_count() &&
           s_prle_psram_worker_block_count[worker] != 0U &&
           s_prle_psram_worker_block_start[worker] < s_prle_psram_block_count;
}

static void hbprobe_la_prle_reset_usb_worker_cursors(void)
{
    for (uint32_t worker = 0; worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; worker++) {
        s_prle_usb_stream_worker_current_block[worker] =
            s_prle_psram_worker_block_start[worker];
    }
    s_prle_usb_stream_next_worker = 0U;
    s_prle_usb_stream_current_block = s_prle_usb_stream_worker_current_block[0];
}

static uint32_t hbprobe_la_prle_psram_block_inflight_count_locked(void)
{
    if (s_prle_psram_block_state == NULL || s_prle_psram_block_count == 0U) {
        return 0U;
    }

    uint32_t count = 0U;
    for (uint32_t i = 0; i < s_prle_psram_block_count; i++) {
        if (s_prle_psram_block_state[i] == HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT) {
            count++;
        }
    }
    return count;
}

static uint32_t hbprobe_la_prle_psram_full_stop_threshold(void)
{
    if (s_prle_psram_block_count <= 2U) {
        return 0U;
    }

    uint32_t threshold =
        s_prle_psram_block_count / HBPROBE_LA_PRLE_PSRAM_FULL_STOP_DIVISOR;
    if (threshold < HBPROBE_LA_PRLE_PSRAM_FULL_STOP_MIN_FREE_BLOCKS) {
        threshold = HBPROBE_LA_PRLE_PSRAM_FULL_STOP_MIN_FREE_BLOCKS;
    }
    if (threshold > HBPROBE_LA_PRLE_PSRAM_FULL_STOP_MAX_FREE_BLOCKS) {
        threshold = HBPROBE_LA_PRLE_PSRAM_FULL_STOP_MAX_FREE_BLOCKS;
    }
    if (threshold >= s_prle_psram_block_count) {
        threshold = s_prle_psram_block_count - 1U;
    }
    return threshold;
}

static bool hbprobe_la_prle_note_psram_full_stop_locked(uint32_t reason,
                                                        uint32_t block_idx,
                                                        uint64_t sequence)
{
    if (s_prle_info.psram_full_stop_requested != 0U) {
        return false;
    }

    s_prle_info.psram_full_stop_requested = 1U;
    s_prle_info.psram_full_stop_reason = reason;
    s_prle_info.psram_full_stop_threshold_blocks =
        hbprobe_la_prle_psram_full_stop_threshold();
    s_prle_info.psram_full_stop_free_count = s_prle_psram_block_free_count;
    s_prle_info.psram_full_stop_ready_count = s_prle_psram_block_ready_count;
    s_prle_info.psram_full_stop_inflight_count =
        hbprobe_la_prle_psram_block_inflight_count_locked();
    s_prle_info.psram_full_stop_sequence_low = (uint32_t)sequence;
    s_prle_info.psram_full_stop_block_index =
        block_idx < s_prle_psram_block_count ? block_idx : UINT32_MAX;
    s_prle_info.stop_requested = 1U;
    return true;
}

static uint32_t hbprobe_la_prle_usb_stream_inflight_mask(void)
{
    uint32_t mask = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        if (s_prle_usb_stream_ep_in_flight[i]) {
            mask |= BIT(i);
        }
    }
    return mask;
}

static uint32_t hbprobe_la_prle_usb_stream_inflight_count(void)
{
    uint32_t count = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        if (s_prle_usb_stream_ep_in_flight[i]) {
            count++;
        }
    }
    return count;
}

static void hbprobe_la_prle_sequence_diag_reset(hbprobe_la_prle_sequence_diag_t *diag)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
    }
}

static void hbprobe_la_prle_sequence_diag_note(hbprobe_la_prle_sequence_diag_t *diag,
                                               uint64_t sequence)
{
    if (diag == NULL) {
        return;
    }
    if (!diag->seen) {
        diag->seen = true;
        diag->first = sequence;
        diag->max_seen = sequence;
        diag->expected = sequence + 1ULL;
    } else if (sequence == diag->last) {
        diag->duplicate_count++;
    }
    if (sequence > diag->max_seen) {
        diag->max_seen = sequence;
    }
    if (sequence == diag->expected) {
        diag->expected++;
    }
    diag->last = sequence;
    diag->count++;
}

static void hbprobe_la_prle_sequence_diag_snapshot(
    const hbprobe_la_prle_sequence_diag_t *diag,
    uint32_t *count,
    uint32_t *first_low,
    uint32_t *last_low,
    uint32_t *missing_count,
    uint32_t *error_count,
    uint32_t *duplicate_count)
{
    if (diag == NULL) {
        return;
    }
    if (count != NULL) {
        *count = diag->count;
    }
    if (first_low != NULL) {
        *first_low = diag->seen ? (uint32_t)diag->first : 0U;
    }
    if (last_low != NULL) {
        *last_low = diag->seen ? (uint32_t)diag->last : 0U;
    }
    if (missing_count != NULL) {
        uint32_t missing = diag->missing_count;
        if (diag->seen && diag->max_seen >= diag->first) {
            const uint64_t expected_unique = diag->max_seen - diag->first + 1ULL;
            if (expected_unique > diag->count) {
                const uint64_t dynamic_missing = expected_unique - diag->count;
                const uint64_t total = (uint64_t)missing + dynamic_missing;
                missing = total > UINT32_MAX ? UINT32_MAX : (uint32_t)total;
            }
        }
        *missing_count = missing;
    }
    if (error_count != NULL) {
        *error_count = diag->error_count;
    }
    if (duplicate_count != NULL) {
        *duplicate_count = diag->duplicate_count;
    }
}

static void hbprobe_la_prle_usb_stream_reset_state(void)
{
    s_prle_usb_stream_active = false;
    s_prle_usb_stream_fake = false;
    s_prle_usb_stream_ep_count = 1U;
    s_prle_usb_stream_current_block = 0U;
    hbprobe_la_prle_reset_usb_worker_cursors();
    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        s_prle_usb_stream_ep_in_flight[i] = false;
        s_prle_usb_stream_inflight_block[i] = UINT32_MAX;
        s_prle_usb_stream_inflight_sequence[i] = UINT64_MAX;
    }
    s_prle_usb_stream_submit_count = 0U;
    s_prle_usb_stream_complete_count = 0U;
    s_prle_usb_stream_claim_fail_count = 0U;
    s_prle_usb_stream_xfer_fail_count = 0U;
    s_prle_usb_stream_stale_complete_count = 0U;
    s_prle_usb_stream_bytes_submitted = 0ULL;
    s_prle_usb_stream_bytes_completed = 0ULL;
    s_prle_usb_stream_start_us = 0ULL;
    s_prle_usb_stream_first_submit_us = 0ULL;
    s_prle_usb_stream_last_error = 0U;
    s_prle_usb_stream_cache_sync_count = 0U;
    s_prle_usb_stream_cache_sync_total_us = 0ULL;
    s_prle_usb_stream_cache_sync_max_us = 0U;
    hbprobe_la_prle_sequence_diag_reset(&s_prle_seq_ready);
    hbprobe_la_prle_sequence_diag_reset(&s_prle_seq_submit);
    hbprobe_la_prle_sequence_diag_reset(&s_prle_seq_complete);
}

static bool hbprobe_la_prle_usb_stream_idle(void)
{
    return hbprobe_la_prle_usb_stream_inflight_count() == 0U;
}

static bool hbprobe_la_prle_usb_stream_wait_idle(uint32_t timeout_ms)
{
    uint32_t waited = 0U;
    while (!hbprobe_la_prle_usb_stream_idle() && waited < timeout_ms) {
        vTaskDelay(pdMS_TO_TICKS(1));
        waited++;
    }
    return hbprobe_la_prle_usb_stream_idle();
}

static void hbprobe_la_reopen_la_in_endpoint(uint8_t ep_addr)
{
    tusb_desc_endpoint_t desc = {
        .bLength = sizeof(tusb_desc_endpoint_t),
        .bDescriptorType = TUSB_DESC_ENDPOINT,
        .bEndpointAddress = ep_addr,
        .bmAttributes = {
            .xfer = TUSB_XFER_BULK,
        },
        .wMaxPacketSize = tud_speed_get() == TUSB_SPEED_HIGH ? 512U : 64U,
        .bInterval = 0U,
    };

    usbd_edpt_close(0, ep_addr);
    if (!usbd_edpt_open(0, &desc)) {
        s_prle_usb_stream_last_error = (uint32_t)ESP_FAIL;
        s_prle_info.last_error = (uint32_t)ESP_FAIL;
        ESP_LOGW(TAG, "reopen LA endpoint 0x%02" PRIx8 " failed", ep_addr);
    }
}

static esp_err_t hbprobe_la_prle_usb_stream_stop_and_recover(uint32_t timeout_ms)
{
    hbprobe_la_prle_usb_stream_stop();
    if (hbprobe_la_prle_usb_stream_wait_idle(timeout_ms)) {
        return ESP_OK;
    }

    const uint32_t stuck_mask = hbprobe_la_prle_usb_stream_inflight_mask();
    ESP_LOGW(TAG, "PRLE USB stream stuck, inflight mask=0x%08" PRIx32
             ", recovering LA IN endpoints", stuck_mask);

    for (uint32_t slot = 0; slot < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; slot++) {
        if ((stuck_mask & BIT(slot)) != 0U) {
            hbprobe_la_reopen_la_in_endpoint(hbprobe_la_ep_in_bench_ep_addr(slot));
        }
    }

    s_prle_usb_stream_stale_complete_count +=
        hbprobe_la_prle_usb_stream_inflight_count();
    s_prle_usb_stream_last_error = (uint32_t)ESP_ERR_TIMEOUT;
    s_prle_info.last_error = (uint32_t)ESP_ERR_TIMEOUT;
    hbprobe_la_prle_usb_stream_reset_state();
    return ESP_OK;
}

static void hbprobe_la_prle_usb_stream_restore_ready(uint32_t slot,
                                                     uint32_t block)
{
    portENTER_CRITICAL(&s_la_state_lock);
    if (slot < HBPROBE_LA_EP_IN_BENCH_MAX_EPS) {
        s_prle_usb_stream_ep_in_flight[slot] = false;
        s_prle_usb_stream_inflight_block[slot] = UINT32_MAX;
        s_prle_usb_stream_inflight_sequence[slot] = UINT64_MAX;
    }
    if (block < s_prle_psram_block_count &&
        s_prle_psram_block_state != NULL &&
        s_prle_psram_block_state[block] == HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT) {
        s_prle_psram_block_state[block] = HBPROBE_LA_PRLE_PSRAM_BLOCK_READY;
        s_prle_psram_block_ready_count++;
    }
    hbprobe_la_prle_update_block_status_info();
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_prle_usb_stream_drop_inflight(uint32_t slot,
                                                     uint32_t block,
                                                     esp_err_t error)
{
    portENTER_CRITICAL(&s_la_state_lock);
    if (slot < HBPROBE_LA_EP_IN_BENCH_MAX_EPS) {
        s_prle_usb_stream_ep_in_flight[slot] = false;
        s_prle_usb_stream_inflight_block[slot] = UINT32_MAX;
        s_prle_usb_stream_inflight_sequence[slot] = UINT64_MAX;
    }
    if (block < s_prle_psram_block_count &&
        s_prle_psram_block_state != NULL &&
        s_prle_psram_block_state[block] == HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT) {
        s_prle_psram_block_state[block] = HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
        hbprobe_la_prle_note_block_free_locked(block);
    }
    s_prle_usb_stream_xfer_fail_count++;
    s_prle_usb_stream_last_error = (uint32_t)error;
    s_prle_psram_block_header_error_count++;
    s_prle_info.last_error = (uint32_t)error;
    hbprobe_la_prle_update_block_status_info();
    portEXIT_CRITICAL(&s_la_state_lock);
}

static bool hbprobe_la_prle_usb_stream_block_xfer_len(uint32_t block,
                                                      uint32_t *xfer_len)
{
    if (xfer_len == NULL ||
        block >= s_prle_psram_block_count ||
        s_prle_psram == NULL ||
        s_prle_psram_block_bytes < HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES) {
        return false;
    }

    const uint8_t *ptr = s_prle_psram + (size_t)block * s_prle_psram_block_bytes;
    const uint32_t magic = hbprobe_la_get_u32(ptr + 0);
    const uint32_t header_bytes = (uint32_t)ptr[6] | ((uint32_t)ptr[7] << 8);
    const uint32_t header_block_bytes = hbprobe_la_get_u32(ptr + 28);
    const uint32_t payload_bytes = hbprobe_la_get_u32(ptr + 32);
    if (magic != HBPROBE_LA_PRLE_PSRAM_BLOCK_MAGIC ||
        header_bytes < HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES ||
        header_bytes > s_prle_psram_block_bytes ||
        header_block_bytes != s_prle_psram_block_bytes ||
        payload_bytes > s_prle_psram_block_bytes - header_bytes) {
        return false;
    }

    *xfer_len = header_bytes + payload_bytes;
    return true;
}

static bool hbprobe_la_prle_usb_stream_block_sequence(uint32_t block,
                                                      uint64_t *sequence)
{
    if (sequence == NULL ||
        block >= s_prle_psram_block_count ||
        s_prle_psram == NULL ||
        s_prle_psram_block_bytes < HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES) {
        return false;
    }

    const uint8_t *ptr = s_prle_psram + (size_t)block * s_prle_psram_block_bytes;
    const uint32_t magic = hbprobe_la_get_u32(ptr + 0);
    if (magic != HBPROBE_LA_PRLE_PSRAM_BLOCK_MAGIC) {
        return false;
    }
    *sequence = hbprobe_la_get_u64(ptr + 16);
    return true;
}

static esp_err_t hbprobe_la_prle_usb_stream_ensure_dma_buffers(uint32_t bytes)
{
    bytes = hbprobe_la_cache_sync_len(bytes);
    if (bytes == 0U) {
        return ESP_ERR_INVALID_SIZE;
    }
    bool ready = s_prle_usb_stream_dma_buf_bytes >= bytes;
    for (uint32_t i = 0; ready && i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        ready = s_prle_usb_stream_dma_buf[i] != NULL;
    }
    if (ready) {
        return ESP_OK;
    }

    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        if (s_prle_usb_stream_dma_buf[i] != NULL) {
            heap_caps_free(s_prle_usb_stream_dma_buf[i]);
            s_prle_usb_stream_dma_buf[i] = NULL;
        }
    }
    s_prle_usb_stream_dma_buf_bytes = 0U;

    for (uint32_t i = 0; i < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; i++) {
        s_prle_usb_stream_dma_buf[i] = heap_caps_aligned_alloc(
            HBPROBE_LA_CACHE_LINE_SIZE, bytes, HBPROBE_LA_USB_DMA_CAPS);
        if (s_prle_usb_stream_dma_buf[i] == NULL) {
            for (uint32_t j = 0; j < HBPROBE_LA_EP_IN_BENCH_MAX_EPS; j++) {
                if (s_prle_usb_stream_dma_buf[j] != NULL) {
                    heap_caps_free(s_prle_usb_stream_dma_buf[j]);
                    s_prle_usb_stream_dma_buf[j] = NULL;
                }
            }
            return ESP_ERR_NO_MEM;
        }
        memset(s_prle_usb_stream_dma_buf[i], 0, bytes);
    }
    s_prle_usb_stream_dma_buf_bytes = bytes;
    return ESP_OK;
}

static bool hbprobe_la_prle_usb_stream_submit_next(void)
{
    if (!s_prle_usb_stream_active ||
        (!s_prle_usb_stream_fake && !s_usb_open) ||
        !hbprobe_la_prle_usb_blocks_valid()) {
        return false;
    }

    uint32_t ep_count = s_prle_usb_stream_ep_count;
    if (ep_count == 0U || ep_count > HBPROBE_LA_EP_IN_BENCH_MAX_EPS) {
        ep_count = 1U;
    }

    bool submitted_any = false;
    for (uint32_t slot = 0; slot < ep_count; slot++) {
        if (s_prle_usb_stream_ep_in_flight[slot]) {
            continue;
        }

        uint32_t block = UINT32_MAX;
        bool found = false;
        portENTER_CRITICAL(&s_la_state_lock);
        const uint32_t worker_count = hbprobe_la_prle_worker_range_count();
        for (uint32_t worker_attempt = 0;
             worker_attempt < worker_count && !found;
             worker_attempt++) {
            uint32_t worker = s_prle_usb_stream_next_worker + worker_attempt;
            if (worker >= worker_count) {
                worker -= worker_count;
            }
            if (!hbprobe_la_prle_worker_block_valid(worker)) {
                continue;
            }
            const uint32_t start = s_prle_psram_worker_block_start[worker];
            const uint32_t count = s_prle_psram_worker_block_count[worker];
            const uint32_t end = start + count;
            block = s_prle_usb_stream_worker_current_block[worker];
            if (block < start || block >= end) {
                block = start;
            }
            for (uint32_t attempt = 0; attempt < count; attempt++) {
                if (block < start || block >= end) {
                    block = start;
                }
                if (s_prle_psram_block_state[block] ==
                    HBPROBE_LA_PRLE_PSRAM_BLOCK_READY) {
                    s_prle_psram_block_state[block] =
                        HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT;
                    if (s_prle_psram_block_ready_count > 0U) {
                        s_prle_psram_block_ready_count--;
                    }
                    s_prle_usb_stream_ep_in_flight[slot] = true;
                    s_prle_usb_stream_inflight_block[slot] = block;
                    uint32_t next_block = block + 1U;
                    if (next_block >= end) {
                        next_block = start;
                    }
                    s_prle_usb_stream_worker_current_block[worker] = next_block;
                    s_prle_usb_stream_current_block = next_block;
                    s_prle_usb_stream_next_worker = worker + 1U;
                    if (s_prle_usb_stream_next_worker >= worker_count) {
                        s_prle_usb_stream_next_worker = 0U;
                    }
                    hbprobe_la_prle_update_block_status_info();
                    found = true;
                    break;
                }
                block++;
            }
        }
        portEXIT_CRITICAL(&s_la_state_lock);
        if (!found) {
            continue;
        }

        hbprobe_la_marker_set(HBPROBE_LA_MARKER_STOP_BODY);
        uint32_t xfer_len = 0U;
        if (!hbprobe_la_prle_usb_stream_block_xfer_len(block, &xfer_len) ||
            xfer_len == 0U) {
            hbprobe_la_prle_usb_stream_drop_inflight(slot, block,
                                                     ESP_ERR_INVALID_SIZE);
            hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_BODY);
            continue;
        }
        uint64_t block_sequence = UINT64_MAX;
        if (!hbprobe_la_prle_usb_stream_block_sequence(block, &block_sequence)) {
            hbprobe_la_prle_usb_stream_drop_inflight(slot, block,
                                                     ESP_ERR_INVALID_SIZE);
            hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_BODY);
            continue;
        }
        s_prle_usb_stream_inflight_sequence[slot] = block_sequence;
        if (s_prle_usb_stream_fake) {
            const uint32_t submit_start = esp_cpu_get_cycle_count();
            if (s_prle_usb_stream_first_submit_us == 0ULL) {
                s_prle_usb_stream_first_submit_us = (uint64_t)esp_timer_get_time();
            }
            portENTER_CRITICAL(&s_la_state_lock);
            if (block < s_prle_psram_block_count &&
                s_prle_psram_block_state != NULL &&
                s_prle_psram_block_state[block] ==
                HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT) {
                s_prle_psram_block_state[block] =
                    HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
                hbprobe_la_prle_note_block_free_locked(block);
                s_prle_usb_stream_ep_in_flight[slot] = false;
                s_prle_usb_stream_inflight_block[slot] = UINT32_MAX;
                s_prle_usb_stream_inflight_sequence[slot] = UINT64_MAX;
                hbprobe_la_prle_sequence_diag_note(&s_prle_seq_submit,
                                                   block_sequence);
                hbprobe_la_prle_sequence_diag_note(&s_prle_seq_complete,
                                                   block_sequence);
                s_prle_usb_stream_submit_count++;
                s_prle_usb_stream_complete_count++;
                s_prle_usb_stream_bytes_submitted += xfer_len;
                s_prle_usb_stream_bytes_completed += xfer_len;
                hbprobe_la_prle_update_block_status_info();
            } else {
                s_prle_usb_stream_stale_complete_count++;
                s_prle_usb_stream_ep_in_flight[slot] = false;
                s_prle_usb_stream_inflight_block[slot] = UINT32_MAX;
                s_prle_usb_stream_inflight_sequence[slot] = UINT64_MAX;
            }
            portEXIT_CRITICAL(&s_la_state_lock);
            hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_USB_SUBMIT,
                                            esp_cpu_get_cycle_count() - submit_start);
            hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_BODY);
            submitted_any = true;
            continue;
        }

        uint8_t ep_addr = hbprobe_la_ep_in_bench_ep_addr(slot);
        uint8_t *ptr = s_prle_psram + (size_t)block * s_prle_psram_block_bytes;
#if HBPROBE_LA_PRLE_USB_STREAM_BOUNCE
        uint8_t *usb_buf = s_prle_usb_stream_dma_buf[slot];
        uint8_t *xfer_ptr = ptr;
        uint32_t wire_len = xfer_len;
        if (usb_buf != NULL && xfer_len <= s_prle_usb_stream_dma_buf_bytes) {
            memcpy(usb_buf, ptr, xfer_len);
            if ((wire_len % 512U) == 0U && wire_len < s_prle_usb_stream_dma_buf_bytes) {
                usb_buf[wire_len++] = 0U;
            }
            xfer_ptr = usb_buf;
        }
#else
        uint8_t *xfer_ptr = ptr;
        uint32_t wire_len = xfer_len;
#endif
        const uint32_t submit_start = esp_cpu_get_cycle_count();
        if (!usbd_edpt_claim(0, ep_addr)) {
            hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_USB_SUBMIT,
                                            esp_cpu_get_cycle_count() - submit_start);
            s_prle_usb_stream_claim_fail_count++;
            hbprobe_la_prle_usb_stream_restore_ready(slot, block);
            hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_BODY);
            continue;
        }
        bool ok = usbd_edpt_xfer(0, ep_addr, xfer_ptr, wire_len);
        if (!ok) {
            hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_USB_SUBMIT,
                                            esp_cpu_get_cycle_count() - submit_start);
            s_prle_usb_stream_xfer_fail_count++;
            s_prle_usb_stream_last_error = (uint32_t)ESP_FAIL;
            usbd_edpt_release(0, ep_addr);
            hbprobe_la_prle_usb_stream_restore_ready(slot, block);
            hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_BODY);
            continue;
        }
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_USB_SUBMIT,
                                        esp_cpu_get_cycle_count() - submit_start);

        if (s_prle_usb_stream_first_submit_us == 0ULL) {
            s_prle_usb_stream_first_submit_us = (uint64_t)esp_timer_get_time();
        }
        portENTER_CRITICAL(&s_la_state_lock);
        hbprobe_la_prle_sequence_diag_note(&s_prle_seq_submit, block_sequence);
        portEXIT_CRITICAL(&s_la_state_lock);
        s_prle_usb_stream_submit_count++;
        s_prle_usb_stream_bytes_submitted += wire_len;
        submitted_any = true;
        hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_BODY);
    }
    return submitted_any;
}

static void hbprobe_la_prle_usb_stream_kick(void)
{
    if (s_prle_usb_stream_task != NULL) {
        xTaskNotifyGive(s_prle_usb_stream_task);
    }
}

static void hbprobe_la_prle_usb_stream_task(void *arg)
{
    (void)arg;
    while (true) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (hbprobe_la_prle_usb_stream_submit_next()) {
            taskYIELD();
        }
    }
}

static esp_err_t hbprobe_la_prle_usb_stream_start(uint32_t ep_count, bool fake_complete)
{
    if ((!fake_complete && !s_usb_open) ||
        !hbprobe_la_prle_usb_blocks_valid() ||
        s_ep_in_bench_active || s_ep_in_bench_in_flight) {
        s_prle_usb_stream_last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    if (ep_count == 0U || ep_count > HBPROBE_LA_EP_IN_BENCH_MAX_EPS) {
        s_prle_usb_stream_last_error = (uint32_t)ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }
    if (!fake_complete && HBPROBE_LA_PRLE_USB_STREAM_BOUNCE) {
        esp_err_t ret = hbprobe_la_prle_usb_stream_ensure_dma_buffers(
            HBPROBE_LA_PRLE_USB_STREAM_DMA_BUF_BYTES);
        if (ret != ESP_OK) {
            s_prle_usb_stream_last_error = (uint32_t)ret;
            return ret;
        }
    }

    s_prle_usb_stream_ep_count = ep_count;
    s_prle_usb_stream_fake = fake_complete;
    s_prle_usb_stream_active = true;
    if (s_prle_usb_stream_start_us == 0ULL) {
        s_prle_usb_stream_start_us = (uint64_t)esp_timer_get_time();
    }
    hbprobe_la_prle_usb_stream_kick();
    return ESP_OK;
}

static void hbprobe_la_prle_usb_stream_stop(void)
{
    s_prle_usb_stream_active = false;
    s_prle_usb_stream_fake = false;
}

static void hbprobe_la_prle_fill_block_header(uint8_t *dst, uint32_t block_idx,
                                              uint32_t payload_bytes,
                                              uint32_t frame_count,
                                              uint32_t flags,
                                              uint64_t sequence)
{
    memset(dst, 0, HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES);
    hbprobe_la_put_u32(dst + 0, HBPROBE_LA_PRLE_PSRAM_BLOCK_MAGIC);
    hbprobe_la_put_u16(dst + 4, HBPROBE_LA_VERSION);
    hbprobe_la_put_u16(dst + 6, HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES);
    hbprobe_la_put_u32(dst + 8, flags);
    hbprobe_la_put_u32(dst + 12, s_prle_requested_mode);
    hbprobe_la_put_u64(dst + 16, sequence);
    hbprobe_la_put_u32(dst + 24, block_idx);
    hbprobe_la_put_u32(dst + 28, s_prle_psram_block_bytes);
    hbprobe_la_put_u32(dst + 32, payload_bytes);
    hbprobe_la_put_u32(dst + 36, frame_count);
    hbprobe_la_put_u32(dst + 40, s_sample_rate_hz);
    hbprobe_la_put_u32(dst + 44, s_prle_info.channel_mask);
    hbprobe_la_put_u64(dst + 48, s_prle_info.bytes_observed);
    hbprobe_la_put_u64(dst + 56, s_prle_info.raw_bytes_encoded);
}

static void hbprobe_la_prle_reset_stage(uint32_t stage_idx)
{
    if (stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT) {
        return;
    }
    s_prle_output_stages[stage_idx].block_idx = UINT32_MAX;
    s_prle_output_stages[stage_idx].payload_bytes = 0U;
    s_prle_output_stages[stage_idx].frame_count = 0U;
    s_prle_output_stages[stage_idx].flags = 0U;
    s_prle_output_stages[stage_idx].write_offset = 0U;
    s_prle_output_stages[stage_idx].write_len = 0U;
    s_prle_output_stages[stage_idx].sequence = 0ULL;
    s_prle_output_stages[stage_idx].final_chunk = false;
}

static bool hbprobe_la_prle_acquire_block_stage(uint32_t block_idx,
                                                uint32_t write_offset)
{
    if (!hbprobe_la_prle_fixed_blocks_enabled() ||
        block_idx >= s_prle_psram_block_count ||
        s_prle_psram_block_staging_count >= hbprobe_la_prle_active_stage_count() ||
        s_prle_output_stage_bytes == 0U ||
        write_offset >= s_prle_psram_block_bytes) {
        return false;
    }

    uint32_t stage_idx = UINT32_MAX;
    const uint32_t acquire_start = esp_cpu_get_cycle_count();
    if (xQueueReceive(s_prle_output_stage_free_q, &stage_idx,
                      pdMS_TO_TICKS(1)) != pdTRUE ||
        stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT ||
        s_prle_output_stages[stage_idx].data == NULL) {
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_STAGE_ACQUIRE,
                                        esp_cpu_get_cycle_count() - acquire_start);
        s_prle_hot_stage_acquire_fail_count++;
        return false;
    }
    hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_STAGE_ACQUIRE,
                                    esp_cpu_get_cycle_count() - acquire_start);

    memset(s_prle_output_stages[stage_idx].data, 0, s_prle_output_stage_bytes);
    s_prle_output_stages[stage_idx].block_idx = block_idx;
    s_prle_output_stages[stage_idx].payload_bytes = 0U;
    s_prle_output_stages[stage_idx].frame_count = 0U;
    s_prle_output_stages[stage_idx].flags = 0U;
    s_prle_output_stages[stage_idx].write_offset = write_offset;
    s_prle_output_stages[stage_idx].write_len = write_offset == 0U ?
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES : 0U;
    s_prle_output_stages[stage_idx].sequence = 0ULL;
    s_prle_output_stages[stage_idx].final_chunk = false;

    s_prle_psram_block_output_stage_indices[s_prle_psram_block_staging_count++] = stage_idx;
    s_prle_psram_block_staging_index = stage_idx;
    s_prle_psram_block_staging = s_prle_output_stages[stage_idx].data;
    return true;
}

static esp_err_t hbprobe_la_prle_copy_to_psram(const uint8_t *src,
                                               uint32_t write_offset,
                                               uint32_t len,
                                               uint32_t *write_us)
{
    if (write_us != NULL) {
        *write_us = 0U;
    }
    if (src == NULL || s_prle_psram == NULL || len == 0U ||
        write_offset + len > s_prle_psram_bytes) {
        return ESP_ERR_INVALID_ARG;
    }

    const int64_t write_start = esp_timer_get_time();
    hbprobe_la_prle_cache_sample_t cache_start = { 0 };
    const bool cache_sample =
        hbprobe_la_prle_cache_begin(&cache_start);
    esp_err_t ret = ESP_OK;
    if (s_prle_dma2d_pool != NULL && s_prle_dma2d_tx_desc != NULL &&
        s_prle_dma2d_rx_desc != NULL) {
        ret = hbprobe_la_dma2d_copy_linear(s_prle_dma2d_pool,
                                           s_prle_dma2d_tx_desc,
                                           s_prle_dma2d_rx_desc,
                                           src,
                                           s_prle_psram + write_offset,
                                           len);
    } else {
        memcpy(s_prle_psram + write_offset, src, len);
        ret = esp_cache_msync(s_prle_psram + write_offset,
                              hbprobe_la_cache_sync_len(len),
                              ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                              ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }
    if (cache_sample) {
        hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_PSRAM_WRITER,
                                  &cache_start);
    }
    uint32_t elapsed_us = (uint32_t)(esp_timer_get_time() - write_start);
    if (write_us != NULL) {
        *write_us = elapsed_us;
    }
    if (s_prle_dma2d_pool != NULL) {
        s_prle_info.dma2d_last_error = (uint32_t)ret;
        if (ret == ESP_OK) {
            s_prle_info.dma2d_write_count++;
            s_prle_info.dma2d_write_avg_us =
                s_prle_info.dma2d_write_count ?
                (uint32_t)(((uint64_t)s_prle_info.dma2d_write_avg_us *
                            (s_prle_info.dma2d_write_count - 1U) + elapsed_us) /
                           s_prle_info.dma2d_write_count) : elapsed_us;
            if (elapsed_us > s_prle_info.dma2d_write_max_us) {
                s_prle_info.dma2d_write_max_us = elapsed_us;
            }
        }
    }
    return ret;
}

static esp_err_t hbprobe_la_prle_write_block_header(uint32_t block_idx,
                                                    uint32_t payload_bytes,
                                                    uint32_t frame_count,
                                                    uint32_t flags)
{
    if (!hbprobe_la_prle_fixed_blocks_enabled() ||
        block_idx >= s_prle_psram_block_count ||
        s_prle_psram_block_staging_count == 0U ||
        payload_bytes > s_prle_psram_block_payload_bytes) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint32_t first_stage_idx = s_prle_psram_block_output_stage_indices[0];
    if (first_stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT ||
        s_prle_output_stages[first_stage_idx].data == NULL ||
        s_prle_output_stages[first_stage_idx].write_offset != 0U) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint64_t sequence = s_prle_psram_block_next_sequence;
    hbprobe_la_prle_fill_block_header(s_prle_output_stages[first_stage_idx].data,
                                      block_idx, payload_bytes, frame_count,
                                      flags, sequence);
    s_prle_info.psram_block_last_sequence_low = (uint32_t)sequence;
    s_prle_info.psram_block_last_payload_bytes = payload_bytes;
    return ESP_OK;
}

static bool hbprobe_la_prle_begin_block(void)
{
    if (!hbprobe_la_prle_fixed_blocks_enabled()) {
        return false;
    }
    if (s_prle_psram_block_open) {
        return true;
    }

    uint32_t block_idx = s_prle_psram_block_write_index;
    if (block_idx >= s_prle_psram_block_count) {
        block_idx = 0U;
    }
    if (s_prle_psram_block_state[block_idx] != HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE) {
        s_prle_psram_block_overflow_count++;
        s_prle_info.psram_overflow++;
        hbprobe_la_prle_update_block_status_info();
        return false;
    }

    s_prle_psram_block_staging = NULL;
    s_prle_psram_block_staging_index = UINT32_MAX;
    s_prle_psram_block_staging_count = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT; i++) {
        s_prle_psram_block_output_stage_indices[i] = UINT32_MAX;
    }
    if (!hbprobe_la_prle_acquire_block_stage(block_idx, 0U)) {
        s_prle_psram_block_overflow_count++;
        s_prle_info.psram_overflow++;
        hbprobe_la_prle_update_block_status_info();
        return false;
    }

    s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING;
    hbprobe_la_prle_note_block_alloc_locked(block_idx);
    s_prle_psram_block_payload_offset = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    s_prle_psram_block_frames = 0U;
    s_prle_psram_block_open = true;
    s_prle_info.psram_segment_index = block_idx;
    s_prle_info.psram_segment_offset = s_prle_psram_block_payload_offset;
    s_prle_info.psram_write_offset =
        block_idx * s_prle_psram_block_bytes + s_prle_psram_block_payload_offset;
    hbprobe_la_prle_update_block_status_info();
    return true;
}

static void hbprobe_la_prle_return_stage(uint32_t stage_idx)
{
    if (stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT) {
        return;
    }
    hbprobe_la_prle_reset_stage(stage_idx);
    if (s_prle_output_stage_free_q != NULL) {
        (void)xQueueSend(s_prle_output_stage_free_q, &stage_idx, 0);
    }
}

static esp_err_t hbprobe_la_prle_finalize_block(uint32_t flags, uint32_t *write_us)
{
    if (write_us != NULL) {
        *write_us = 0U;
    }
    if (!hbprobe_la_prle_fixed_blocks_enabled() || !s_prle_psram_block_open) {
        return ESP_OK;
    }
    uint32_t block_idx = s_prle_psram_block_write_index;
    if (block_idx >= s_prle_psram_block_count) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_prle_output_stage_bytes == 0U ||
        s_prle_psram_block_staging_count == 0U) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint32_t payload_bytes =
        s_prle_psram_block_payload_offset > HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES ?
        s_prle_psram_block_payload_offset - HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES : 0U;
    s_prle_psram_block_padding_bytes +=
        s_prle_psram_block_payload_bytes > payload_bytes ?
        s_prle_psram_block_payload_bytes - payload_bytes : 0U;
    s_prle_info.psram_segment_pad_bytes = s_prle_psram_block_padding_bytes;
    s_prle_info.psram_block_padding_bytes = s_prle_psram_block_padding_bytes;

    uint32_t header_flags = flags;
    if (block_idx + 1U >= s_prle_psram_block_count) {
        header_flags |= HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP;
    }

    const uint32_t required_stages =
        (s_prle_psram_block_bytes + s_prle_output_stage_bytes - 1U) /
        s_prle_output_stage_bytes;
    if (required_stages == 0U ||
        required_stages > hbprobe_la_prle_active_stage_count()) {
        return ESP_ERR_INVALID_SIZE;
    }
    while (s_prle_psram_block_staging_count < required_stages) {
        const uint32_t write_offset =
            s_prle_psram_block_staging_count * s_prle_output_stage_bytes;
        if (!hbprobe_la_prle_acquire_block_stage(block_idx, write_offset)) {
            s_prle_psram_block_header_error_count++;
            s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
            hbprobe_la_prle_note_block_free_locked(block_idx);
            s_prle_psram_block_open = false;
            s_prle_psram_block_staging = NULL;
            s_prle_psram_block_staging_index = UINT32_MAX;
            for (uint32_t i = 0; i < s_prle_psram_block_staging_count; i++) {
                hbprobe_la_prle_return_stage(s_prle_psram_block_output_stage_indices[i]);
                s_prle_psram_block_output_stage_indices[i] = UINT32_MAX;
            }
            s_prle_psram_block_staging_count = 0U;
            s_prle_info.last_error = (uint32_t)ESP_ERR_NO_MEM;
            hbprobe_la_prle_update_block_status_info();
            return ESP_ERR_NO_MEM;
        }
    }

    const uint64_t block_sequence = s_prle_psram_block_next_sequence;
    esp_err_t ret = hbprobe_la_prle_write_block_header(block_idx, payload_bytes,
                                                       s_prle_psram_block_frames,
                                                       header_flags);
    if (ret != ESP_OK) {
        s_prle_psram_block_header_error_count++;
        s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
        hbprobe_la_prle_note_block_free_locked(block_idx);
        s_prle_psram_block_open = false;
        s_prle_psram_block_staging = NULL;
        s_prle_psram_block_staging_index = UINT32_MAX;
        for (uint32_t i = 0; i < s_prle_psram_block_staging_count; i++) {
            hbprobe_la_prle_return_stage(s_prle_psram_block_output_stage_indices[i]);
            s_prle_psram_block_output_stage_indices[i] = UINT32_MAX;
        }
        s_prle_psram_block_staging_count = 0U;
        s_prle_info.last_error = (uint32_t)ret;
        hbprobe_la_prle_update_block_status_info();
        return ret;
    }

    for (uint32_t i = 0; i < required_stages; i++) {
        const uint32_t stage_idx = s_prle_psram_block_output_stage_indices[i];
        hbprobe_la_prle_output_stage_t *stage = &s_prle_output_stages[stage_idx];
        uint32_t chunk_len = s_prle_psram_block_bytes - stage->write_offset;
        if (chunk_len > s_prle_output_stage_bytes) {
            chunk_len = s_prle_output_stage_bytes;
        }
        if (stage->write_len < chunk_len) {
            memset(stage->data + stage->write_len, 0, chunk_len - stage->write_len);
            stage->write_len = chunk_len;
        }
        stage->block_idx = block_idx;
        stage->payload_bytes = payload_bytes;
        stage->frame_count = s_prle_psram_block_frames;
        stage->flags = header_flags;
        stage->sequence = block_sequence;
        stage->final_chunk = (i + 1U) == required_stages;
    }
    s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT;

    for (uint32_t i = 0; i < required_stages; i++) {
        const uint32_t stage_idx = s_prle_psram_block_output_stage_indices[i];
        if (xQueueSend(s_prle_output_stage_ready_q, &stage_idx, 0) != pdTRUE) {
            s_prle_psram_block_header_error_count++;
            s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
            hbprobe_la_prle_note_block_free_locked(block_idx);
            s_prle_psram_block_open = false;
            s_prle_psram_block_staging = NULL;
            s_prle_psram_block_staging_index = UINT32_MAX;
            s_prle_psram_block_staging_count = 0U;
            ret = ESP_ERR_NO_MEM;
            s_prle_info.last_error = (uint32_t)ret;
            hbprobe_la_prle_update_block_status_info();
            return ret;
        }
        s_prle_psram_block_output_stage_indices[i] = UINT32_MAX;
    }
    s_prle_psram_block_staging_count = 0U;
    s_prle_psram_block_next_sequence++;
    s_prle_info.psram_block_filling = 0U;

    block_idx++;
    if (block_idx >= s_prle_psram_block_count) {
        block_idx = 0U;
        s_prle_info.psram_wrap_count++;
    }
    s_prle_psram_block_write_index = block_idx;
    s_prle_psram_block_payload_offset = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    s_prle_psram_block_frames = 0U;
    s_prle_psram_block_open = false;
    s_prle_psram_block_staging = NULL;
    s_prle_psram_block_staging_index = UINT32_MAX;
    s_prle_info.psram_segment_index = block_idx;
    s_prle_info.psram_segment_offset = s_prle_psram_block_payload_offset;
    s_prle_info.psram_write_offset =
        block_idx * s_prle_psram_block_bytes + s_prle_psram_block_payload_offset;
    hbprobe_la_prle_update_block_status_info();
    return ESP_OK;
}

static esp_err_t hbprobe_la_prle_prepare_append_frame(uint32_t len,
                                                      uint32_t *write_offset,
                                                      uint32_t *write_us)
{
    if (write_offset != NULL) {
        *write_offset = 0U;
    }
    if (write_us != NULL) {
        *write_us = 0U;
    }
    if (len == 0U || !hbprobe_la_prle_fixed_blocks_enabled()) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len > s_prle_psram_block_payload_bytes) {
        s_prle_psram_block_overflow_count++;
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_prle_output_stage_bytes == 0U) {
        return ESP_ERR_INVALID_SIZE;
    }

    if (!hbprobe_la_prle_begin_block()) {
        return ESP_ERR_NO_MEM;
    }
    if (s_prle_psram_block_payload_offset + len > s_prle_psram_block_bytes) {
        s_prle_psram_block_frame_split_count++;
        uint32_t flush_us = 0U;
        const uint32_t finalize_start = esp_cpu_get_cycle_count();
        esp_err_t ret = hbprobe_la_prle_finalize_block(
            HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_FINAL, &flush_us);
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_STAGE_FINALIZE,
                                        esp_cpu_get_cycle_count() - finalize_start);
        if (write_us != NULL) {
            *write_us += flush_us;
        }
        if (ret != ESP_OK) {
            return ret;
        }
        if (!hbprobe_la_prle_begin_block()) {
            return ESP_ERR_NO_MEM;
        }
    }

    const uint32_t block_idx = s_prle_psram_block_write_index;
    const uint32_t offset = block_idx * s_prle_psram_block_bytes +
        s_prle_psram_block_payload_offset;
    if (write_offset != NULL) {
        *write_offset = offset;
    }
    return ESP_OK;
}

static esp_err_t hbprobe_la_prle_append_bytes_to_open_block(const uint8_t *src,
                                                            uint32_t len)
{
    if (src == NULL || len == 0U || !hbprobe_la_prle_fixed_blocks_enabled() ||
        !s_prle_psram_block_open) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t block_idx = s_prle_psram_block_write_index;
    uint32_t remaining = len;
    uint32_t src_off = 0U;
    uint32_t logical_off = s_prle_psram_block_payload_offset;
    while (remaining != 0U) {
        const uint32_t stage_no = logical_off / s_prle_output_stage_bytes;
        if (stage_no >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT) {
            return ESP_ERR_INVALID_SIZE;
        }
        while (s_prle_psram_block_staging_count <= stage_no) {
            const uint32_t stage_offset =
                s_prle_psram_block_staging_count * s_prle_output_stage_bytes;
            if (!hbprobe_la_prle_acquire_block_stage(block_idx, stage_offset)) {
                s_prle_psram_block_overflow_count++;
                s_prle_info.psram_overflow++;
                hbprobe_la_prle_update_block_status_info();
                return ESP_ERR_NO_MEM;
            }
        }
        const uint32_t stage_idx = s_prle_psram_block_output_stage_indices[stage_no];
        hbprobe_la_prle_output_stage_t *stage = &s_prle_output_stages[stage_idx];
        const uint32_t rel = logical_off - stage->write_offset;
        uint32_t chunk = s_prle_output_stage_bytes - rel;
        if (chunk > remaining) {
            chunk = remaining;
        }
        const uint32_t copy_start = esp_cpu_get_cycle_count();
        hbprobe_la_prle_cache_sample_t cache_start = { 0 };
        const bool cache_sample =
            hbprobe_la_prle_cache_begin(&cache_start);
        memcpy(stage->data + rel, src + src_off, chunk);
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_STAGE_COPY,
                                        esp_cpu_get_cycle_count() - copy_start);
        if (cache_sample) {
            hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_STAGE_COPY,
                                      &cache_start);
        }
        if (stage->write_len < rel + chunk) {
            stage->write_len = rel + chunk;
        }
        src_off += chunk;
        logical_off += chunk;
        remaining -= chunk;
    }
    s_prle_psram_block_payload_offset += len;
    return ESP_OK;
}

static void hbprobe_la_prle_finish_appended_frame(void)
{
    const uint32_t block_idx = s_prle_psram_block_write_index;
    s_prle_psram_block_frames++;
    s_prle_info.psram_segment_index = block_idx;
    s_prle_info.psram_segment_offset = s_prle_psram_block_payload_offset;
    s_prle_info.psram_write_offset =
        block_idx * s_prle_psram_block_bytes + s_prle_psram_block_payload_offset;
    s_prle_info.psram_block_filling = 1U;
}

static esp_err_t hbprobe_la_prle_append_frame_to_block(const uint8_t *src,
                                                       uint32_t len,
                                                       uint32_t *write_offset,
                                                       uint32_t *write_us)
{
    if (src == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = hbprobe_la_prle_prepare_append_frame(len, write_offset,
                                                         write_us);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = hbprobe_la_prle_append_bytes_to_open_block(src, len);
    if (ret != ESP_OK) {
        return ret;
    }
    hbprobe_la_prle_finish_appended_frame();
    return ESP_OK;
}

static esp_err_t hbprobe_la_prle_append_group_raw_frame_to_block(
    const uint8_t *raw, uint32_t raw_len, uint32_t sequence,
    uint32_t sample_count, uint32_t pair_mask, uint32_t *write_offset,
    uint32_t *write_us)
{
    if (raw == NULL || raw_len == 0U ||
        raw_len > UINT32_MAX - HBPROBE_LA_FRAME_HEADER_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t frame_len = HBPROBE_LA_FRAME_HEADER_SIZE + raw_len;
    uint8_t header[HBPROBE_LA_FRAME_HEADER_SIZE];
    hbprobe_la_prle_write_pair_frame_header(
        header, sequence, sample_count, pair_mask, raw_len, raw_len,
        HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_PAIR_LAYOUT |
        HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S);

    esp_err_t ret = hbprobe_la_prle_prepare_append_frame(frame_len,
                                                         write_offset,
                                                         write_us);
    if (ret != ESP_OK) {
        return ret;
    }
    hbprobe_la_prle_cache_sample_t cache_start = { 0 };
    const bool cache_sample =
        hbprobe_la_prle_cache_begin(&cache_start);
    ret = hbprobe_la_prle_append_bytes_to_open_block(
        header, HBPROBE_LA_FRAME_HEADER_SIZE);
    if (ret != ESP_OK) {
        if (cache_sample) {
            hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_GROUP_RAW_APPEND,
                                      &cache_start);
        }
        return ret;
    }
    ret = hbprobe_la_prle_append_bytes_to_open_block(raw, raw_len);
    if (ret != ESP_OK) {
        if (cache_sample) {
            hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_GROUP_RAW_APPEND,
                                      &cache_start);
        }
        return ret;
    }
    if (cache_sample) {
        hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_GROUP_RAW_APPEND,
                                  &cache_start);
    }
    hbprobe_la_prle_finish_appended_frame();
    return ESP_OK;
}

static bool hbprobe_la_prle_encoder_dma2d_enabled(void);

static void hbprobe_la_prle_note_writer_result(uint32_t stage_idx,
                                               esp_err_t ret)
{
    if (stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT) {
        return;
    }
    hbprobe_la_prle_output_stage_t *stage = &s_prle_output_stages[stage_idx];
    const uint32_t block_idx = stage->block_idx;
    if (HBPROBE_LA_PRLE_WORKER_BYTE_RING &&
        hbprobe_la_prle_encoder_dma2d_enabled() &&
        !stage->final_chunk) {
        if (ret != ESP_OK) {
            s_prle_psram_block_header_error_count++;
            s_prle_info.psram_overflow++;
            s_prle_info.last_error = (uint32_t)ret;
            s_prle_info.dma2d_last_error = (uint32_t)ret;
            hbprobe_la_prle_request_stop_from_task();
        }
        hbprobe_la_prle_update_block_status_info();
        hbprobe_la_prle_return_stage(stage_idx);
        return;
    }
    if (block_idx >= s_prle_psram_block_count ||
        s_prle_psram_block_state == NULL) {
        s_prle_info.psram_overflow++;
        s_prle_info.last_error = (uint32_t)ESP_ERR_INVALID_STATE;
        hbprobe_la_prle_return_stage(stage_idx);
        return;
    }

    bool submit_after_ready = false;
    if (ret == ESP_OK && stage->final_chunk &&
        s_prle_psram_block_state[block_idx] == HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT) {
        esp_err_t sync_ret = ESP_OK;
        uint32_t sync_us = 0U;
        if (!(hbprobe_la_prle_block_worker_mode() && s_prle_dma2d_pool != NULL)) {
            int64_t sync_start = esp_timer_get_time();
            hbprobe_la_prle_cache_sample_t cache_start = { 0 };
            const bool cache_sample =
                hbprobe_la_prle_cache_begin(&cache_start);
            sync_ret = esp_cache_msync(
                s_prle_psram + (size_t)block_idx * s_prle_psram_block_bytes,
                hbprobe_la_cache_sync_len(s_prle_psram_block_bytes),
                ESP_CACHE_MSYNC_FLAG_TYPE_DATA | ESP_CACHE_MSYNC_FLAG_DIR_C2M);
            if (cache_sample) {
                hbprobe_la_prle_cache_end(HBPROBE_LA_PRLE_CACHE_FINAL_MSYNC,
                                          &cache_start);
            }
            sync_us = (uint32_t)(esp_timer_get_time() - sync_start);
        }
        s_prle_usb_stream_cache_sync_count++;
        s_prle_usb_stream_cache_sync_total_us += sync_us;
        if (sync_us > s_prle_usb_stream_cache_sync_max_us) {
            s_prle_usb_stream_cache_sync_max_us = sync_us;
        }
        if (sync_ret == ESP_OK) {
            portENTER_CRITICAL(&s_la_state_lock);
            s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_READY;
            s_prle_psram_block_ready_count++;
            s_prle_psram_block_finalized_count++;
            s_prle_psram_block_header_write_count++;
            hbprobe_la_prle_sequence_diag_note(&s_prle_seq_ready, stage->sequence);
            hbprobe_la_prle_update_block_status_info();
            portEXIT_CRITICAL(&s_la_state_lock);
            submit_after_ready = true;
        } else {
            s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
            hbprobe_la_prle_note_block_free_locked(block_idx);
            s_prle_psram_block_header_error_count++;
            s_prle_info.psram_overflow++;
            s_prle_info.last_error = (uint32_t)sync_ret;
            s_prle_usb_stream_last_error = (uint32_t)sync_ret;
        }
    } else if (ret == ESP_OK) {
        /* Intermediate chunk: keep the logical block in-flight until final chunk. */
    } else {
        s_prle_psram_block_state[block_idx] = HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
        hbprobe_la_prle_note_block_free_locked(block_idx);
        s_prle_psram_block_header_error_count++;
        s_prle_info.psram_overflow++;
        s_prle_info.last_error = (uint32_t)ret;
    }
    hbprobe_la_prle_update_block_status_info();
    hbprobe_la_prle_return_stage(stage_idx);
    if (submit_after_ready) {
        hbprobe_la_prle_usb_stream_kick();
    }
}

static bool hbprobe_la_prle_acquire_direct_output_block(uint32_t *block_idx,
                                                        uint64_t *sequence);
static void hbprobe_la_prle_release_direct_output_block(uint32_t block_idx);

static esp_err_t hbprobe_la_prle_writer_flush_coalesced_block(
    hbprobe_la_prle_writer_block_t *block)
{
    if (block == NULL || !block->open) {
        return ESP_OK;
    }
    if (block->block_idx >= s_prle_psram_block_count ||
        s_prle_psram_block_state == NULL ||
        s_prle_psram_block_header == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (block->payload_bytes == 0U || block->frame_count == 0U) {
        hbprobe_la_prle_release_direct_output_block(block->block_idx);
        memset(block, 0, sizeof(*block));
        return ESP_OK;
    }

    uint32_t flags = block->flags | HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_FINAL;
    if (block->block_idx + 1U >= s_prle_psram_block_count) {
        flags |= HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP;
    }
    hbprobe_la_prle_fill_block_header(s_prle_psram_block_header,
                                      block->block_idx,
                                      block->payload_bytes,
                                      block->frame_count,
                                      flags,
                                      block->block_sequence);

    uint32_t write_us = 0U;
    esp_err_t ret = hbprobe_la_prle_copy_to_psram(
        s_prle_psram_block_header,
        block->block_idx * s_prle_psram_block_bytes,
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES,
        &write_us);
    if (ret != ESP_OK) {
        hbprobe_la_prle_release_direct_output_block(block->block_idx);
        s_prle_psram_block_header_error_count++;
        s_prle_info.psram_overflow++;
        s_prle_info.last_error = (uint32_t)ret;
        memset(block, 0, sizeof(*block));
        return ret;
    }

    bool ready = false;
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_prle_psram_block_state[block->block_idx] ==
        HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING) {
        s_prle_psram_block_state[block->block_idx] =
            HBPROBE_LA_PRLE_PSRAM_BLOCK_READY;
        s_prle_psram_block_ready_count++;
        s_prle_psram_block_finalized_count++;
        s_prle_psram_block_header_write_count++;
        hbprobe_la_prle_sequence_diag_note(&s_prle_seq_ready, block->block_sequence);
        if (s_prle_psram_block_payload_bytes > block->payload_bytes) {
            s_prle_psram_block_padding_bytes +=
                s_prle_psram_block_payload_bytes - block->payload_bytes;
        }
        s_prle_info.psram_block_last_sequence_low =
            (uint32_t)block->block_sequence;
        s_prle_info.psram_block_last_payload_bytes = block->payload_bytes;
        s_prle_info.psram_block_filling = 0U;
        s_prle_info.psram_segment_index = block->block_idx;
        s_prle_info.psram_segment_offset =
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + block->payload_bytes;
        s_prle_info.psram_write_offset =
            block->block_idx * s_prle_psram_block_bytes +
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + block->payload_bytes;
        hbprobe_la_prle_update_block_status_info();
        ready = true;
    } else {
        s_prle_psram_block_header_error_count++;
        s_prle_info.psram_overflow++;
        s_prle_info.last_error = (uint32_t)ESP_ERR_INVALID_STATE;
    }
    portEXIT_CRITICAL(&s_la_state_lock);

    memset(block, 0, sizeof(*block));
    if (ready) {
        hbprobe_la_prle_usb_stream_kick();
        return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

static esp_err_t hbprobe_la_prle_writer_append_coalesced_stage(
    hbprobe_la_prle_writer_block_t *block,
    uint32_t stage_idx)
{
    if (block == NULL ||
        stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT ||
        s_prle_psram_block_payload_bytes == 0U ||
        s_prle_output_stages[stage_idx].data == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    hbprobe_la_prle_output_stage_t *stage = &s_prle_output_stages[stage_idx];
    if (stage->block_idx != UINT32_MAX ||
        stage->payload_bytes == 0U ||
        stage->payload_bytes > s_prle_psram_block_payload_bytes ||
        stage->write_len < HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES +
            stage->payload_bytes ||
        stage->write_len > s_prle_output_stage_bytes) {
        return ESP_ERR_INVALID_ARG;
    }

    if (block->open &&
        block->payload_bytes + stage->payload_bytes >
            s_prle_psram_block_payload_bytes) {
        s_prle_psram_block_frame_split_count++;
        esp_err_t flush_ret =
            hbprobe_la_prle_writer_flush_coalesced_block(block);
        if (flush_ret != ESP_OK) {
            return flush_ret;
        }
    }

    if (!block->open) {
        uint32_t block_idx = UINT32_MAX;
        uint64_t block_sequence = 0ULL;
        if (!hbprobe_la_prle_acquire_direct_output_block(&block_idx,
                                                         &block_sequence)) {
            s_prle_info.last_error = (uint32_t)ESP_ERR_NO_MEM;
            return ESP_ERR_NO_MEM;
        }
        block->open = true;
        block->block_idx = block_idx;
        block->block_sequence = block_sequence;
        block->payload_bytes = 0U;
        block->frame_count = 0U;
        block->flags = 0U;
        s_prle_info.psram_block_filling = 1U;
    }

    const uint32_t dst_off =
        block->block_idx * s_prle_psram_block_bytes +
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES +
        block->payload_bytes;
    uint32_t write_us = 0U;
    esp_err_t ret = hbprobe_la_prle_copy_to_psram(
        stage->data + HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES,
        dst_off,
        stage->payload_bytes,
        &write_us);
    if (ret != ESP_OK) {
        hbprobe_la_prle_release_direct_output_block(block->block_idx);
        s_prle_info.last_error = (uint32_t)ret;
        memset(block, 0, sizeof(*block));
        return ret;
    }

    block->payload_bytes += stage->payload_bytes;
    block->frame_count += stage->frame_count;
    block->flags |= stage->flags &
        (HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_STOP |
         HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP);
    s_prle_info.psram_block_last_sequence_low =
        (uint32_t)block->block_sequence;
    s_prle_info.psram_block_last_payload_bytes = block->payload_bytes;
    s_prle_info.psram_segment_index = block->block_idx;
    s_prle_info.psram_segment_offset =
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + block->payload_bytes;
    s_prle_info.psram_write_offset =
        block->block_idx * s_prle_psram_block_bytes +
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + block->payload_bytes;
    hbprobe_la_prle_update_block_status_info();
    return ESP_OK;
}

static void hbprobe_la_prle_psram_writer_task(void *arg)
{
    (void)arg;
    hbprobe_la_prle_writer_block_t block = { 0 };

    while (true) {
        uint32_t stage_idx = UINT32_MAX;
        if (xQueueReceive(s_prle_output_stage_ready_q, &stage_idx,
                          pdMS_TO_TICKS(1)) != pdTRUE) {
            if (s_prle_psram_writer_stop) {
                esp_err_t flush_ret =
                    hbprobe_la_prle_writer_flush_coalesced_block(&block);
                if (flush_ret != ESP_OK) {
                    s_prle_info.last_error = (uint32_t)flush_ret;
                    s_prle_info.psram_overflow++;
                }
                break;
            }
            continue;
        }

        if (HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS &&
            stage_idx < HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT &&
            s_prle_output_stages[stage_idx].block_idx == UINT32_MAX) {
            esp_err_t ret =
                hbprobe_la_prle_writer_append_coalesced_stage(&block, stage_idx);
            hbprobe_la_prle_return_stage(stage_idx);
            if (ret != ESP_OK) {
                s_prle_info.psram_overflow++;
                s_prle_info.last_error = (uint32_t)ret;
                hbprobe_la_prle_request_stop_from_task();
            }
            continue;
        }

        esp_err_t ret = ESP_ERR_INVALID_STATE;
        if (stage_idx < HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT) {
            hbprobe_la_prle_output_stage_t *stage = &s_prle_output_stages[stage_idx];
            bool stage_ready_to_write = true;
            if (HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS &&
                stage->block_idx == UINT32_MAX &&
                stage->data != NULL &&
                stage->payload_bytes <= s_prle_psram_block_payload_bytes &&
                stage->write_len != 0U &&
                stage->write_len <= s_prle_psram_block_bytes) {
                uint32_t block_idx = UINT32_MAX;
                if (!hbprobe_la_prle_acquire_direct_output_block_for_sequence(
                        &block_idx, stage->sequence)) {
                    s_prle_info.last_error = (uint32_t)ESP_ERR_NO_MEM;
                    hbprobe_la_prle_request_stop_from_task();
                    hbprobe_la_prle_return_stage(stage_idx);
                    continue;
                }

                uint32_t flags = stage->flags;
                if (block_idx + 1U >= s_prle_psram_block_count) {
                    flags |= HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP;
                }
                hbprobe_la_prle_fill_block_header(stage->data, block_idx,
                                                  stage->payload_bytes,
                                                  stage->frame_count,
                                                  flags, stage->sequence);
                stage->block_idx = block_idx;
                stage->flags = flags;
                s_prle_info.psram_block_last_sequence_low =
                    (uint32_t)stage->sequence;
                s_prle_info.psram_block_last_payload_bytes =
                    stage->payload_bytes;

                bool state_ok = false;
                portENTER_CRITICAL(&s_la_state_lock);
                if (s_prle_psram_block_state[block_idx] ==
                    HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING) {
                    s_prle_psram_block_state[block_idx] =
                        HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT;
                    s_prle_info.psram_block_filling = 0U;
                    state_ok = true;
                } else {
                    s_prle_psram_block_header_error_count++;
                    s_prle_info.psram_overflow++;
                }
                hbprobe_la_prle_update_block_status_info();
                portEXIT_CRITICAL(&s_la_state_lock);
                if (!state_ok) {
                    stage_ready_to_write = false;
                    ret = ESP_ERR_INVALID_STATE;
                }
            }
            if (stage_ready_to_write &&
                stage->data != NULL &&
                stage->block_idx < s_prle_psram_block_count &&
                stage->payload_bytes <= s_prle_psram_block_payload_bytes &&
                stage->write_len != 0U &&
                stage->write_offset + stage->write_len <= s_prle_psram_block_bytes) {
                uint32_t write_us = 0U;
                const uint32_t writer_start = esp_cpu_get_cycle_count();
                ret = hbprobe_la_prle_copy_to_psram(
                    stage->data,
                    stage->block_idx * s_prle_psram_block_bytes + stage->write_offset,
                    stage->write_len,
                    &write_us);
                hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_PSRAM_WRITER,
                                                esp_cpu_get_cycle_count() - writer_start);
            }
        }
        hbprobe_la_prle_note_writer_result(stage_idx, ret);
    }

    s_prle_psram_writer_task = NULL;
    vTaskDelete(NULL);
}

static esp_err_t hbprobe_la_prle_start_psram_writer(void)
{
    if (s_prle_psram_writer_task != NULL) {
        return ESP_OK;
    }
    if (!hbprobe_la_prle_fixed_blocks_enabled()) {
        return ESP_ERR_INVALID_STATE;
    }
    s_prle_psram_writer_stop = false;
    BaseType_t ok = xTaskCreatePinnedToCore(hbprobe_la_prle_psram_writer_task,
                                            "la_prle_wr", 4096, NULL,
                                            HBPROBE_LA_PRLE_PSRAM_WRITER_TASK_PRIORITY,
                                            &s_prle_psram_writer_task, 0);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

static void hbprobe_la_prle_stop_psram_writer(uint32_t timeout_ms)
{
    s_prle_psram_writer_stop = true;
    uint32_t waited = 0U;
    while (s_prle_psram_writer_task != NULL && waited < timeout_ms) {
        vTaskDelay(pdMS_TO_TICKS(1));
        waited++;
    }
    if (s_prle_psram_writer_task != NULL) {
        s_prle_info.last_error = (uint32_t)ESP_ERR_TIMEOUT;
        s_prle_info.psram_overflow++;
    }
}

static esp_err_t hbprobe_la_prle_configure_psram_segments(void)
{
    uint32_t segment_bytes = HBPROBE_LA_PRLE_PSRAM_BLOCK_BYTES;
    uint32_t stage_bytes = hbprobe_la_prle_block_worker_mode() ?
        HBPROBE_LA_PRLE_ZC_STAGE_BYTES : HBPROBE_LA_PRLE_PSRAM_STAGE_BYTES;
    if (segment_bytes > s_prle_psram_bytes) {
        segment_bytes = s_prle_psram_bytes;
    }
    if (stage_bytes > segment_bytes) {
        stage_bytes = segment_bytes;
    }
    segment_bytes &= ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    stage_bytes &= ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    if (segment_bytes < HBPROBE_LA_PRLE_BENCH_FRAME_BYTES) {
        segment_bytes = s_prle_psram_bytes;
    }
    segment_bytes &= ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    if (stage_bytes == 0U) {
        stage_bytes = segment_bytes;
    }
    if (segment_bytes == 0U) {
        segment_bytes = s_prle_psram_bytes;
    }
    const uint32_t active_stage_count = hbprobe_la_prle_active_stage_count();
    if (segment_bytes > stage_bytes * active_stage_count) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t segment_count = segment_bytes ? (s_prle_psram_bytes / segment_bytes) : 0U;
    if (segment_count == 0U) {
        segment_count = 1U;
        segment_bytes = s_prle_psram_bytes;
    }

    const uint32_t min_segment_payload =
        hbprobe_la_prle_block_worker_mode() ?
        HBPROBE_LA_PRLE_BENCH_FRAME_BYTES : s_prle_frame_bytes;
    if (segment_bytes < HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES +
        min_segment_payload) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_prle_psram_block_state == NULL ||
        s_prle_psram_block_count != segment_count) {
        heap_caps_free(s_prle_psram_block_state);
        s_prle_psram_block_state = heap_caps_calloc(segment_count, 1,
                                                    MALLOC_CAP_INTERNAL |
                                                    MALLOC_CAP_8BIT);
        if (s_prle_psram_block_state == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_prle_psram_block_header == NULL) {
        s_prle_psram_block_header =
            heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                     HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES,
                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                     MALLOC_CAP_8BIT);
        if (s_prle_psram_block_header == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    const uint32_t scratch_bytes =
        (hbprobe_la_prle_block_worker_mode() &&
         HBPROBE_LA_PRLE_BLOCK_SCRATCH_ENCODE &&
         stage_bytes > HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES) ?
        (stage_bytes - HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES) : 0U;
    if (scratch_bytes != 0U) {
        for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
            if (s_prle_block_worker_scratch[i] == NULL ||
                s_prle_block_worker_scratch_bytes != scratch_bytes) {
                heap_caps_free(s_prle_block_worker_scratch[i]);
                s_prle_block_worker_scratch[i] =
                    heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                            scratch_bytes,
                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                            MALLOC_CAP_8BIT);
                if (s_prle_block_worker_scratch[i] == NULL) {
                    return ESP_ERR_NO_MEM;
                }
            }
            memset(s_prle_block_worker_scratch[i], 0, scratch_bytes);
        }
        s_prle_block_worker_scratch_bytes = scratch_bytes;
    } else {
        for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
            heap_caps_free(s_prle_block_worker_scratch[i]);
            s_prle_block_worker_scratch[i] = NULL;
        }
        s_prle_block_worker_scratch_bytes = 0U;
    }
    for (uint32_t i = 0; i < active_stage_count; i++) {
        if (s_prle_output_stages[i].data == NULL ||
            s_prle_output_stage_bytes != stage_bytes) {
            if (s_prle_output_stages[i].data != NULL &&
                !hbprobe_la_prle_output_stage_ptr_is_static(s_prle_output_stages[i].data)) {
                heap_caps_free(s_prle_output_stages[i].data);
            }
            s_prle_output_stages[i].data =
                heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                        stage_bytes,
                                        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                        MALLOC_CAP_8BIT);
            if (s_prle_output_stages[i].data == NULL) {
                uint8_t *static_stage = hbprobe_la_prle_static_output_stage_ptr(i);
                if (static_stage != NULL &&
                    stage_bytes <= HBPROBE_LA_PRLE_PSRAM_STAGE_BYTES) {
                    s_prle_output_stages[i].data = static_stage;
                }
            }
            if (s_prle_output_stages[i].data == NULL) {
                return ESP_ERR_NO_MEM;
            }
        }
        memset(s_prle_output_stages[i].data, 0, stage_bytes);
        hbprobe_la_prle_reset_stage(i);
    }
    if (s_prle_output_stage_free_q == NULL) {
        s_prle_output_stage_free_q =
            xQueueCreate(active_stage_count,
                         sizeof(uint32_t));
    }
    if (s_prle_output_stage_ready_q == NULL) {
        s_prle_output_stage_ready_q =
            xQueueCreate(active_stage_count,
                         sizeof(uint32_t));
    }
    if (s_prle_output_stage_free_q == NULL ||
        s_prle_output_stage_ready_q == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memset(s_prle_psram_block_state, HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE,
           segment_count);
    memset(s_prle_psram_block_header, 0,
           HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES);
    xQueueReset(s_prle_output_stage_free_q);
    xQueueReset(s_prle_output_stage_ready_q);
    for (uint32_t i = 0; i < active_stage_count; i++) {
        (void)xQueueSend(s_prle_output_stage_free_q, &i, 0);
    }

    s_prle_output_stage_bytes = stage_bytes;
    s_prle_psram_block_bytes = segment_bytes;
    s_prle_psram_block_payload_bytes =
        segment_bytes - HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    s_prle_psram_block_count = segment_count;
    s_prle_psram_block_write_index = 0U;
    hbprobe_la_prle_configure_worker_block_ranges(segment_count);
    s_prle_psram_block_payload_offset = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    s_prle_psram_block_frames = 0U;
    s_prle_psram_block_ready_count = 0U;
    s_prle_psram_block_free_count = segment_count;
    s_prle_psram_block_finalized_count = 0U;
    s_prle_psram_block_header_write_count = 0U;
    s_prle_psram_block_header_error_count = 0U;
    s_prle_psram_block_frame_split_count = 0U;
    s_prle_psram_block_padding_bytes = 0U;
    s_prle_psram_block_overflow_count = 0U;
    s_prle_psram_block_next_sequence = 0ULL;
    s_prle_psram_block_open = false;
    s_prle_psram_block_staging = NULL;
    s_prle_psram_block_staging_index = UINT32_MAX;
    s_prle_psram_block_staging_count = 0U;
    for (uint32_t i = 0; i < active_stage_count; i++) {
        s_prle_psram_block_output_stage_indices[i] = UINT32_MAX;
    }

    s_prle_info.psram_segment_bytes = segment_bytes;
    s_prle_info.psram_segment_count = segment_count;
    s_prle_info.psram_segment_index = 0U;
    s_prle_info.psram_segment_offset = 0U;
    s_prle_info.psram_segment_advance_count = 0U;
    s_prle_info.psram_segment_pad_bytes = 0U;
    s_prle_info.psram_write_offset = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    s_prle_info.psram_block_bytes = s_prle_psram_block_bytes;
    s_prle_info.psram_block_header_bytes = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    s_prle_info.psram_block_payload_bytes = s_prle_psram_block_payload_bytes;
    s_prle_info.psram_block_count = s_prle_psram_block_count;
    s_prle_info.psram_block_write_index = s_prle_psram_block_write_index;
    s_prle_info.psram_block_ready_count = s_prle_psram_block_ready_count;
    s_prle_info.psram_block_free_count = s_prle_psram_block_free_count;
    s_prle_info.psram_block_filling = 0U;
    s_prle_info.psram_block_finalized_count = 0U;
    s_prle_info.psram_block_header_write_count = 0U;
    s_prle_info.psram_block_header_error_count = 0U;
    s_prle_info.psram_block_frame_split_count = 0U;
    s_prle_info.psram_block_padding_bytes = 0U;
    s_prle_info.psram_block_overflow_count = 0U;
    s_prle_info.psram_block_last_sequence_low = 0U;
    s_prle_info.psram_block_last_payload_bytes = 0U;
    return ESP_OK;
}

static bool hbprobe_la_prle_reserve_psram_span(uint32_t len, uint32_t *write_offset)
{
    const uint32_t segment_bytes = s_prle_info.psram_segment_bytes;
    const uint32_t segment_count = s_prle_info.psram_segment_count;
    if (write_offset == NULL || segment_bytes == 0U || segment_count == 0U ||
        len == 0U || len > segment_bytes) {
        return false;
    }

    const uint32_t ring_bytes = segment_bytes * segment_count;
    uint32_t offset = s_prle_info.psram_write_offset;
    if (offset >= ring_bytes) {
        offset = 0U;
        s_prle_info.psram_wrap_count++;
    }

    uint32_t segment_index = offset / segment_bytes;
    uint32_t segment_offset = offset - (segment_index * segment_bytes);
    if (segment_offset + len > segment_bytes) {
        s_prle_info.psram_segment_pad_bytes += segment_bytes - segment_offset;
        s_prle_info.psram_segment_advance_count++;
        segment_index++;
        if (segment_index >= segment_count) {
            segment_index = 0U;
            s_prle_info.psram_wrap_count++;
        }
        offset = segment_index * segment_bytes;
        segment_offset = 0U;
    }

    *write_offset = offset;
    s_prle_info.psram_segment_index = segment_index;
    s_prle_info.psram_segment_offset = segment_offset;
    return true;
}

static esp_err_t hbprobe_la_prle_write_psram_dma2d(const uint8_t *src,
                                                   uint32_t write_offset,
                                                   uint32_t len,
                                                   uint32_t *write_us)
{
    if (write_us != NULL) {
        *write_us = 0U;
    }
    if (src == NULL || s_prle_psram == NULL || len == 0U ||
        write_offset + len > s_prle_psram_bytes) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_prle_dma2d_pool == NULL || s_prle_dma2d_tx_desc == NULL ||
        s_prle_dma2d_rx_desc == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const int64_t write_start = esp_timer_get_time();
    esp_err_t ret = hbprobe_la_dma2d_copy_linear(s_prle_dma2d_pool,
                                                 s_prle_dma2d_tx_desc,
                                                 s_prle_dma2d_rx_desc,
                                                 src,
                                                 s_prle_psram + write_offset,
                                                 len);
    uint32_t elapsed_us = (uint32_t)(esp_timer_get_time() - write_start);
    if (write_us != NULL) {
        *write_us = elapsed_us;
    }

    s_prle_info.dma2d_write_count++;
    s_prle_info.dma2d_write_avg_us =
        s_prle_info.dma2d_write_count ?
        (uint32_t)(((uint64_t)s_prle_info.dma2d_write_avg_us *
                    (s_prle_info.dma2d_write_count - 1U) + elapsed_us) /
                   s_prle_info.dma2d_write_count) : elapsed_us;
    if (elapsed_us > s_prle_info.dma2d_write_max_us) {
        s_prle_info.dma2d_write_max_us = elapsed_us;
    }
    s_prle_info.dma2d_last_error = (uint32_t)ret;
    return ret;
}

static void hbprobe_la_prle_commit_psram_write(uint32_t write_offset, uint32_t len,
                                               uint32_t raw_len, uint32_t psram_us)
{
    if (!hbprobe_la_prle_fixed_blocks_enabled()) {
        uint32_t next_offset = write_offset + len;
        const uint32_t ring_bytes =
            s_prle_info.psram_segment_bytes * s_prle_info.psram_segment_count;
        if (ring_bytes != 0U && next_offset >= ring_bytes) {
            next_offset = 0U;
            s_prle_info.psram_wrap_count++;
        }
        s_prle_info.psram_write_offset = next_offset;
        if (s_prle_info.psram_segment_bytes != 0U) {
            s_prle_info.psram_segment_index =
                next_offset / s_prle_info.psram_segment_bytes;
            s_prle_info.psram_segment_offset =
                next_offset -
                (s_prle_info.psram_segment_index *
                 s_prle_info.psram_segment_bytes);
        }
    }
    s_prle_info.bytes_written += len;
    s_prle_info.raw_bytes_encoded += raw_len;
    s_prle_info.frame_count++;
    s_prle_info.last_frame_bytes = len;
    if (s_prle_info.min_frame_bytes == UINT32_MAX ||
        len < s_prle_info.min_frame_bytes) {
        s_prle_info.min_frame_bytes = len;
    }
    s_prle_info.avg_frame_bytes =
        s_prle_info.frame_count ?
        (uint32_t)(s_prle_info.bytes_written / s_prle_info.frame_count) : 0U;
    if (len > s_prle_info.max_frame_bytes) {
        s_prle_info.max_frame_bytes = len;
    }
    s_prle_info.compression_ratio_x1000 =
        s_prle_info.bytes_written ?
        (uint32_t)((s_prle_info.raw_bytes_encoded * 1000ULL) /
                   s_prle_info.bytes_written) : 0U;
    if (hbprobe_la_prle_fixed_blocks_enabled()) {
        s_prle_info.psram_block_write_index = s_prle_psram_block_write_index;
        s_prle_info.psram_block_ready_count = s_prle_psram_block_ready_count;
        s_prle_info.psram_block_free_count = s_prle_psram_block_free_count;
        s_prle_info.psram_block_filling =
            hbprobe_la_prle_block_filling_status() ? 1U : 0U;
        s_prle_info.psram_block_finalized_count = s_prle_psram_block_finalized_count;
        s_prle_info.psram_block_header_write_count = s_prle_psram_block_header_write_count;
        s_prle_info.psram_block_header_error_count = s_prle_psram_block_header_error_count;
        s_prle_info.psram_block_frame_split_count = s_prle_psram_block_frame_split_count;
        s_prle_info.psram_block_padding_bytes = s_prle_psram_block_padding_bytes;
        s_prle_info.psram_block_overflow_count = s_prle_psram_block_overflow_count;
    }
    (void)psram_us;
}

static bool hbprobe_la_prle_acquire_direct_output_block(uint32_t *block_idx,
                                                        uint64_t *sequence)
{
    if (block_idx == NULL || sequence == NULL ||
        !hbprobe_la_prle_usb_blocks_valid()) {
        return false;
    }

    bool found = false;
    bool request_stop = false;
    portENTER_CRITICAL(&s_la_state_lock);
    uint32_t block = s_prle_psram_block_write_index;
    const uint32_t threshold = hbprobe_la_prle_psram_full_stop_threshold();
    const uint64_t sequence_candidate = s_prle_psram_block_next_sequence;
    if (s_prle_info.psram_full_stop_requested != 0U ||
        (threshold != 0U && s_prle_psram_block_free_count <= threshold)) {
        request_stop = hbprobe_la_prle_note_psram_full_stop_locked(
            HBPROBE_LA_PRLE_FULL_STOP_REASON_HIGH_WATER,
            block, sequence_candidate);
    } else {
        for (uint32_t attempt = 0; attempt < s_prle_psram_block_count; attempt++) {
            if (block >= s_prle_psram_block_count) {
                block = 0U;
            }
            if (s_prle_psram_block_state[block] ==
                HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE) {
                s_prle_psram_block_state[block] =
                    HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING;
                hbprobe_la_prle_note_block_alloc_locked(block);
                *block_idx = block;
                *sequence = s_prle_psram_block_next_sequence++;
                block++;
                if (block >= s_prle_psram_block_count) {
                    block = 0U;
                    s_prle_info.psram_wrap_count++;
                }
                s_prle_psram_block_write_index = block;
                hbprobe_la_prle_update_block_status_info();
                found = true;
                break;
            }
            block++;
        }
        if (!found) {
            request_stop = hbprobe_la_prle_note_psram_full_stop_locked(
                HBPROBE_LA_PRLE_FULL_STOP_REASON_NO_FREE_BLOCK,
                s_prle_psram_block_write_index, sequence_candidate);
        }
    }
    hbprobe_la_prle_update_block_status_info();
    portEXIT_CRITICAL(&s_la_state_lock);
    if (request_stop) {
        hbprobe_la_prle_request_stop_from_task();
    }
    return found;
}

static bool hbprobe_la_prle_acquire_direct_output_block_for_sequence(
    uint32_t *block_idx, uint64_t sequence)
{
    if (block_idx == NULL || !hbprobe_la_prle_usb_blocks_valid()) {
        return false;
    }

    bool found = false;
    bool request_stop = false;
    portENTER_CRITICAL(&s_la_state_lock);
    uint32_t block = s_prle_psram_block_write_index;
    const uint32_t threshold = hbprobe_la_prle_psram_full_stop_threshold();
    if (s_prle_info.psram_full_stop_requested != 0U ||
        (threshold != 0U && s_prle_psram_block_free_count <= threshold)) {
        request_stop = hbprobe_la_prle_note_psram_full_stop_locked(
            HBPROBE_LA_PRLE_FULL_STOP_REASON_HIGH_WATER, block, sequence);
    } else {
        for (uint32_t attempt = 0; attempt < s_prle_psram_block_count; attempt++) {
            if (block >= s_prle_psram_block_count) {
                block = 0U;
            }
            if (s_prle_psram_block_state[block] ==
                HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE) {
                s_prle_psram_block_state[block] =
                    HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING;
                hbprobe_la_prle_note_block_alloc_locked(block);
                *block_idx = block;
                if (s_prle_psram_block_next_sequence <= sequence) {
                    s_prle_psram_block_next_sequence = sequence + 1ULL;
                }
                block++;
                if (block >= s_prle_psram_block_count) {
                    block = 0U;
                    s_prle_info.psram_wrap_count++;
                }
                s_prle_psram_block_write_index = block;
                hbprobe_la_prle_update_block_status_info();
                found = true;
                break;
            }
            block++;
        }
        if (!found) {
            request_stop = hbprobe_la_prle_note_psram_full_stop_locked(
                HBPROBE_LA_PRLE_FULL_STOP_REASON_NO_FREE_BLOCK,
                s_prle_psram_block_write_index, sequence);
        }
    }
    hbprobe_la_prle_update_block_status_info();
    portEXIT_CRITICAL(&s_la_state_lock);
    if (request_stop) {
        hbprobe_la_prle_request_stop_from_task();
    }
    return found;
}

static bool hbprobe_la_prle_acquire_direct_output_block_for_worker_sequence(
    uint32_t worker, uint32_t *block_idx, uint64_t sequence)
{
    if (block_idx == NULL || !hbprobe_la_prle_usb_blocks_valid() ||
        !hbprobe_la_prle_worker_block_valid(worker)) {
        return false;
    }

    bool found = false;
    bool request_stop = false;
    portENTER_CRITICAL(&s_la_state_lock);
    const uint32_t start = s_prle_psram_worker_block_start[worker];
    const uint32_t count = s_prle_psram_worker_block_count[worker];
    const uint32_t end = start + count;
    uint32_t block = s_prle_psram_worker_write_index[worker];
    if (block < start || block >= end) {
        block = start;
    }
    uint32_t threshold = hbprobe_la_prle_psram_full_stop_threshold();
    if (threshold >= count) {
        threshold = count > 1U ? count - 1U : 0U;
    }
    if (s_prle_info.psram_full_stop_requested != 0U ||
        (threshold != 0U &&
         (s_prle_psram_block_free_count <= threshold ||
          s_prle_psram_worker_free_count[worker] <= threshold))) {
        request_stop = hbprobe_la_prle_note_psram_full_stop_locked(
            HBPROBE_LA_PRLE_FULL_STOP_REASON_HIGH_WATER, block, sequence);
    } else {
        for (uint32_t attempt = 0; attempt < count; attempt++) {
            if (block < start || block >= end) {
                block = start;
            }
            if (s_prle_psram_block_state[block] ==
                HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE) {
                s_prle_psram_block_state[block] =
                    HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING;
                hbprobe_la_prle_note_block_alloc_locked(block);
                *block_idx = block;
                if (s_prle_psram_block_next_sequence <= sequence) {
                    s_prle_psram_block_next_sequence = sequence + 1ULL;
                }
                block++;
                if (block >= end) {
                    block = start;
                    s_prle_info.psram_wrap_count++;
                }
                s_prle_psram_worker_write_index[worker] = block;
                s_prle_psram_block_write_index = block;
                hbprobe_la_prle_update_block_status_info();
                found = true;
                break;
            }
            block++;
        }
        if (!found) {
            request_stop = hbprobe_la_prle_note_psram_full_stop_locked(
                HBPROBE_LA_PRLE_FULL_STOP_REASON_NO_FREE_BLOCK, block,
                sequence);
        }
    }
    hbprobe_la_prle_update_block_status_info();
    portEXIT_CRITICAL(&s_la_state_lock);
    if (request_stop) {
        hbprobe_la_prle_request_stop_from_task();
    }
    return found;
}

static bool hbprobe_la_prle_worker_block_wrap(uint32_t worker, uint32_t block_idx)
{
    if (!hbprobe_la_prle_worker_block_valid(worker)) {
        return block_idx + 1U >= s_prle_psram_block_count;
    }
    const uint32_t start = s_prle_psram_worker_block_start[worker];
    const uint32_t count = s_prle_psram_worker_block_count[worker];
    return block_idx + 1U >= start + count;
}

static bool hbprobe_la_prle_open_worker_output_block(uint32_t worker)
{
    if (!HBPROBE_LA_PRLE_WORKER_BYTE_RING ||
        !hbprobe_la_prle_worker_block_valid(worker)) {
        return false;
    }
    if (s_prle_psram_worker_block_open[worker]) {
        return true;
    }

    uint32_t block_idx = UINT32_MAX;
    uint64_t block_sequence = s_prle_psram_block_next_sequence;
    if (!hbprobe_la_prle_acquire_direct_output_block_for_worker_sequence(
            worker, &block_idx, block_sequence)) {
        return false;
    }
    s_prle_psram_worker_open_block[worker] = block_idx;
    s_prle_psram_worker_payload_offset[worker] = 0U;
    s_prle_psram_worker_frame_count[worker] = 0U;
    s_prle_psram_worker_flags[worker] = 0U;
    s_prle_psram_worker_block_sequence[worker] = block_sequence;
    s_prle_psram_worker_block_open[worker] = true;
    s_prle_info.psram_block_filling = 1U;
    return true;
}

static esp_err_t hbprobe_la_prle_finalize_worker_output_block(uint32_t worker)
{
    if (!HBPROBE_LA_PRLE_WORKER_BYTE_RING ||
        worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT ||
        !s_prle_psram_worker_block_open[worker]) {
        return ESP_OK;
    }

    const uint32_t block_idx = s_prle_psram_worker_open_block[worker];
    const uint32_t payload_bytes = s_prle_psram_worker_payload_offset[worker];
    const uint32_t frame_count = s_prle_psram_worker_frame_count[worker];
    if (block_idx >= s_prle_psram_block_count ||
        s_prle_psram_block_state == NULL ||
        s_prle_psram == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (payload_bytes == 0U || frame_count == 0U) {
        hbprobe_la_prle_release_direct_output_block(block_idx);
        s_prle_psram_worker_open_block[worker] = UINT32_MAX;
        s_prle_psram_worker_payload_offset[worker] = 0U;
        s_prle_psram_worker_frame_count[worker] = 0U;
        s_prle_psram_worker_flags[worker] = 0U;
        s_prle_psram_worker_block_sequence[worker] = UINT64_MAX;
        s_prle_psram_worker_block_open[worker] = false;
        return ESP_OK;
    }

    uint32_t flags = s_prle_psram_worker_flags[worker] |
                     HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_FINAL;
    if (hbprobe_la_prle_worker_block_wrap(worker, block_idx)) {
        flags |= HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP;
    }
    const uint64_t block_sequence =
        s_prle_psram_worker_block_sequence[worker];
    uint8_t *block = s_prle_psram + (size_t)block_idx *
        s_prle_psram_block_bytes;
    hbprobe_la_prle_fill_block_header(block, block_idx, payload_bytes,
                                      frame_count, flags, block_sequence);
    esp_err_t sync_ret = esp_cache_msync(
        block, HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES,
        ESP_CACHE_MSYNC_FLAG_TYPE_DATA | ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (sync_ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)sync_ret;
        s_prle_psram_block_header_error_count++;
        return sync_ret;
    }

    bool ready = false;
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_prle_psram_block_state[block_idx] ==
        HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING) {
        s_prle_psram_block_state[block_idx] =
            HBPROBE_LA_PRLE_PSRAM_BLOCK_READY;
        s_prle_psram_block_ready_count++;
        s_prle_psram_block_finalized_count++;
        s_prle_psram_block_header_write_count++;
        hbprobe_la_prle_sequence_diag_note(&s_prle_seq_ready, block_sequence);
        if (s_prle_psram_block_payload_bytes > payload_bytes) {
            s_prle_psram_block_padding_bytes +=
                s_prle_psram_block_payload_bytes - payload_bytes;
        }
        s_prle_info.psram_block_last_sequence_low =
            (uint32_t)block_sequence;
        s_prle_info.psram_block_last_payload_bytes = payload_bytes;
        s_prle_info.psram_block_filling = 0U;
        s_prle_info.psram_segment_index = block_idx;
        s_prle_info.psram_segment_offset =
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + payload_bytes;
        s_prle_info.psram_write_offset =
            block_idx * s_prle_psram_block_bytes +
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + payload_bytes;
        hbprobe_la_prle_update_block_status_info();
        ready = true;
    } else {
        s_prle_psram_block_header_error_count++;
        s_prle_info.psram_overflow++;
        s_prle_info.last_error = (uint32_t)ESP_ERR_INVALID_STATE;
    }
    portEXIT_CRITICAL(&s_la_state_lock);

    s_prle_psram_worker_open_block[worker] = UINT32_MAX;
    s_prle_psram_worker_payload_offset[worker] = 0U;
    s_prle_psram_worker_frame_count[worker] = 0U;
    s_prle_psram_worker_flags[worker] = 0U;
    s_prle_psram_worker_block_sequence[worker] = UINT64_MAX;
    s_prle_psram_worker_block_open[worker] = false;

    if (ready) {
        hbprobe_la_prle_usb_stream_kick();
        return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

static void hbprobe_la_prle_release_direct_output_block(uint32_t block_idx)
{
    if (block_idx >= s_prle_psram_block_count ||
        s_prle_psram_block_state == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_prle_psram_block_state[block_idx] ==
        HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING) {
        s_prle_psram_block_state[block_idx] =
            HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
        hbprobe_la_prle_note_block_free_locked(block_idx);
    }
    hbprobe_la_prle_update_block_status_info();
    portEXIT_CRITICAL(&s_la_state_lock);
}

static bool hbprobe_la_prle_acquire_direct_output_stage(uint32_t block_idx,
                                                        uint32_t *stage_idx_out,
                                                        uint8_t **frame_dst,
                                                        uint32_t *frame_capacity)
{
    if (stage_idx_out == NULL || frame_dst == NULL || frame_capacity == NULL ||
        (block_idx >= s_prle_psram_block_count &&
         !(HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS &&
           block_idx == UINT32_MAX)) ||
        s_prle_output_stage_free_q == NULL ||
        s_prle_output_stage_bytes <= HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES) {
        return false;
    }

    uint32_t stage_idx = UINT32_MAX;
    const uint32_t acquire_start = esp_cpu_get_cycle_count();
    const TickType_t wait_ticks =
        HBPROBE_LA_PRLE_BLOCK_NONBLOCK_STAGE_ACQUIRE ? 0 : pdMS_TO_TICKS(3);
    if (xQueueReceive(s_prle_output_stage_free_q, &stage_idx,
                      wait_ticks) != pdTRUE ||
        stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT ||
        s_prle_output_stages[stage_idx].data == NULL) {
        hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_STAGE_ACQUIRE,
                                        esp_cpu_get_cycle_count() - acquire_start);
        s_prle_hot_stage_acquire_fail_count++;
        return false;
    }
    hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_STAGE_ACQUIRE,
                                    esp_cpu_get_cycle_count() - acquire_start);

    hbprobe_la_prle_reset_stage(stage_idx);
    s_prle_output_stages[stage_idx].block_idx = block_idx;
    s_prle_output_stages[stage_idx].write_offset = 0U;
    s_prle_output_stages[stage_idx].write_len =
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    *stage_idx_out = stage_idx;
    *frame_dst = s_prle_output_stages[stage_idx].data +
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    *frame_capacity = s_prle_output_stage_bytes -
        HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
    return true;
}

static esp_err_t hbprobe_la_prle_submit_direct_output_stage(uint32_t stage_idx,
                                                            uint32_t block_idx,
                                                            uint32_t payload_bytes,
                                                            uint32_t frame_count,
                                                            uint32_t flags,
                                                            uint64_t sequence)
{
    if (stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT ||
        (block_idx >= s_prle_psram_block_count &&
         !(HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS &&
           block_idx == UINT32_MAX)) ||
        s_prle_psram_block_state == NULL ||
        s_prle_output_stage_ready_q == NULL ||
        s_prle_output_stages[stage_idx].data == NULL ||
        payload_bytes > s_prle_output_stage_bytes -
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }

    hbprobe_la_prle_output_stage_t *stage = &s_prle_output_stages[stage_idx];
    if (HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS &&
        block_idx == UINT32_MAX) {
        stage->block_idx = UINT32_MAX;
        stage->payload_bytes = payload_bytes;
        stage->frame_count = frame_count;
        stage->flags = flags;
        stage->write_offset = 0U;
        stage->write_len = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + payload_bytes;
        stage->sequence = sequence;
        stage->final_chunk = true;
        if (xQueueSend(s_prle_output_stage_ready_q, &stage_idx, 0) != pdTRUE) {
            return ESP_ERR_NO_MEM;
        }
        return ESP_OK;
    }

    hbprobe_la_prle_fill_block_header(stage->data, block_idx, payload_bytes,
                                      frame_count, flags, sequence);
    stage->block_idx = block_idx;
    stage->payload_bytes = payload_bytes;
    stage->frame_count = frame_count;
    stage->flags = flags;
    stage->write_offset = 0U;
    stage->write_len = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + payload_bytes;
    stage->sequence = sequence;
    stage->final_chunk = true;

    bool state_ok = false;
    portENTER_CRITICAL(&s_la_state_lock);
    if (s_prle_psram_block_state[block_idx] ==
        HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING) {
        s_prle_psram_block_state[block_idx] =
            HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT;
        s_prle_info.psram_block_filling = 0U;
        state_ok = true;
    } else {
        s_prle_psram_block_header_error_count++;
        s_prle_info.psram_overflow++;
    }
    hbprobe_la_prle_update_block_status_info();
    portEXIT_CRITICAL(&s_la_state_lock);
    if (!state_ok) {
        return ESP_ERR_INVALID_STATE;
    }

    if (xQueueSend(s_prle_output_stage_ready_q, &stage_idx, 0) != pdTRUE) {
        portENTER_CRITICAL(&s_la_state_lock);
        if (s_prle_psram_block_state[block_idx] ==
            HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT) {
            s_prle_psram_block_state[block_idx] =
                HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
            hbprobe_la_prle_note_block_free_locked(block_idx);
        }
        s_prle_psram_block_header_error_count++;
        s_prle_info.psram_overflow++;
        hbprobe_la_prle_update_block_status_info();
        portEXIT_CRITICAL(&s_la_state_lock);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void hbprobe_la_prle_note_direct_block_done(uint32_t worker,
                                                   uint32_t frame_len,
                                                   uint32_t raw_len,
                                                   uint32_t rle_mask,
                                                   uint32_t raw_mask,
                                                   uint32_t total_us,
                                                   uint32_t encode_us,
                                                   uint32_t submit_us)
{
    portENTER_CRITICAL(&s_la_state_lock);
    if (worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        s_prle_block_worker_blocks[worker]++;
        s_prle_block_worker_total_us[worker] += total_us;
        if (total_us > s_prle_block_worker_max_us[worker]) {
            s_prle_block_worker_max_us[worker] = total_us;
        }
        s_prle_block_worker_encode_us[worker] += encode_us;
        if (encode_us > s_prle_block_worker_encode_max_us[worker]) {
            s_prle_block_worker_encode_max_us[worker] = encode_us;
        }
    }
    s_prle_block_direct_frame_count++;
    s_prle_block_direct_psram_us += submit_us;
    if (submit_us > s_prle_block_direct_psram_max_us) {
        s_prle_block_direct_psram_max_us = submit_us;
    }
    s_prle_block_direct_msync_us += submit_us;
    if (submit_us > s_prle_block_direct_msync_max_us) {
        s_prle_block_direct_msync_max_us = submit_us;
    }
    s_prle_info.bytes_written += frame_len;
    s_prle_info.raw_bytes_encoded += raw_len;
    s_prle_info.frame_count++;
    s_prle_info.last_frame_bytes = frame_len;
    if (s_prle_info.min_frame_bytes == UINT32_MAX ||
        frame_len < s_prle_info.min_frame_bytes) {
        s_prle_info.min_frame_bytes = frame_len;
    }
    s_prle_info.avg_frame_bytes =
        s_prle_info.frame_count ?
        (uint32_t)(s_prle_info.bytes_written / s_prle_info.frame_count) : 0U;
    if (frame_len > s_prle_info.max_frame_bytes) {
        s_prle_info.max_frame_bytes = frame_len;
    }
    s_prle_info.compression_ratio_x1000 =
        s_prle_info.bytes_written ?
        (uint32_t)((s_prle_info.raw_bytes_encoded * 1000ULL) /
                   s_prle_info.bytes_written) : 0U;
    s_prle_info.last_rle_mask = rle_mask;
    s_prle_info.last_raw_mask = raw_mask;
    if (rle_mask != 0U) {
        s_prle_info.rle_frame_count++;
    }
    if (raw_mask != 0U) {
        s_prle_info.raw_frame_count++;
    }
    hbprobe_la_prle_note_time(total_us, encode_us, submit_us);
    portEXIT_CRITICAL(&s_la_state_lock);
}

static void hbprobe_la_prle_note_direct_block_encoded(void)
{
    uint32_t encoded =
        __atomic_add_fetch(&s_prle_direct_encoded_blocks, 1U, __ATOMIC_RELAXED);
    s_prle_info.direct_encoded_blocks = encoded;
}

static void hbprobe_la_prle_note_direct_block_consumed(uint32_t worker)
{
    if (worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        __atomic_add_fetch(&s_prle_block_worker_consumed_count[worker], 1U,
                           __ATOMIC_RELAXED);
    }
    hbprobe_la_prle_note_direct_block_encoded();
}

static bool hbprobe_la_prle_encoder_dma2d_enabled(void)
{
    return HBPROBE_LA_PRLE_ENCODER_OWNED_DMA2D &&
           hbprobe_la_prle_block_worker_mode() &&
           s_prle_dma2d_pool != NULL;
}

static void hbprobe_la_prle_worker_dma2d_record_result(uint32_t worker,
                                                       uint32_t slot,
                                                       uint32_t stage_idx,
                                                       esp_err_t ret)
{
    if (worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT &&
        slot < HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT) {
        int64_t start_us = s_prle_worker_dma2d_start_us[worker][slot];
        uint32_t elapsed_us = start_us > 0 ?
            (uint32_t)(esp_timer_get_time() - start_us) : 0U;
        if (ret == ESP_OK) {
            s_prle_info.dma2d_write_count++;
            s_prle_info.dma2d_write_avg_us =
                s_prle_info.dma2d_write_count ?
                (uint32_t)(((uint64_t)s_prle_info.dma2d_write_avg_us *
                            (s_prle_info.dma2d_write_count - 1U) +
                            elapsed_us) /
                           s_prle_info.dma2d_write_count) : elapsed_us;
            if (elapsed_us > s_prle_info.dma2d_write_max_us) {
                s_prle_info.dma2d_write_max_us = elapsed_us;
            }
        }
        s_prle_info.dma2d_last_error = (uint32_t)ret;
        s_prle_worker_dma2d_start_us[worker][slot] = 0;
        s_prle_worker_dma2d_len[worker][slot] = 0U;
    }
    hbprobe_la_prle_note_writer_result(stage_idx, ret);
}

static esp_err_t hbprobe_la_prle_worker_dma2d_complete(uint32_t worker,
                                                       uint32_t slot,
                                                       TickType_t timeout_ticks,
                                                       bool force_on_timeout)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT ||
        slot >= HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT ||
        !s_prle_worker_dma2d_inflight[worker][slot]) {
        return ESP_OK;
    }
    esp_err_t ret = hbprobe_la_dma2d_m2m_wait_prepared(
        s_prle_worker_dma2d_transaction[worker][slot],
        s_prle_worker_dma2d_done_sem[worker][slot],
        timeout_ticks, force_on_timeout);
    if (ret == ESP_ERR_TIMEOUT && !force_on_timeout) {
        return ret;
    }
    if (ret == ESP_ERR_TIMEOUT && force_on_timeout) {
        hbprobe_la_dma_marker_end();
    }
    uint32_t stage_idx = s_prle_worker_dma2d_stage_idx[worker][slot];
    s_prle_worker_dma2d_stage_idx[worker][slot] = UINT32_MAX;
    s_prle_worker_dma2d_inflight[worker][slot] = false;
    hbprobe_la_prle_worker_dma2d_record_result(worker, slot, stage_idx, ret);
    return ret;
}

static inline void hbprobe_la_prle_worker_dma2d_poll(uint32_t worker)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        return;
    }
    for (uint32_t slot = 0; slot < HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT; slot++) {
        if (s_prle_worker_dma2d_inflight[worker][slot]) {
            (void)hbprobe_la_prle_worker_dma2d_complete(worker, slot, 0, false);
        }
    }
}

static esp_err_t hbprobe_la_prle_worker_dma2d_complete_all(
    uint32_t worker,
    TickType_t timeout_ticks,
    bool force_on_timeout)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        return ESP_OK;
    }
    esp_err_t first_error = ESP_OK;
    for (uint32_t slot = 0; slot < HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT; slot++) {
        esp_err_t ret = hbprobe_la_prle_worker_dma2d_complete(
            worker, slot, timeout_ticks, force_on_timeout);
        if (ret != ESP_OK && first_error == ESP_OK) {
            first_error = ret;
        }
    }
    return first_error;
}

static int hbprobe_la_prle_worker_dma2d_find_free_slot(uint32_t worker)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        return -1;
    }
    hbprobe_la_prle_worker_dma2d_poll(worker);
    for (uint32_t slot = 0; slot < HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT; slot++) {
        if (!s_prle_worker_dma2d_inflight[worker][slot]) {
            return (int)slot;
        }
    }
    return -1;
}

static esp_err_t hbprobe_la_prle_worker_dma2d_wait_for_slot(uint32_t worker,
                                                           uint32_t *out_slot)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT || out_slot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    int free_slot = hbprobe_la_prle_worker_dma2d_find_free_slot(worker);
    if (free_slot >= 0) {
        *out_slot = (uint32_t)free_slot;
        return ESP_OK;
    }
    if (s_la_marker_split_worker_pins) {
        hbprobe_la_marker_set(HBPROBE_LA_MARKER_STOP_LATENCY);
    }
    esp_err_t ret = hbprobe_la_prle_worker_dma2d_complete(
        worker, 0U, pdMS_TO_TICKS(2), false);
    if (s_la_marker_split_worker_pins) {
        hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_LATENCY);
    }
    if (ret != ESP_OK) {
        return ret;
    }
    free_slot = hbprobe_la_prle_worker_dma2d_find_free_slot(worker);
    if (free_slot < 0) {
        return ESP_ERR_TIMEOUT;
    }
    *out_slot = (uint32_t)free_slot;
    return ESP_OK;
}

static esp_err_t hbprobe_la_prle_worker_dma2d_start(uint32_t worker,
                                                    uint32_t stage_idx,
                                                    uint32_t payload_bytes,
                                                    uint32_t frame_count,
                                                    uint32_t flags,
                                                    uint64_t sequence)
{
    if (worker >= HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT ||
        stage_idx >= HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT ||
        payload_bytes == 0U || frame_count == 0U) {
        hbprobe_la_prle_return_stage(stage_idx);
        return ESP_ERR_INVALID_STATE;
    }

    hbprobe_la_prle_output_stage_t *stage = &s_prle_output_stages[stage_idx];
    if (stage->data == NULL ||
        payload_bytes > s_prle_output_stage_bytes -
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES) {
        hbprobe_la_prle_return_stage(stage_idx);
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t block_idx = UINT32_MAX;
    uint32_t write_offset = 0U;
    uint32_t write_len = 0U;
    const uint8_t *src = NULL;
    uint8_t *dst = NULL;
    bool byte_ring_payload = false;
    uint32_t restore_payload_offset = 0U;
    uint32_t restore_frame_count = 0U;
    uint32_t restore_flags = 0U;

    if (HBPROBE_LA_PRLE_WORKER_BYTE_RING &&
        hbprobe_la_prle_encoder_dma2d_enabled()) {
        if (!hbprobe_la_prle_worker_block_valid(worker) ||
            payload_bytes > s_prle_psram_block_payload_bytes) {
            hbprobe_la_prle_return_stage(stage_idx);
            return ESP_ERR_INVALID_ARG;
        }

        if (s_prle_psram_worker_block_open[worker] &&
            s_prle_psram_worker_payload_offset[worker] + payload_bytes >
                s_prle_psram_block_payload_bytes) {
            s_prle_psram_block_frame_split_count++;
            esp_err_t drain_ret = hbprobe_la_prle_worker_dma2d_complete_all(
                worker, pdMS_TO_TICKS(1000), true);
            if (drain_ret != ESP_OK) {
                s_prle_info.last_error = (uint32_t)drain_ret;
                s_prle_info.psram_overflow++;
                hbprobe_la_prle_request_stop_from_task();
                hbprobe_la_prle_return_stage(stage_idx);
                return drain_ret;
            }
            esp_err_t finalize_ret =
                hbprobe_la_prle_finalize_worker_output_block(worker);
            if (finalize_ret != ESP_OK) {
                s_prle_info.last_error = (uint32_t)finalize_ret;
                s_prle_info.psram_overflow++;
                hbprobe_la_prle_request_stop_from_task();
                hbprobe_la_prle_return_stage(stage_idx);
                return finalize_ret;
            }
        }

        if (!s_prle_psram_worker_block_open[worker] &&
            !hbprobe_la_prle_open_worker_output_block(worker)) {
            if (s_prle_info.psram_full_stop_requested == 0U) {
                s_prle_info.last_error = (uint32_t)ESP_ERR_NO_MEM;
                s_prle_info.psram_overflow++;
            }
            hbprobe_la_prle_return_stage(stage_idx);
            return ESP_ERR_NO_MEM;
        }

        block_idx = s_prle_psram_worker_open_block[worker];
        if (block_idx >= s_prle_psram_block_count ||
            s_prle_psram_block_state[block_idx] !=
                HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING) {
            s_prle_psram_block_header_error_count++;
            s_prle_info.psram_overflow++;
            s_prle_info.last_error = (uint32_t)ESP_ERR_INVALID_STATE;
            hbprobe_la_prle_return_stage(stage_idx);
            return ESP_ERR_INVALID_STATE;
        }

        restore_payload_offset = s_prle_psram_worker_payload_offset[worker];
        restore_frame_count = s_prle_psram_worker_frame_count[worker];
        restore_flags = s_prle_psram_worker_flags[worker];
        write_offset = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES +
            restore_payload_offset;
        write_len = payload_bytes;
        src = stage->data + HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
        dst = s_prle_psram + (size_t)block_idx * s_prle_psram_block_bytes +
            write_offset;

        s_prle_psram_worker_payload_offset[worker] += payload_bytes;
        s_prle_psram_worker_frame_count[worker] += frame_count;
        s_prle_psram_worker_flags[worker] |=
            flags & HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_STOP;

        stage->block_idx = block_idx;
        stage->payload_bytes = payload_bytes;
        stage->frame_count = frame_count;
        stage->flags = flags & HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_STOP;
        stage->write_offset = write_offset;
        stage->write_len = write_len;
        stage->sequence = sequence;
        stage->final_chunk = false;
        byte_ring_payload = true;

        s_prle_info.psram_block_last_sequence_low =
            (uint32_t)s_prle_psram_worker_block_sequence[worker];
        s_prle_info.psram_block_last_payload_bytes =
            s_prle_psram_worker_payload_offset[worker];
        s_prle_info.psram_segment_index = block_idx;
        s_prle_info.psram_segment_offset =
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES +
            s_prle_psram_worker_payload_offset[worker];
        s_prle_info.psram_write_offset =
            block_idx * s_prle_psram_block_bytes +
            HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES +
            s_prle_psram_worker_payload_offset[worker];
        hbprobe_la_prle_update_block_status_info();
    } else {
        if (!hbprobe_la_prle_acquire_direct_output_block_for_worker_sequence(
                worker, &block_idx, sequence)) {
            if (s_prle_info.psram_full_stop_requested == 0U) {
                s_prle_info.last_error = (uint32_t)ESP_ERR_NO_MEM;
                s_prle_info.psram_overflow++;
            }
            hbprobe_la_prle_return_stage(stage_idx);
            return ESP_ERR_NO_MEM;
        }

        uint32_t block_flags = flags;
        if (block_idx + 1U >= s_prle_psram_block_count) {
            block_flags |= HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP;
        }
        hbprobe_la_prle_fill_block_header(stage->data, block_idx, payload_bytes,
                                          frame_count, block_flags, sequence);
        stage->block_idx = block_idx;
        stage->payload_bytes = payload_bytes;
        stage->frame_count = frame_count;
        stage->flags = block_flags;
        stage->write_offset = 0U;
        stage->write_len = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES +
            payload_bytes;
        stage->sequence = sequence;
        stage->final_chunk = true;
        s_prle_info.psram_block_last_sequence_low = (uint32_t)sequence;
        s_prle_info.psram_block_last_payload_bytes = payload_bytes;

        bool state_ok = false;
        portENTER_CRITICAL(&s_la_state_lock);
        if (s_prle_psram_block_state[block_idx] ==
            HBPROBE_LA_PRLE_PSRAM_BLOCK_FILLING) {
            s_prle_psram_block_state[block_idx] =
                HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT;
            s_prle_info.psram_block_filling =
                hbprobe_la_prle_block_filling_status() ? 1U : 0U;
            state_ok = true;
        } else {
            s_prle_psram_block_header_error_count++;
            s_prle_info.psram_overflow++;
        }
        hbprobe_la_prle_update_block_status_info();
        portEXIT_CRITICAL(&s_la_state_lock);
        if (!state_ok) {
            hbprobe_la_prle_note_writer_result(stage_idx,
                                               ESP_ERR_INVALID_STATE);
            return ESP_ERR_INVALID_STATE;
        }

        write_offset = stage->write_offset;
        write_len = stage->write_len;
        src = stage->data;
        dst = s_prle_psram + (size_t)block_idx * s_prle_psram_block_bytes +
            write_offset;
    }

    uint32_t slot = 0U;
    esp_err_t slot_ret = hbprobe_la_prle_worker_dma2d_wait_for_slot(worker,
                                                                    &slot);
    if (slot_ret != ESP_OK) {
        if (byte_ring_payload) {
            s_prle_psram_worker_payload_offset[worker] =
                restore_payload_offset;
            s_prle_psram_worker_frame_count[worker] = restore_frame_count;
            s_prle_psram_worker_flags[worker] = restore_flags;
            hbprobe_la_prle_return_stage(stage_idx);
        } else {
            hbprobe_la_prle_note_writer_result(stage_idx, slot_ret);
        }
        return slot_ret;
    }
    if (slot >= HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT ||
        s_prle_worker_dma2d_inflight[worker][slot] ||
        s_prle_worker_dma2d_tx_desc[worker][slot] == NULL ||
        s_prle_worker_dma2d_rx_desc[worker][slot] == NULL ||
        s_prle_worker_dma2d_transaction[worker][slot] == NULL ||
        s_prle_worker_dma2d_done_sem[worker][slot] == NULL ||
        src == NULL || dst == NULL || write_len == 0U ||
        write_offset + write_len > s_prle_psram_block_bytes) {
        if (byte_ring_payload) {
            s_prle_psram_worker_payload_offset[worker] =
                restore_payload_offset;
            s_prle_psram_worker_frame_count[worker] = restore_frame_count;
            s_prle_psram_worker_flags[worker] = restore_flags;
            hbprobe_la_prle_return_stage(stage_idx);
        } else {
            hbprobe_la_prle_note_writer_result(stage_idx,
                                               ESP_ERR_INVALID_STATE);
        }
        return ESP_ERR_INVALID_STATE;
    }

    dma2d_descriptor_t *tx =
        hbprobe_la_dma2d_desc_at(s_prle_worker_dma2d_tx_desc[worker][slot], 0);
    dma2d_descriptor_t *rx =
        hbprobe_la_dma2d_desc_at(s_prle_worker_dma2d_rx_desc[worker][slot], 0);
    hbprobe_la_dma2d_init_desc_linear(tx, NULL, (void *)src, write_len, true);
    hbprobe_la_dma2d_init_desc_linear(rx, NULL, dst, write_len, false);

    (void)esp_cache_msync((void *)src, hbprobe_la_cache_sync_len(write_len),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(dst, hbprobe_la_cache_sync_len(write_len),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(s_prle_worker_dma2d_tx_desc[worker][slot],
                          HBPROBE_LA_CACHE_LINE_SIZE,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    (void)esp_cache_msync(s_prle_worker_dma2d_rx_desc[worker][slot],
                          HBPROBE_LA_CACHE_LINE_SIZE,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    dma2d_transfer_ability_t ability = {
        .desc_burst_en = true,
        .data_burst_length = 128,
        .access_ext_mem = true,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    hbprobe_la_dma_marker_begin();
    esp_err_t ret = hbprobe_la_dma2d_m2m_submit_prepared(
        s_prle_dma2d_pool, (intptr_t)tx, (intptr_t)rx, &ability,
        s_prle_worker_dma2d_transaction[worker][slot],
        &s_prle_worker_dma2d_wait_ctx[worker][slot],
        s_prle_worker_dma2d_done_sem[worker][slot], true);
    if (ret != ESP_OK) {
        hbprobe_la_dma_marker_end();
        if (byte_ring_payload) {
            s_prle_psram_worker_payload_offset[worker] =
                restore_payload_offset;
            s_prle_psram_worker_frame_count[worker] = restore_frame_count;
            s_prle_psram_worker_flags[worker] = restore_flags;
            hbprobe_la_prle_return_stage(stage_idx);
            hbprobe_la_prle_request_stop_from_task();
        } else {
            hbprobe_la_prle_note_writer_result(stage_idx, ret);
        }
        s_prle_info.dma2d_last_error = (uint32_t)ret;
        return ret;
    }

    s_prle_worker_dma2d_inflight[worker][slot] = true;
    s_prle_worker_dma2d_stage_idx[worker][slot] = stage_idx;
    s_prle_worker_dma2d_start_us[worker][slot] = esp_timer_get_time();
    s_prle_worker_dma2d_len[worker][slot] = write_len;
    return ESP_OK;
}

static HBPROBE_LA_PRLE_HOT_ATTR void hbprobe_la_prle_block_encode_task(void *arg)
{
    const uint32_t worker = (uint32_t)(uintptr_t)arg;
    if (s_la_marker_split_worker_pins) {
        (void)hbprobe_la_worker_marker_init(worker);
    }
    __atomic_add_fetch(&s_prle_block_worker_active_count, 1U,
                       __ATOMIC_RELAXED);
    while (true) {
        hbprobe_la_prle_worker_dma2d_poll(worker);
        hbprobe_la_prle_block_work_item_t work_item = {
            .idx = 0U,
            .sequence = 0U,
        };
        QueueHandle_t ready_q = worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT ?
            s_prle_block_ready_q[HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE ? 0U : worker] : NULL;
        if (ready_q == NULL ||
            xQueueReceive(ready_q, &work_item, pdMS_TO_TICKS(1)) != pdTRUE) {
            if (s_prle_encode_task_stop || s_prle_block_worker_stop) {
                break;
            }
            continue;
        }

        hbprobe_la_prle_worker_dma2d_poll(worker);
        hbprobe_la_worker_marker_set(worker);
        const int64_t total_start = esp_timer_get_time();
        const uint32_t idx = work_item.idx;
        if (idx >= s_prle_direct_block_count ||
            s_prle_direct_payload == NULL ||
            s_prle_direct_block_bytes == 0U ||
            !hbprobe_la_prle_usb_blocks_valid()) {
            s_prle_info.encode_overflow++;
            hbprobe_la_prle_note_direct_block_consumed(worker);
            hbprobe_la_worker_marker_clear(worker);
            continue;
        }

        const uint8_t *raw =
            s_prle_direct_payload + idx * s_prle_direct_block_bytes;
        const uint32_t raw_len = s_prle_direct_block_bytes;
        const uint32_t msync_raw_start = esp_cpu_get_cycle_count();
        (void)esp_cache_msync((void *)raw, hbprobe_la_cache_sync_len(raw_len),
                              ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        hbprobe_la_prle_hot_note_cycles(
            HBPROBE_LA_PRLE_HOT_RAW_MSYNC,
            esp_cpu_get_cycle_count() - msync_raw_start);
        hbprobe_la_prle_worker_dma2d_poll(worker);

        uint32_t block_idx = UINT32_MAX;
        uint64_t block_sequence = work_item.sequence;
        if (!HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS) {
            if (!hbprobe_la_prle_acquire_direct_output_block(&block_idx,
                                                             &block_sequence)) {
                hbprobe_la_prle_request_stop_from_task();
                hbprobe_la_prle_note_direct_block_consumed(worker);
                hbprobe_la_worker_marker_clear(worker);
                continue;
            }
        }
        hbprobe_la_prle_worker_dma2d_poll(worker);

        uint32_t stage_idx = UINT32_MAX;
        uint8_t *stage_frame_dst = NULL;
        uint32_t stage_frame_capacity = 0U;
        const bool scratch_encode =
            HBPROBE_LA_PRLE_BLOCK_SCRATCH_ENCODE &&
            worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT &&
            s_prle_block_worker_scratch[worker] != NULL &&
            s_prle_block_worker_scratch_bytes != 0U;
        uint8_t *frame_dst = scratch_encode ?
            s_prle_block_worker_scratch[worker] : NULL;
        uint32_t frame_capacity = scratch_encode ?
            s_prle_block_worker_scratch_bytes : 0U;
        if (!scratch_encode &&
            !hbprobe_la_prle_acquire_direct_output_stage(block_idx,
                                                         &stage_idx,
                                                         &stage_frame_dst,
                                                         &stage_frame_capacity)) {
            if (!HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS) {
                hbprobe_la_prle_release_direct_output_block(block_idx);
            }
            s_prle_info.psram_overflow++;
            hbprobe_la_prle_note_direct_block_consumed(worker);
            hbprobe_la_worker_marker_clear(worker);
            continue;
        }
        if (!scratch_encode) {
            frame_dst = stage_frame_dst;
            frame_capacity = stage_frame_capacity;
        }
        hbprobe_la_prle_worker_dma2d_poll(worker);

        uint32_t frame_len = 0U;
        uint32_t rle_mask = 0U;
        uint32_t raw_mask = 0U;
        uint32_t sample_count = 0U;
        const int64_t encode_start = esp_timer_get_time();
#if HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT
        hbprobe_la_comp_block_t frame_block = {
            .data = frame_dst,
            .sequence = block_sequence,
            .len = 0U,
        };
        bool ok = hbprobe_la_prle_encode_pair_word_rle_frame_with_capacity(
            raw, raw_len, &frame_block, frame_capacity,
            s_prle_info.active_channels, false, 0U, 0U);
        frame_len = (uint32_t)frame_block.len;
        rle_mask = s_prle_info.last_rle_mask;
        raw_mask = s_prle_info.last_raw_mask;
        (void)hbprobe_la_prle_pair_layout_info(raw_len,
                                               s_prle_info.active_channels,
                                               NULL, &sample_count, NULL,
                                               NULL);
#else
        bool ok = hbprobe_la_prle_encode_pair_word_rle_frame_direct(
            raw, raw_len, frame_dst, frame_capacity, (uint32_t)block_sequence,
            s_prle_info.active_channels, false, 0U, &frame_len, &rle_mask,
            &raw_mask, &sample_count);
#endif
        const uint32_t encode_us =
            (uint32_t)(esp_timer_get_time() - encode_start);
        hbprobe_la_prle_worker_dma2d_poll(worker);
        if (!ok || frame_len == 0U || frame_len > frame_capacity) {
            if (stage_idx != UINT32_MAX) {
                hbprobe_la_prle_return_stage(stage_idx);
            }
            if (!HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS) {
                hbprobe_la_prle_release_direct_output_block(block_idx);
            }
            s_prle_info.encode_overflow++;
            hbprobe_la_prle_note_direct_block_consumed(worker);
            hbprobe_la_worker_marker_clear(worker);
            continue;
        }

        if (scratch_encode) {
            if (!hbprobe_la_prle_acquire_direct_output_stage(block_idx,
                                                             &stage_idx,
                                                             &stage_frame_dst,
                                                             &stage_frame_capacity)) {
                if (!HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS) {
                    hbprobe_la_prle_release_direct_output_block(block_idx);
                }
                s_prle_info.psram_overflow++;
                hbprobe_la_prle_note_direct_block_consumed(worker);
                hbprobe_la_worker_marker_clear(worker);
                continue;
            }
            if (frame_len > stage_frame_capacity) {
                hbprobe_la_prle_return_stage(stage_idx);
                if (!HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS) {
                    hbprobe_la_prle_release_direct_output_block(block_idx);
                }
                s_prle_info.encode_overflow++;
                hbprobe_la_prle_note_direct_block_consumed(worker);
                hbprobe_la_worker_marker_clear(worker);
                continue;
            }
            const uint32_t copy_start = esp_cpu_get_cycle_count();
            memcpy(stage_frame_dst, frame_dst, frame_len);
            hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_STAGE_COPY,
                                            esp_cpu_get_cycle_count() - copy_start);
        }

        uint32_t flags = HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_FINAL;
        if (!HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS &&
            block_idx + 1U >= s_prle_psram_block_count) {
            flags |= HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_WRAP;
        }
        if (!s_la_marker_split_worker_pins) {
            hbprobe_la_marker_set(HBPROBE_LA_MARKER_STOP_LATENCY);
        }
        const int64_t queue_start = esp_timer_get_time();
        esp_err_t queue_ret = ESP_OK;
        bool dma_start_attempted = false;
        if (hbprobe_la_prle_encoder_dma2d_enabled()) {
            dma_start_attempted = true;
            queue_ret = hbprobe_la_prle_worker_dma2d_start(
                worker, stage_idx, frame_len, 1U, flags, block_sequence);
        } else {
            queue_ret = hbprobe_la_prle_submit_direct_output_stage(
                stage_idx, block_idx, frame_len, 1U, flags, block_sequence);
        }
        const uint32_t queue_us = (uint32_t)(esp_timer_get_time() - queue_start);
        if (queue_ret != ESP_OK) {
            if (!s_la_marker_split_worker_pins) {
                hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_LATENCY);
            }
            if (!hbprobe_la_prle_encoder_dma2d_enabled() ||
                !dma_start_attempted) {
                hbprobe_la_prle_return_stage(stage_idx);
            }
            if (!HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS) {
                hbprobe_la_prle_release_direct_output_block(block_idx);
            }
            if (s_prle_info.psram_full_stop_requested == 0U) {
                s_prle_info.last_error = (uint32_t)queue_ret;
                s_prle_info.psram_overflow++;
            }
            hbprobe_la_prle_note_direct_block_consumed(worker);
            hbprobe_la_worker_marker_clear(worker);
            continue;
        }

        if (!s_la_marker_split_worker_pins) {
            hbprobe_la_marker_clear(HBPROBE_LA_MARKER_STOP_LATENCY);
        }
        const uint32_t total_us =
            (uint32_t)(esp_timer_get_time() - total_start);
        hbprobe_la_prle_note_direct_block_done(worker, frame_len, raw_len,
                                               rle_mask, raw_mask, total_us,
                                               encode_us, queue_us);
        s_prle_info.psram_block_last_sequence_low = (uint32_t)block_sequence;
        s_prle_info.psram_block_last_payload_bytes = frame_len;
        hbprobe_la_prle_note_direct_block_consumed(worker);
        hbprobe_la_worker_marker_clear(worker);
        (void)sample_count;
    }

    if (hbprobe_la_prle_encoder_dma2d_enabled()) {
        (void)hbprobe_la_prle_worker_dma2d_complete_all(
            worker, pdMS_TO_TICKS(1000), true);
        if (HBPROBE_LA_PRLE_WORKER_BYTE_RING) {
            esp_err_t flush_ret =
                hbprobe_la_prle_finalize_worker_output_block(worker);
            if (flush_ret != ESP_OK) {
                s_prle_info.last_error = (uint32_t)flush_ret;
                s_prle_info.psram_overflow++;
            }
        }
    }
    hbprobe_la_worker_marker_release(worker);
    if (worker < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT) {
        s_prle_block_workers[worker] = NULL;
    }
    __atomic_sub_fetch(&s_prle_block_worker_active_count, 1U,
                       __ATOMIC_RELAXED);
    vTaskDelete(NULL);
}

static void hbprobe_la_prle_encode_task(void *arg)
{
    (void)arg;
    uint32_t idx = 0;
    hbprobe_la_comp_block_t block = { 0 };
    block.data = s_prle_frame;

    while (true) {
        if (xQueueReceive(s_prle_raw_ready_q, &idx, pdMS_TO_TICKS(1)) != pdTRUE) {
            if (s_prle_encode_task_stop) {
                break;
            }
            continue;
        }

        block.sequence = s_prle_info.frame_count;
        block.len = 0;
        hbprobe_la_prle_hot_tick_record_t hot_record = {
            .sequence = (uint32_t)block.sequence,
            .t_queue_pop = esp_cpu_get_cycle_count(),
        };
        const int64_t total_start = esp_timer_get_time();
        const int64_t encode_start = total_start;
        bool rejected = false;
        bool early_abort = false;
        const uint8_t *raw = NULL;
        uint32_t raw_len = 0U;
        bool direct_mode = hbprobe_la_prle_direct_mode();
        if (direct_mode) {
            if (idx >= s_prle_direct_block_count ||
                s_prle_direct_payload == NULL ||
                s_prle_direct_block_bytes == 0U) {
                s_prle_info.encode_overflow++;
                continue;
            }
            raw = s_prle_direct_payload + idx * s_prle_direct_block_bytes;
            raw_len = s_prle_direct_block_bytes;
            const uint32_t msync_start = esp_cpu_get_cycle_count();
            (void)esp_cache_msync((void *)raw, hbprobe_la_cache_sync_len(raw_len),
                                  ESP_CACHE_MSYNC_FLAG_DIR_M2C);
            hot_record.t_msync_done = esp_cpu_get_cycle_count();
            hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_RAW_MSYNC,
                                            hot_record.t_msync_done - msync_start);
        } else {
            if (idx >= HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT ||
                s_prle_raw_blocks[idx].data == NULL ||
                s_prle_raw_blocks[idx].len == 0U) {
                hbprobe_la_prle_return_raw_block(idx);
                continue;
            }
            raw = s_prle_raw_blocks[idx].data;
            raw_len = (uint32_t)s_prle_raw_blocks[idx].len;
            hot_record.t_msync_done = esp_cpu_get_cycle_count();
        }
        hot_record.raw_len = raw_len;
        hot_record.t_encode_start = esp_cpu_get_cycle_count();
        bool entropy_valid = false;
        uint32_t entropy_raw_force_mask = 0U;
        uint32_t pair_encode_extra_cycles = 0U;
        uint32_t group_raw_sample_count = 0U;
        uint32_t group_raw_pair_mask = 0U;
        bool group_raw_direct = false;
        bool ok = false;
        if (direct_mode) {
            uint32_t group_count = 0U;
            uint32_t active_pairs = 0U;
            const uint32_t precheck_start = esp_cpu_get_cycle_count();
            if (raw != NULL &&
                hbprobe_la_prle_fixed_blocks_enabled() &&
                hbprobe_la_prle_pair_layout_info(raw_len,
                                                 s_prle_info.active_channels,
                                                 &group_count,
                                                 &group_raw_sample_count,
                                                 &active_pairs,
                                                 &group_raw_pair_mask)) {
                entropy_raw_force_mask =
                    hbprobe_la_prle_entropy_force_mask(raw, group_count,
                                                       active_pairs);
                entropy_raw_force_mask =
                    hbprobe_la_prle_apply_user_raw_mask(active_pairs,
                                                        entropy_raw_force_mask) &
                    group_raw_pair_mask;
                pair_encode_extra_cycles =
                    esp_cpu_get_cycle_count() - precheck_start;
                entropy_valid = true;
                group_raw_direct =
                    entropy_raw_force_mask == group_raw_pair_mask;
            }
            if (group_raw_direct) {
                block.len = HBPROBE_LA_FRAME_HEADER_SIZE + raw_len;
                s_prle_info.last_rle_mask = 0U;
                s_prle_info.last_raw_mask = group_raw_pair_mask;
                hbprobe_la_prle_profile_add(&s_prle_profile_group_raw_fast_count, 1U);
                hbprobe_la_prle_hot_note_cycles(
                    HBPROBE_LA_PRLE_HOT_PAIR_ENCODE,
                    pair_encode_extra_cycles);
                ok = true;
            } else {
                ok = hbprobe_la_prle_encode_pair_word_rle_frame(
                    raw, raw_len, &block, s_prle_info.active_channels,
                    entropy_valid, entropy_raw_force_mask,
                    pair_encode_extra_cycles);
            }
        } else {
            ok = hbprobe_la_encode_rle_block(raw, raw_len, &block,
                                             &rejected, &early_abort);
        }
        hot_record.t_encode_done = esp_cpu_get_cycle_count();
        const uint32_t encode_us = (uint32_t)(esp_timer_get_time() - encode_start);

        uint32_t psram_us = 0;
        if (!ok || block.len == 0U || block.len > s_prle_frame_bytes) {
            s_prle_info.encode_overflow++;
        } else if (s_prle_psram == NULL || s_prle_psram_bytes == 0U) {
            s_prle_info.psram_overflow++;
            hbprobe_la_prle_request_stop_from_task();
        } else {
            uint32_t write_offset = 0U;
            esp_err_t write_ret = ESP_OK;
            const uint32_t append_start = esp_cpu_get_cycle_count();
            if (hbprobe_la_prle_fixed_blocks_enabled()) {
                if (group_raw_direct) {
                    write_ret = hbprobe_la_prle_append_group_raw_frame_to_block(
                        raw, raw_len, block.sequence, group_raw_sample_count,
                        group_raw_pair_mask, &write_offset, &psram_us);
                } else {
                    write_ret = hbprobe_la_prle_append_frame_to_block(
                        block.data, (uint32_t)block.len, &write_offset,
                        &psram_us);
                }
            } else {
                if (!hbprobe_la_prle_reserve_psram_span((uint32_t)block.len, &write_offset) ||
                    write_offset + block.len > s_prle_psram_bytes) {
                    s_prle_info.psram_overflow++;
                    hbprobe_la_prle_request_stop_from_task();
                    if (!direct_mode) {
                        hbprobe_la_prle_return_raw_block(idx);
                    } else {
                        s_prle_direct_encoded_blocks++;
                        s_prle_info.direct_encoded_blocks = s_prle_direct_encoded_blocks;
                    }
                    continue;
                }
                if (direct_mode && block.len >= HBPROBE_LA_PRLE_DMA2D_MIN_BYTES) {
                    write_ret = hbprobe_la_prle_write_psram_dma2d(block.data,
                                                                  write_offset,
                                                                  (uint32_t)block.len,
                                                                  &psram_us);
                } else {
                    const int64_t write_start = esp_timer_get_time();
                    memcpy(s_prle_psram + write_offset, block.data, block.len);
                    psram_us = (uint32_t)(esp_timer_get_time() - write_start);
                }
            }
            hot_record.t_append_done = esp_cpu_get_cycle_count();
            hbprobe_la_prle_hot_note_cycles(HBPROBE_LA_PRLE_HOT_APPEND,
                                            hot_record.t_append_done - append_start);
            if (write_ret != ESP_OK) {
                s_prle_info.psram_overflow++;
                s_prle_info.last_error = (uint32_t)write_ret;
                hbprobe_la_prle_request_stop_from_task();
                if (!direct_mode) {
                    hbprobe_la_prle_return_raw_block(idx);
                } else {
                    s_prle_direct_encoded_blocks++;
                    s_prle_info.direct_encoded_blocks = s_prle_direct_encoded_blocks;
                }
                continue;
            }
            hbprobe_la_prle_commit_psram_write(write_offset, (uint32_t)block.len,
                                               raw_len, psram_us);
            if (!direct_mode) {
                if (early_abort || rejected) {
                    s_prle_info.raw_frame_count++;
                } else {
                    s_prle_info.rle_frame_count++;
                }
                s_prle_info.last_rle_mask = s_counters.word_rle_last_rle_mask;
                s_prle_info.last_raw_mask = s_counters.word_rle_last_raw_mask;
            } else {
                if (s_prle_info.last_rle_mask != 0U) {
                    s_prle_info.rle_frame_count++;
                }
                if (s_prle_info.last_raw_mask != 0U) {
                    s_prle_info.raw_frame_count++;
                }
            }
            const uint32_t total_us = (uint32_t)(esp_timer_get_time() - total_start);
            hot_record.frame_len = (uint32_t)block.len;
            hot_record.t_total_done = esp_cpu_get_cycle_count();
            hot_record.rle_mask = s_prle_info.last_rle_mask;
            hot_record.raw_mask = s_prle_info.last_raw_mask;
            hbprobe_la_prle_hot_store_tick(&hot_record);
            hbprobe_la_prle_note_time(total_us, encode_us, psram_us);
        }
        if (direct_mode) {
            s_prle_direct_encoded_blocks++;
            s_prle_info.direct_encoded_blocks = s_prle_direct_encoded_blocks;
        } else {
            hbprobe_la_prle_return_raw_block(idx);
        }
    }

    if (hbprobe_la_prle_fixed_blocks_enabled() && s_prle_psram_block_open) {
        uint32_t flush_us = 0U;
        esp_err_t ret = hbprobe_la_prle_finalize_block(
            HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_FINAL |
            HBPROBE_LA_PRLE_PSRAM_BLOCK_FLAG_STOP,
            &flush_us);
        if (ret != ESP_OK) {
            s_prle_info.last_error = (uint32_t)ret;
            s_prle_info.psram_overflow++;
        }
    }

    s_prle_encode_task = NULL;
    vTaskDelete(NULL);
}

static bool IRAM_ATTR hbprobe_la_parlio_partial_cb(parlio_rx_unit_handle_t rx_unit,
                                                   const parlio_rx_event_data_t *edata,
                                                   void *user_data)
{
    (void)rx_unit;
    (void)user_data;
    BaseType_t hp_task_woken = pdFALSE;

    hbprobe_la_bench_mode_t bench_mode = s_bench_mode;
    if (s_active && bench_mode != HBPROBE_LA_BENCH_OFF) {
        const uint32_t callback_start = esp_cpu_get_cycle_count();
        if (edata == NULL || edata->data == NULL || edata->recv_bytes == 0U) {
            const uint32_t callback_cycles = esp_cpu_get_cycle_count() - callback_start;
            hbprobe_la_note_bench_partial_from_isr(0, 0, callback_cycles);
            s_counters.rx_overflow++;
            return false;
        }

        const uint32_t recv_bytes = (uint32_t)edata->recv_bytes;
        uint32_t copied_bytes = 0;
        uint64_t raw_mem_bytes_after_callback = 0;
        if (bench_mode == HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM) {
            hbprobe_la_prle_partial_from_isr(edata, &copied_bytes, &hp_task_woken);
        } else if (bench_mode == HBPROBE_LA_BENCH_RX_MEMCPY_ONLY) {
            size_t copy_len = edata->recv_bytes;
            if (copy_len > HBPROBE_LA_RAW_BLOCK_SIZE) {
                copy_len = HBPROBE_LA_RAW_BLOCK_SIZE;
                s_counters.rx_overflow++;
                s_counters.benchmark_raw_overflow++;
            }
            uint32_t idx = s_bench_raw_write_idx;
            if (idx >= HBPROBE_LA_RAW_BLOCK_COUNT || s_raw_blocks[idx].data == NULL) {
                s_counters.rx_overflow++;
                s_counters.benchmark_raw_overflow++;
            } else {
                memcpy(s_raw_blocks[idx].data, edata->data, copy_len);
                copied_bytes = (uint32_t)copy_len;
                s_raw_blocks[idx].len = copy_len & ~(size_t)7U;
                idx++;
                if (idx >= HBPROBE_LA_RAW_BLOCK_COUNT) {
                    idx = 0;
                }
                s_bench_raw_write_idx = idx;
                if (s_bench_raw_blocks_seen < HBPROBE_LA_RAW_BLOCK_COUNT) {
                    s_bench_raw_blocks_seen++;
                    if (s_bench_raw_blocks_seen > s_counters.raw_ring_high_watermark) {
                        s_counters.raw_ring_high_watermark = s_bench_raw_blocks_seen;
                    }
                }
            }
        } else if (bench_mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM) {
            size_t copy_len = 0;
            uint32_t write_offset = s_raw_mem_write_offset;
            if (s_raw_mem_stop_requested) {
                s_counters.raw_mem_late_callbacks_after_full++;
            } else if (s_raw_mem_buffer == NULL || s_raw_mem_buffer_bytes == 0U ||
                       write_offset >= s_raw_mem_buffer_bytes) {
                s_counters.raw_mem_buffer_overflow++;
                s_counters.rx_overflow++;
                if (s_raw_mem_auto_stop) {
                    hbprobe_la_raw_mem_request_stop_from_isr(HBPROBE_LA_RAW_MEM_STOP_BUFFER_FULL,
                                                            &hp_task_woken);
                }
            } else {
                uint32_t remaining = s_raw_mem_buffer_bytes - write_offset;
                copy_len = edata->recv_bytes;
                uint64_t target_remaining = UINT64_MAX;
                if (s_raw_mem_auto_stop && s_raw_mem_target_bytes != 0U &&
                    s_counters.raw_mem_bytes_captured < s_raw_mem_target_bytes) {
                    target_remaining = s_raw_mem_target_bytes - s_counters.raw_mem_bytes_captured;
                    if (copy_len > target_remaining) {
                        copy_len = (size_t)target_remaining;
                    }
                }
                if (copy_len > remaining) {
                    copy_len = remaining;
                    s_counters.raw_mem_buffer_overflow++;
                    s_counters.rx_overflow++;
                }
                if (copy_len > 0U) {
                    memcpy(s_raw_mem_buffer + write_offset, edata->data, copy_len);
                    s_raw_mem_write_offset = write_offset + (uint32_t)copy_len;
                    copied_bytes = (uint32_t)copy_len;
                    s_counters.raw_mem_bytes_captured += copy_len;
                    s_counters.raw_mem_copy_bytes_total += copy_len;
                    raw_mem_bytes_after_callback = s_counters.raw_mem_bytes_captured;
                }
                if (s_raw_mem_auto_stop) {
                    if (s_raw_mem_target_bytes != 0U &&
                        s_counters.raw_mem_bytes_captured >= s_raw_mem_target_bytes) {
                        hbprobe_la_raw_mem_request_stop_from_isr(HBPROBE_LA_RAW_MEM_STOP_TARGET,
                                                                &hp_task_woken);
                    } else if (s_raw_mem_write_offset >= s_raw_mem_buffer_bytes) {
                        hbprobe_la_raw_mem_request_stop_from_isr(HBPROBE_LA_RAW_MEM_STOP_BUFFER_FULL,
                                                                &hp_task_woken);
                    }
                }
            }
        } else if (hbprobe_la_bench_mode_is_raw_mem_direct(bench_mode)) {
            hbprobe_la_marker_set(HBPROBE_LA_MARKER_CALLBACK);
            const uintptr_t data_addr = (uintptr_t)edata->data;
            const uintptr_t data_end = data_addr + edata->recv_bytes;
            const uintptr_t payload_addr = (uintptr_t)s_raw_mem_direct_payload;
            const uintptr_t payload_end = payload_addr + s_raw_mem_direct_payload_bytes;

            if (s_raw_mem_stop_requested) {
                s_counters.raw_mem_late_callbacks_after_full++;
            } else {
                if (s_raw_mem_first_callback_seen == 0U) {
                    s_raw_mem_first_callback_seen = 1U;
                    s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_RUNNING;
                }
                bool data_in_range =
                    s_raw_mem_direct_payload != NULL &&
                    s_raw_mem_direct_payload_bytes != 0U &&
                    data_end >= data_addr &&
                    data_addr >= payload_addr &&
                    data_end <= payload_end;
                hbprobe_la_marker_set(HBPROBE_LA_MARKER_SEGMENT);
                if (!data_in_range) {
                    s_counters.raw_mem_edata_out_of_range_count++;
                }
                if (data_in_range) {
                    uint32_t seg_idx = s_raw_mem_direct_segment_count;
                    if (seg_idx < HBPROBE_LA_RAW_MEM_DIRECT_SEGMENT_MAX) {
                        s_raw_mem_direct_segments[seg_idx].offset =
                            (uint32_t)(data_addr - payload_addr);
                        s_raw_mem_direct_segments[seg_idx].len = recv_bytes;
                        s_raw_mem_direct_segment_count = seg_idx + 1U;
                        s_raw_mem_direct_segment_bytes += recv_bytes;
                    } else {
                        s_counters.raw_mem_buffer_overflow++;
                        s_counters.rx_overflow++;
                    }
                }
                if (s_raw_mem_last_edata_addr != 0U && data_addr < s_raw_mem_last_edata_addr) {
                    s_counters.raw_mem_descriptor_wrap_count++;
                }
                s_raw_mem_last_edata_addr = data_addr;
                if (s_counters.raw_mem_edata_addr_min == 0U ||
                    data_addr < (uintptr_t)s_counters.raw_mem_edata_addr_min) {
                    s_counters.raw_mem_edata_addr_min = (uint32_t)data_addr;
                }
                if (data_addr > (uintptr_t)s_counters.raw_mem_edata_addr_max) {
                    s_counters.raw_mem_edata_addr_max = (uint32_t)data_addr;
                }
                s_counters.raw_mem_bytes_observed += recv_bytes;
                s_counters.raw_mem_bytes_captured += recv_bytes;
                raw_mem_bytes_after_callback = s_counters.raw_mem_bytes_observed;

                if (s_raw_mem_auto_stop && s_raw_mem_target_bytes != 0U &&
                    s_counters.raw_mem_bytes_observed >= s_raw_mem_target_bytes) {
                    hbprobe_la_raw_mem_request_stop_from_isr(HBPROBE_LA_RAW_MEM_STOP_TARGET,
                                                            &hp_task_woken);
                }
                hbprobe_la_marker_clear(HBPROBE_LA_MARKER_SEGMENT);
            }
            hbprobe_la_marker_clear(HBPROBE_LA_MARKER_CALLBACK);
        } else if (bench_mode == HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY) {
            raw_mem_bytes_after_callback = s_counters.partial_total_bytes + recv_bytes;
        }

        if (raw_mem_bytes_after_callback != 0ULL) {
            uint64_t callback_us = (uint64_t)esp_timer_get_time();
            if (s_counters.raw_mem_first_callback_us == 0ULL) {
                s_counters.raw_mem_first_callback_us = callback_us;
                s_counters.raw_mem_bytes_at_first_callback = raw_mem_bytes_after_callback;
            }
            s_counters.raw_mem_last_callback_us = callback_us;
            s_counters.raw_mem_bytes_at_last_callback = raw_mem_bytes_after_callback;
        }

        const uint32_t callback_cycles = esp_cpu_get_cycle_count() - callback_start;
        hbprobe_la_note_bench_partial_from_isr(recv_bytes, copied_bytes, callback_cycles);
        if (hp_task_woken == pdTRUE) {
            portYIELD_FROM_ISR();
        }
        return false;
    }

    if (!s_active || edata == NULL || edata->data == NULL || edata->recv_bytes == 0U) {
        if (!s_debug_capture_active || edata == NULL || edata->data == NULL ||
            edata->recv_bytes == 0U || s_debug_capture == NULL) {
            return false;
        }

        size_t copy_len = edata->recv_bytes;
        if (copy_len > s_debug_capture_requested_len) {
            copy_len = s_debug_capture_requested_len;
            s_debug_capture_overflow++;
        }
        if (copy_len > HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE) {
            copy_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
            s_debug_capture_overflow++;
        }
        copy_len &= ~(size_t)7U;
        if (copy_len > 0U) {
            memcpy(s_debug_capture, edata->data, copy_len);
        }
        s_debug_capture_len = (uint32_t)copy_len;
        s_debug_capture_done = true;
        s_debug_capture_active = false;
        return false;
    }

    uint32_t idx = 0;
    if (xQueueReceiveFromISR(s_raw_free_q, &idx, &hp_task_woken) != pdTRUE) {
        hbprobe_la_note_partial_from_isr((uint32_t)edata->recv_bytes, 0);
        s_counters.rx_overflow++;
        return hp_task_woken == pdTRUE;
    }
    hbprobe_la_note_raw_take_from_isr();

    size_t copy_len = edata->recv_bytes;
    if (copy_len > HBPROBE_LA_RAW_BLOCK_SIZE) {
        copy_len = HBPROBE_LA_RAW_BLOCK_SIZE;
        s_counters.rx_overflow++;
    }
    memcpy(s_raw_blocks[idx].data, edata->data, copy_len);
    hbprobe_la_note_partial_from_isr((uint32_t)edata->recv_bytes, (uint32_t)copy_len);
    s_raw_blocks[idx].len = copy_len & ~(size_t)7U;
    if (s_raw_blocks[idx].len > 0U) {
        if (xQueueSendFromISR(s_raw_ready_q, &idx, &hp_task_woken) != pdTRUE) {
            s_counters.rx_overflow++;
            s_raw_blocks[idx].len = 0;
            hbprobe_la_note_raw_free_from_isr();
            (void)xQueueSendFromISR(s_raw_free_q, &idx, &hp_task_woken);
        }
    } else {
        hbprobe_la_note_raw_free_from_isr();
        (void)xQueueSendFromISR(s_raw_free_q, &idx, &hp_task_woken);
    }

    return hp_task_woken == pdTRUE;
}

static void hbprobe_la_encode_task(void *arg)
{
    (void)arg;
    uint32_t raw_idx = 0;

    while (true) {
        if (xQueueReceive(s_raw_ready_q, &raw_idx, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        uint32_t comp_idx = 0;
        if (xQueueReceive(s_comp_free_q, &comp_idx, 0) != pdTRUE) {
            s_counters.comp_overflow++;
            hbprobe_la_free_raw_block(raw_idx);
            continue;
        }
        hbprobe_la_note_comp_take();

        hbprobe_la_comp_block_t *comp = &s_comp_blocks[comp_idx];
        comp->state = HBPROBE_LA_BLOCK_FILLING;
        comp->sequence = s_sequence++;

        s_counters.raw_bytes += s_raw_blocks[raw_idx].len;
        hbprobe_la_comp_policy_t policy = hbprobe_la_select_comp_policy();
        s_counters.comp_policy_current = policy;
        int64_t encode_start_us = esp_timer_get_time();
        bool rle_rejected = false;
        bool rle_early_abort = false;
        bool ok = false;
        if (policy == HBPROBE_LA_COMP_RAW) {
            ok = hbprobe_la_encode_raw_block_fast(s_raw_blocks[raw_idx].data,
                                                  s_raw_blocks[raw_idx].len,
                                                  comp);
        } else {
            ok = hbprobe_la_encode_rle_block(s_raw_blocks[raw_idx].data,
                                             s_raw_blocks[raw_idx].len,
                                             comp, &rle_rejected, &rle_early_abort);
        }
        uint32_t encode_us = (uint32_t)(esp_timer_get_time() - encode_start_us);
        hbprobe_la_note_encode_time(encode_us);
        if (policy == HBPROBE_LA_COMP_RAW) {
            hbprobe_la_note_raw_path_time(encode_us);
        } else {
            hbprobe_la_note_rle_path_time(encode_us);
        }
        hbprobe_la_free_raw_block(raw_idx);

        if (!ok || comp->len == 0U) {
            s_counters.comp_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
            continue;
        }

        comp->state = HBPROBE_LA_BLOCK_READY_UNSYNCED;
        s_counters.frames++;
        if (policy == HBPROBE_LA_COMP_RAW || rle_early_abort) {
            s_counters.comp_raw_frame_count++;
        } else {
            s_counters.comp_rle_frame_count++;
            if (rle_rejected) {
                s_counters.comp_rle_rejected_count++;
            }
        }
        if (rle_early_abort) {
            s_counters.comp_rle_early_abort_count++;
            s_counters.comp_rle_rejected_count++;
        }
        s_counters.compressed_bytes += comp->len;
        s_counters.compressed_payload_bytes += comp->len;
        if (xQueueSend(s_comp_unsynced_q, &comp_idx, 0) != pdTRUE) {
            s_counters.comp_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
        }
    }
}

static void hbprobe_la_sync_task(void *arg)
{
    (void)arg;
    uint32_t comp_idx = 0;

    while (true) {
        if (xQueueReceive(s_comp_unsynced_q, &comp_idx, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        hbprobe_la_comp_block_t *comp = &s_comp_blocks[comp_idx];
        // The USB task copies CPU-written compressed frames into an aggregate
        // USB DMA buffer. Only that final aggregate buffer needs C2M cache sync.
        comp->state = HBPROBE_LA_BLOCK_READY_SYNCED;
        if (xQueueSend(s_comp_synced_q, &comp_idx, 0) != pdTRUE) {
            s_counters.usb_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
        }
    }
}

static void hbprobe_la_usb_task(void *arg)
{
    (void)arg;
    uint32_t comp_idx = 0;
    int pending_comp_idx = -1;

    while (true) {
        if (pending_comp_idx >= 0) {
            comp_idx = (uint32_t)pending_comp_idx;
            pending_comp_idx = -1;
        } else if (xQueueReceive(s_comp_synced_q, &comp_idx, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        if (!s_active || !s_usb_open) {
            hbprobe_la_free_comp_block(comp_idx);
            continue;
        }

        uint32_t usb_idx = 0;
        if (xQueueReceive(s_usb_free_q, &usb_idx, 0) != pdTRUE) {
            s_counters.usb_overflow++;
            hbprobe_la_free_comp_block(comp_idx);
            continue;
        }
        hbprobe_la_note_usb_take();

        hbprobe_la_usb_block_t *usb = &s_usb_blocks[usb_idx];
        usb->len = 0;
        usb->frames = 0;
        usb->generation = s_usb_stream_generation;
        usb->state = HBPROBE_LA_BLOCK_FILLING;

        while (s_active && s_usb_open) {
            hbprobe_la_comp_block_t *comp = &s_comp_blocks[comp_idx];
            if (comp->len == 0U || comp->len > HBPROBE_LA_USB_BLOCK_SIZE) {
                s_counters.usb_overflow++;
                hbprobe_la_free_comp_block(comp_idx);
            } else if (usb->len != 0U && usb->len + comp->len > HBPROBE_LA_USB_BLOCK_SIZE) {
                pending_comp_idx = (int)comp_idx;
                break;
            } else {
                memcpy(usb->data + usb->len, comp->data, comp->len);
                usb->len += comp->len;
                usb->frames++;
                hbprobe_la_free_comp_block(comp_idx);
            }

            if (usb->len >= HBPROBE_LA_USB_BLOCK_SIZE) {
                break;
            }
            if (usb->frames >= HBPROBE_LA_USB_AGGREGATE_MAX_FRAMES) {
                break;
            }
            if (xQueueReceive(s_comp_synced_q, &comp_idx,
                              HBPROBE_LA_USB_AGGREGATE_WAIT_TICKS) != pdTRUE) {
                break;
            }
        }

        if (usb->len == 0U) {
            hbprobe_la_free_usb_block(usb_idx);
            continue;
        }

        usb->state = HBPROBE_LA_BLOCK_SYNCING;
        esp_err_t sync_ret = esp_cache_msync(usb->data, hbprobe_la_cache_sync_len(usb->len),
                                             ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                                             ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        if (sync_ret != ESP_OK) {
            s_counters.last_error = (uint32_t)sync_ret;
            hbprobe_la_free_usb_block(usb_idx);
            continue;
        }

        usb->state = HBPROBE_LA_BLOCK_READY_SYNCED;
        // Flush an already aggregated payload even after LA_STOP. STOP disables
        // PARLIO capture, but the host still drains LA IN data immediately after.
        while (s_usb_open) {
            if (usbd_edpt_claim(0, HBPROBE_LA_EP_IN0)) {
                portENTER_CRITICAL(&s_la_state_lock);
                usb->state = HBPROBE_LA_BLOCK_USB_IN_FLIGHT;
                s_usb_inflight = true;
                s_usb_inflight_idx = (int)usb_idx;
                s_usb_inflight_generation = usb->generation;
                s_usb_aggregate_frames = usb->frames;
                s_counters.usb_submit_count++;
                if (s_counters.usb_inflight_high_watermark == 0U) {
                    s_counters.usb_inflight_high_watermark = 1U;
                }
                portEXIT_CRITICAL(&s_la_state_lock);
                bool submitted = usbd_edpt_xfer(0, HBPROBE_LA_EP_IN0, usb->data, usb->len);
                if (submitted) {
                    break;
                }
                usbd_edpt_release(0, HBPROBE_LA_EP_IN0);
                portENTER_CRITICAL(&s_la_state_lock);
                if (s_counters.usb_submit_count > 0U) {
                    s_counters.usb_submit_count--;
                }
                s_usb_inflight = false;
                s_usb_inflight_idx = -1;
                s_usb_inflight_generation = 0;
                s_usb_aggregate_frames = 0;
                portEXIT_CRITICAL(&s_la_state_lock);
            }
            vTaskDelay(pdMS_TO_TICKS(1));
        }

        if (!s_usb_inflight || s_usb_inflight_idx != (int)usb_idx) {
            if (s_usb_open) {
                s_counters.usb_overflow++;
            }
            hbprobe_la_free_usb_block(usb_idx);
            continue;
        }

        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

static esp_err_t hbprobe_la_alloc_usb_buffers_limited(uint32_t count)
{
    if (count > HBPROBE_LA_USB_BLOCK_COUNT) {
        count = HBPROBE_LA_USB_BLOCK_COUNT;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (s_usb_blocks[i].data == NULL) {
            s_usb_blocks[i].data = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                            HBPROBE_LA_USB_BLOCK_SIZE,
                                                            HBPROBE_LA_USB_DMA_CAPS);
            ESP_RETURN_ON_FALSE(s_usb_blocks[i].data, ESP_ERR_NO_MEM, TAG, "no USB aggregate memory");
            ESP_RETURN_ON_FALSE(esp_ptr_internal(s_usb_blocks[i].data) &&
                                esp_ptr_dma_capable(s_usb_blocks[i].data),
                                ESP_ERR_INVALID_STATE, TAG, "USB aggregate buffer is not internal DMA capable");
        }
    }
    return ESP_OK;
}

static esp_err_t hbprobe_la_alloc_usb_buffers(void)
{
    return hbprobe_la_alloc_usb_buffers_limited(HBPROBE_LA_USB_BLOCK_COUNT);
}

static void hbprobe_la_release_usb_buffers(void)
{
    for (uint32_t i = 0; i < HBPROBE_LA_USB_BLOCK_COUNT; i++) {
        heap_caps_free(s_usb_blocks[i].data);
        s_usb_blocks[i].data = NULL;
        s_usb_blocks[i].len = 0;
        s_usb_blocks[i].frames = 0;
        s_usb_blocks[i].generation = 0;
        s_usb_blocks[i].state = HBPROBE_LA_BLOCK_FREE;
    }
}

static void hbprobe_la_release_capture_buffers(void)
{
    for (uint32_t i = 0; i < HBPROBE_LA_RAW_BLOCK_COUNT; i++) {
        heap_caps_free(s_raw_blocks[i].data);
        s_raw_blocks[i].data = NULL;
        s_raw_blocks[i].len = 0;
    }
    for (uint32_t i = 0; i < HBPROBE_LA_COMP_BLOCK_COUNT; i++) {
        heap_caps_free(s_comp_blocks[i].data);
        s_comp_blocks[i].data = NULL;
        s_comp_blocks[i].len = 0;
        s_comp_blocks[i].state = HBPROBE_LA_BLOCK_FREE;
    }
    heap_caps_free(s_parlio_payload);
    s_parlio_payload = NULL;
    s_parlio_payload_bytes = 0;
}

static void hbprobe_la_start_failure_cleanup(void)
{
    hbprobe_la_stop_bitscrambler();
    hbprobe_la_destroy_parlio();
    hbprobe_la_release_usb_buffers();
    hbprobe_la_release_capture_buffers();
}

static esp_err_t hbprobe_la_alloc_capture_buffers(void)
{
    for (uint32_t i = 0; i < HBPROBE_LA_RAW_BLOCK_COUNT; i++) {
        if (s_raw_blocks[i].data == NULL) {
            s_raw_blocks[i].data = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                            HBPROBE_LA_RAW_BLOCK_SIZE,
                                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            ESP_RETURN_ON_FALSE(s_raw_blocks[i].data, ESP_ERR_NO_MEM, TAG, "no raw block memory");
        }
    }

    for (uint32_t i = 0; i < HBPROBE_LA_COMP_BLOCK_COUNT; i++) {
        if (s_comp_blocks[i].data == NULL) {
            s_comp_blocks[i].data = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                             HBPROBE_LA_COMP_BLOCK_SIZE,
                                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (s_comp_blocks[i].data == NULL) {
                s_comp_blocks[i].data = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                                 HBPROBE_LA_COMP_BLOCK_SIZE,
                                                                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            }
            ESP_RETURN_ON_FALSE(s_comp_blocks[i].data, ESP_ERR_NO_MEM, TAG, "no compressed block memory");
        }
    }

    ESP_RETURN_ON_ERROR(hbprobe_la_alloc_parlio_payload(HBPROBE_LA_RAW_BLOCK_SIZE),
                        TAG, "alloc PARLIO payload failed");

    return ESP_OK;
}

static esp_err_t hbprobe_la_alloc_buffers(void)
{
    ESP_RETURN_ON_ERROR(hbprobe_la_alloc_usb_buffers(), TAG,
                        "alloc LA USB buffers failed");
    return hbprobe_la_alloc_capture_buffers();
}

static void hbprobe_la_queue_usb_free_blocks_from(uint32_t start)
{
    if (start > HBPROBE_LA_USB_BLOCK_COUNT) {
        start = HBPROBE_LA_USB_BLOCK_COUNT;
    }
    for (uint32_t i = start; i < HBPROBE_LA_USB_BLOCK_COUNT; i++) {
        if (s_usb_blocks[i].data != NULL) {
            s_usb_blocks[i].len = 0;
            s_usb_blocks[i].frames = 0;
            s_usb_blocks[i].generation = 0;
            s_usb_blocks[i].state = HBPROBE_LA_BLOCK_FREE;
            (void)xQueueSend(s_usb_free_q, &i, 0);
        }
    }
}

static esp_err_t hbprobe_la_alloc_parlio_payload(size_t payload_bytes)
{
    payload_bytes = (payload_bytes + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    if (payload_bytes < HBPROBE_LA_RAW_BLOCK_SIZE) {
        payload_bytes = HBPROBE_LA_RAW_BLOCK_SIZE;
    }
    if (s_parlio_payload == NULL || s_parlio_payload_bytes < payload_bytes) {
        heap_caps_free(s_parlio_payload);
        s_parlio_payload = NULL;
        s_parlio_payload_bytes = 0;
        s_parlio_payload = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                    payload_bytes,
                                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        ESP_RETURN_ON_FALSE(s_parlio_payload, ESP_ERR_NO_MEM, TAG, "no PARLIO payload memory");
        s_parlio_payload_bytes = (uint32_t)payload_bytes;
    }
    return ESP_OK;
}

static esp_err_t hbprobe_la_alloc_debug_buffers(size_t payload_bytes)
{
    ESP_RETURN_ON_ERROR(hbprobe_la_alloc_parlio_payload(payload_bytes),
                        TAG, "alloc PARLIO payload failed");
    if (s_debug_capture == NULL) {
        s_debug_capture = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                   HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE,
                                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        ESP_RETURN_ON_FALSE(s_debug_capture, ESP_ERR_NO_MEM, TAG, "no LA debug capture memory");
    }

    return ESP_OK;
}

static esp_err_t hbprobe_la_reset_queues(void)
{
    ESP_RETURN_ON_FALSE(!s_usb_inflight, ESP_ERR_INVALID_STATE, TAG, "USB transfer still in flight");

    xQueueReset(s_raw_free_q);
    xQueueReset(s_raw_ready_q);
    xQueueReset(s_comp_free_q);
    xQueueReset(s_comp_unsynced_q);
    xQueueReset(s_comp_synced_q);
    xQueueReset(s_usb_free_q);

    portENTER_CRITICAL(&s_la_state_lock);
    s_usb_stream_generation++;
    if (s_usb_stream_generation == 0U) {
        s_usb_stream_generation = 1U;
    }
    s_usb_inflight_idx = -1;
    s_usb_inflight_generation = 0;
    s_usb_aggregate_frames = 0;
    s_raw_blocks_in_use = 0;
    s_comp_blocks_in_use = 0;
    s_usb_blocks_in_use = 0;
    portEXIT_CRITICAL(&s_la_state_lock);

    for (uint32_t i = 0; i < HBPROBE_LA_RAW_BLOCK_COUNT; i++) {
        s_raw_blocks[i].len = 0;
        (void)xQueueSend(s_raw_free_q, &i, 0);
    }

    for (uint32_t i = 0; i < HBPROBE_LA_COMP_BLOCK_COUNT; i++) {
        s_comp_blocks[i].len = 0;
        s_comp_blocks[i].state = HBPROBE_LA_BLOCK_FREE;
        (void)xQueueSend(s_comp_free_q, &i, 0);
    }

    for (uint32_t i = 0; i < HBPROBE_LA_USB_BLOCK_COUNT; i++) {
        s_usb_blocks[i].len = 0;
        s_usb_blocks[i].frames = 0;
        s_usb_blocks[i].generation = 0;
        s_usb_blocks[i].state = HBPROBE_LA_BLOCK_FREE;
        if (s_usb_blocks[i].data != NULL) {
            (void)xQueueSend(s_usb_free_q, &i, 0);
        }
    }

    return ESP_OK;
}

static esp_err_t hbprobe_la_raw_mem_set_buffer(uint32_t buffer_bytes)
{
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (buffer_bytes == 0U) {
        heap_caps_free(s_raw_mem_buffer);
        s_raw_mem_buffer = NULL;
        s_raw_mem_buffer_bytes = 0;
        s_raw_mem_write_offset = 0;
        s_raw_mem_requested_buffer_bytes = 0;
        return ESP_OK;
    }
    heap_caps_free(s_raw_mem_direct_payload);
    s_raw_mem_direct_payload = NULL;
    s_raw_mem_direct_payload_bytes = 0;
    s_raw_mem_direct_payload_caps = 0;
    s_raw_mem_last_edata_addr = 0;

    buffer_bytes = (buffer_bytes + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                   ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    if (s_raw_mem_buffer != NULL && s_raw_mem_buffer_bytes == buffer_bytes) {
        s_raw_mem_requested_buffer_bytes = buffer_bytes;
        return ESP_OK;
    }

    heap_caps_free(s_raw_mem_buffer);
    s_raw_mem_buffer = NULL;
    s_raw_mem_buffer_bytes = 0;
    s_raw_mem_write_offset = 0;

    s_raw_mem_buffer = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                               buffer_bytes,
                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(s_raw_mem_buffer != NULL, ESP_ERR_NO_MEM, TAG,
                        "no raw memory benchmark PSRAM buffer");
    s_raw_mem_buffer_bytes = buffer_bytes;
    s_raw_mem_requested_buffer_bytes = buffer_bytes;
    ESP_LOGI(TAG, "raw memory benchmark buffer: addr=%p bytes=%" PRIu32
             " caps=SPIRAM|8BIT align=%u",
             s_raw_mem_buffer, s_raw_mem_buffer_bytes, HBPROBE_LA_CACHE_LINE_SIZE);
    return ESP_OK;
}

static const uint8_t *hbprobe_la_raw_mem_read_ptr(uint32_t offset, uint32_t *length)
{
    const uint8_t *base = NULL;
    uint64_t valid_len = 0;
    uint32_t capacity = 0;

    if (s_raw_mem_direct_payload != NULL && s_raw_mem_direct_payload_bytes > 0U) {
        base = s_raw_mem_direct_payload;
        capacity = s_raw_mem_direct_payload_bytes;
        valid_len = s_counters.raw_mem_bytes_observed;
        if (valid_len == 0U || valid_len > capacity) {
            valid_len = capacity;
        }
    } else if (s_raw_mem_buffer != NULL && s_raw_mem_buffer_bytes > 0U) {
        base = s_raw_mem_buffer;
        capacity = s_raw_mem_buffer_bytes;
        valid_len = s_counters.raw_mem_bytes_captured;
        if (valid_len == 0U || valid_len > capacity) {
            valid_len = capacity;
        }
    }

    if (base == NULL || offset >= valid_len) {
        *length = 0;
        return NULL;
    }

    uint64_t available = valid_len - offset;
    if (*length > available) {
        *length = (uint32_t)available;
    }
    if (*length != 0U) {
        uint32_t sync_start = offset & ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
        uint64_t sync_end = ((uint64_t)offset + *length +
                             HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                            ~(uint64_t)(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
        if (sync_end <= capacity && sync_end > sync_start) {
            (void)esp_cache_msync((void *)(base + sync_start),
                                  (size_t)(sync_end - sync_start),
                                  ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        }
    }
    return base + offset;
}

static uint32_t hbprobe_la_raw_mem_read_copy(uint32_t offset, uint8_t *dst,
                                             uint32_t length)
{
    if (dst == NULL || length == 0U) {
        return 0U;
    }

    uint32_t seg_count = s_raw_mem_direct_segment_count;
    if (s_raw_mem_direct_payload != NULL &&
        s_raw_mem_direct_payload_bytes > 0U &&
        seg_count != 0U) {
        if (seg_count > HBPROBE_LA_RAW_MEM_DIRECT_SEGMENT_MAX) {
            seg_count = HBPROBE_LA_RAW_MEM_DIRECT_SEGMENT_MAX;
        }
        uint64_t valid_len = s_raw_mem_direct_segment_bytes;
        if (offset >= valid_len) {
            return 0U;
        }
        uint64_t available = valid_len - offset;
        if (length > available) {
            length = (uint32_t)available;
        }

        uint32_t copied = 0U;
        uint64_t logical = 0U;
        for (uint32_t i = 0; i < seg_count && copied < length; i++) {
            uint32_t seg_off = s_raw_mem_direct_segments[i].offset;
            uint32_t seg_len = s_raw_mem_direct_segments[i].len;
            if (seg_len == 0U ||
                seg_off >= s_raw_mem_direct_payload_bytes ||
                seg_len > s_raw_mem_direct_payload_bytes - seg_off) {
                continue;
            }
            uint64_t seg_begin = logical;
            uint64_t seg_end = logical + seg_len;
            if ((uint64_t)offset < seg_end &&
                (uint64_t)offset + length > seg_begin) {
                uint32_t inside = 0U;
                if ((uint64_t)offset > seg_begin) {
                    inside = (uint32_t)((uint64_t)offset - seg_begin);
                }
                uint32_t take = seg_len - inside;
                uint32_t remain = length - copied;
                if (take > remain) {
                    take = remain;
                }
                const uint8_t *src = s_raw_mem_direct_payload + seg_off + inside;
                uint32_t sync_start = ((uint32_t)(seg_off + inside)) &
                                      ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
                uint64_t sync_end = ((uint64_t)seg_off + inside + take +
                                     HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                                    ~(uint64_t)(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
                if (sync_end <= s_raw_mem_direct_payload_bytes &&
                    sync_end > sync_start) {
                    (void)esp_cache_msync(s_raw_mem_direct_payload + sync_start,
                                          (size_t)(sync_end - sync_start),
                                          ESP_CACHE_MSYNC_FLAG_DIR_M2C);
                }
                memcpy(dst + copied, src, take);
                copied += take;
            }
            logical = seg_end;
        }
        return copied;
    }

    uint32_t copy_len = length;
    const uint8_t *src = hbprobe_la_raw_mem_read_ptr(offset, &copy_len);
    if (copy_len > 0U && src != NULL) {
        memcpy(dst, src, copy_len);
        return copy_len;
    }
    return 0U;
}

static const uint8_t *hbprobe_la_prle_bench_read_ptr(uint32_t offset, uint32_t *length)
{
    if (length == NULL || s_prle_psram == NULL || s_prle_psram_bytes == 0U) {
        if (length != NULL) {
            *length = 0U;
        }
        return NULL;
    }

    uint64_t valid_len = s_prle_psram_bytes;
    if (s_prle_psram_block_count != 0U && s_prle_psram_block_bytes != 0U) {
        uint64_t block_len = (uint64_t)s_prle_psram_block_count *
                             s_prle_psram_block_bytes;
        if (block_len < valid_len) {
            valid_len = block_len;
        }
    } else if (s_prle_info.bytes_written != 0U &&
               s_prle_info.bytes_written < valid_len) {
        valid_len = s_prle_info.bytes_written;
    }

    if (offset >= valid_len) {
        *length = 0U;
        return NULL;
    }

    uint64_t available = valid_len - offset;
    if (*length > available) {
        *length = (uint32_t)available;
    }
    if (*length == 0U) {
        return NULL;
    }

    uint32_t sync_start = offset & ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    uint64_t sync_end = ((uint64_t)offset + *length +
                         HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                        ~(uint64_t)(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    if (sync_end <= valid_len && sync_end > sync_start) {
        (void)esp_cache_msync(s_prle_psram + sync_start,
                              (size_t)(sync_end - sync_start),
                              ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
    return s_prle_psram + offset;
}

static esp_err_t hbprobe_la_raw_mem_set_direct_buffer(uint32_t buffer_bytes)
{
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (buffer_bytes == 0U) {
        buffer_bytes = HBPROBE_LA_RAW_MEM_DIRECT_DEFAULT_BUFFER_BYTES;
    }
    buffer_bytes = (buffer_bytes + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                   ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    s_raw_mem_requested_direct_payload_bytes = buffer_bytes;
    return ESP_OK;
}

static esp_err_t hbprobe_la_raw_mem_alloc_direct_payload(hbprobe_la_bench_mode_t mode,
                                                        uint32_t buffer_bytes)
{
    if (buffer_bytes == 0U) {
        buffer_bytes = HBPROBE_LA_RAW_MEM_DIRECT_DEFAULT_BUFFER_BYTES;
    }
    buffer_bytes = (buffer_bytes + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                   ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);

    uint32_t caps = 0;
    if (mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_INTERNAL_DMA) {
        ESP_RETURN_ON_FALSE(hbprobe_la_raw_mem_direct_internal_bytes_valid(buffer_bytes),
                            ESP_ERR_INVALID_ARG, TAG,
                            "direct internal payload must be 32768, 65536, or 131072 bytes");
        caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    } else if (mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_PSRAM_DMA) {
        caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    } else {
        hbprobe_la_raw_mem_setup_error(ESP_ERR_INVALID_ARG, __LINE__);
        return ESP_ERR_INVALID_ARG;
    }

    s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_ALLOC_REQUESTED;
    if (mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_PSRAM_DMA) {
        s_raw_mem_psram_free_before =
            heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_raw_mem_psram_largest_before =
            heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    heap_caps_free(s_raw_mem_buffer);
    s_raw_mem_buffer = NULL;
    s_raw_mem_buffer_bytes = 0;
    s_raw_mem_write_offset = 0;

    heap_caps_free(s_raw_mem_direct_payload);
    s_raw_mem_direct_payload = NULL;
    s_raw_mem_direct_payload_bytes = 0;
    s_raw_mem_direct_payload_caps = 0;

    s_raw_mem_direct_payload = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                                       buffer_bytes, caps);
    if (mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_PSRAM_DMA) {
        s_raw_mem_psram_free_after_alloc =
            heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_raw_mem_psram_largest_after_alloc =
            heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_raw_mem_direct_payload == NULL) {
        hbprobe_la_raw_mem_setup_error(ESP_ERR_NO_MEM, __LINE__);
        ESP_LOGE(TAG, "no direct raw memory DMA payload");
        return ESP_ERR_NO_MEM;
    }
    s_raw_mem_payload_alloc_ok = 1;
    s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_ALLOC_OK;
    if (mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_INTERNAL_DMA) {
        if (!esp_ptr_internal(s_raw_mem_direct_payload) ||
            !esp_ptr_dma_capable(s_raw_mem_direct_payload)) {
            hbprobe_la_raw_mem_setup_error(ESP_ERR_INVALID_ARG, __LINE__);
            ESP_LOGE(TAG, "direct internal payload is not internal DMA memory");
            return ESP_ERR_INVALID_ARG;
        }
    } else {
        if (!esp_ptr_external_ram(s_raw_mem_direct_payload)) {
            hbprobe_la_raw_mem_setup_error(ESP_ERR_INVALID_ARG, __LINE__);
            ESP_LOGE(TAG, "direct PSRAM payload is not external RAM");
            return ESP_ERR_INVALID_ARG;
        }
    }
    s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_POINTER_OK;
    s_raw_mem_est_descriptor_max_len = 4095U;
    s_raw_mem_est_descriptor_count =
        (buffer_bytes + s_raw_mem_est_descriptor_max_len - 1U) /
        s_raw_mem_est_descriptor_max_len;

    memset(s_raw_mem_direct_payload, 0, buffer_bytes);
    s_raw_mem_direct_payload_bytes = buffer_bytes;
    s_raw_mem_direct_payload_caps = caps;
    ESP_LOGI(TAG, "raw memory direct payload: mode=%" PRIu32
             " addr=%p bytes=%" PRIu32 " caps=0x%08" PRIx32,
             (uint32_t)mode, s_raw_mem_direct_payload,
             s_raw_mem_direct_payload_bytes, s_raw_mem_direct_payload_caps);
    return ESP_OK;
}

static esp_err_t hbprobe_la_raw_mem_set_target(uint32_t target_bytes, bool auto_stop)
{
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }
    s_raw_mem_target_bytes = target_bytes;
    s_raw_mem_auto_stop = auto_stop;
    return ESP_OK;
}

static esp_err_t hbprobe_la_raw_mem_set_rx_bytes(uint32_t rx_bytes)
{
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!hbprobe_la_raw_mem_rx_bytes_valid(rx_bytes)) {
        return ESP_ERR_INVALID_ARG;
    }
    s_raw_mem_rx_bytes = rx_bytes;
    return ESP_OK;
}

static bool hbprobe_la_raw_mem_format_valid(uint32_t data_width, uint32_t layout)
{
    return (data_width == HBPROBE_LA_CHANNEL_COUNT &&
            layout == HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S) ||
           (data_width == 8U &&
            layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S);
}

static esp_err_t hbprobe_la_raw_mem_set_format(uint32_t data_width, uint32_t layout)
{
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (data_width == 0U) {
        data_width = HBPROBE_LA_RAW_MEM_DATA_WIDTH_DEFAULT;
    }
    if (layout == 0U) {
        layout = HBPROBE_LA_RAW_MEM_BITSCRAMBLER_LAYOUT_DEFAULT;
    }
    if (!hbprobe_la_raw_mem_format_valid(data_width, layout)) {
        return ESP_ERR_INVALID_ARG;
    }
    s_raw_mem_data_width = data_width;
    s_raw_mem_bitscrambler_layout = layout;
    return ESP_OK;
}

static esp_err_t hbprobe_la_raw_mem_set_clock(uint32_t mode,
                                              uint32_t gpio,
                                              uint32_t sample_edge)
{
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (mode == HBPROBE_LA_RAW_MEM_CLOCK_INTERNAL) {
        s_raw_mem_clock_mode = HBPROBE_LA_RAW_MEM_CLOCK_INTERNAL;
        s_raw_mem_rx_clk_in_gpio = HBPROBE_LA_RAW_MEM_DEFAULT_RX_CLK_IN_GPIO;
        s_raw_mem_sample_edge = PARLIO_SAMPLE_EDGE_POS;
        return ESP_OK;
    }
    if (mode != HBPROBE_LA_RAW_MEM_CLOCK_EXTERNAL ||
        gpio > GPIO_NUM_MAX ||
        (sample_edge != PARLIO_SAMPLE_EDGE_NEG &&
         sample_edge != PARLIO_SAMPLE_EDGE_POS)) {
        return ESP_ERR_INVALID_ARG;
    }
    s_raw_mem_clock_mode = HBPROBE_LA_RAW_MEM_CLOCK_EXTERNAL;
    s_raw_mem_rx_clk_in_gpio = (gpio_num_t)gpio;
    s_raw_mem_sample_edge = (parlio_sample_edge_t)sample_edge;
    return ESP_OK;
}

static esp_err_t hbprobe_la_raw_mem_set_setup_only(bool setup_only)
{
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }
    s_raw_mem_setup_only = setup_only;
    return ESP_OK;
}

static esp_err_t hbprobe_la_create_parlio(uint32_t sample_rate_hz,
                                          uint32_t max_recv_size,
                                          uint32_t eof_data_len,
                                          uint32_t data_width,
                                          bool use_external_clk,
                                          gpio_num_t clk_in_gpio,
                                          parlio_sample_edge_t sample_edge)
{
    esp_err_t ret = ESP_OK;
    if (data_width == 0U) {
        data_width = HBPROBE_LA_CHANNEL_COUNT;
    }
    ESP_RETURN_ON_FALSE(data_width <= HBPROBE_LA_CHANNEL_COUNT &&
                        data_width <= PARLIO_RX_UNIT_MAX_DATA_WIDTH,
                        ESP_ERR_INVALID_ARG, TAG, "invalid PARLIO data width");
    if (max_recv_size == 0U) {
        max_recv_size = HBPROBE_LA_RAW_BLOCK_SIZE;
    }
    max_recv_size = (max_recv_size + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                    ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    if (eof_data_len == 0U || eof_data_len > max_recv_size) {
        eof_data_len = max_recv_size;
    }
    parlio_rx_unit_config_t rx_cfg = {
        .trans_queue_depth = 4,
        .max_recv_size = max_recv_size,
        .dma_burst_size = 64,
        .data_width = data_width,
        .clk_src = use_external_clk ? PARLIO_CLK_SRC_EXTERNAL : PARLIO_CLK_SRC_DEFAULT,
        .ext_clk_freq_hz = use_external_clk ? sample_rate_hz : 0,
        .exp_clk_freq_hz = sample_rate_hz,
        .clk_in_gpio_num = use_external_clk ? clk_in_gpio : GPIO_NUM_NC,
        .clk_out_gpio_num = use_external_clk ? GPIO_NUM_NC : HBPROBE_LA_RX_CLK_OUT_GPIO,
        .valid_gpio_num = GPIO_NUM_NC,
        .flags = {
            .free_clk = use_external_clk ? 0 : 1,
            .clk_gate_en = false,
        },
    };
    for (uint32_t i = 0; i < PARLIO_RX_UNIT_MAX_DATA_WIDTH; i++) {
        rx_cfg.data_gpio_nums[i] = GPIO_NUM_NC;
    }
    for (uint32_t i = 0; i < data_width; i++) {
        rx_cfg.data_gpio_nums[i] = s_la_data_gpios[i];
    }

    ESP_GOTO_ON_ERROR(parlio_new_rx_unit(&rx_cfg, &s_rx_unit), err, TAG, "new PARLIO RX unit failed");
    if (!use_external_clk) {
        ESP_GOTO_ON_ERROR(gpio_output_enable(HBPROBE_LA_RX_CLK_OUT_GPIO), err,
                          TAG, "enable PARLIO RX clock GPIO failed");
    }

    parlio_rx_soft_delimiter_config_t delimiter_cfg = {
        .sample_edge = sample_edge,
        .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .eof_data_len = eof_data_len,
        .timeout_ticks = 0,
    };
    ESP_GOTO_ON_ERROR(parlio_new_rx_soft_delimiter(&delimiter_cfg, &s_rx_delimiter),
                      err, TAG, "new PARLIO soft delimiter failed");

    parlio_rx_event_callbacks_t callbacks = {
        .on_partial_receive = hbprobe_la_parlio_partial_cb,
    };
    ESP_GOTO_ON_ERROR(parlio_rx_unit_register_event_callbacks(s_rx_unit, &callbacks, NULL),
                      err, TAG, "register PARLIO callback failed");
    return ESP_OK;

err:
    if (s_rx_delimiter != NULL) {
        (void)parlio_del_rx_delimiter(s_rx_delimiter);
        s_rx_delimiter = NULL;
    }
    if (s_rx_unit != NULL) {
        (void)parlio_del_rx_unit(s_rx_unit);
        s_rx_unit = NULL;
    }
    return ret;
}

static void hbprobe_la_destroy_parlio(void)
{
    if (s_rx_delimiter != NULL) {
        (void)parlio_del_rx_delimiter(s_rx_delimiter);
        s_rx_delimiter = NULL;
    }
    if (s_rx_unit != NULL) {
        (void)parlio_del_rx_unit(s_rx_unit);
        s_rx_unit = NULL;
    }
}

static uint32_t hbprobe_la_prle_active_channels(void);

static void hbprobe_la_prle_map_clear(void)
{
    s_prle_resolved_map_valid = 0U;
    s_prle_resolved_map_error = 0U;
    s_prle_resolved_physical_enabled_mask = 0U;
    s_prle_resolved_physical_raw_mask = 0U;
    s_prle_resolved_valid_logical_mask = 0U;
    s_prle_resolved_padding_logical_mask = 0U;
    s_prle_resolved_active_channels = 0U;
    s_prle_resolved_pair_raw_mask = 0U;
    s_prle_runtime_bs_program_valid = 0U;
    memset(s_prle_resolved_logical_to_physical, 0xFF,
           sizeof(s_prle_resolved_logical_to_physical));
    memset(s_prle_resolved_physical_to_logical, 0xFF,
           sizeof(s_prle_resolved_physical_to_logical));
}

static bool hbprobe_la_prle_map_append(uint8_t physical,
                                       uint32_t *logical_index,
                                       uint32_t *valid_mask,
                                       uint32_t *padding_mask)
{
    if (*logical_index >= HBPROBE_LA_CHANNEL_COUNT) {
        return false;
    }
    const uint32_t lane = *logical_index;
    s_prle_resolved_logical_to_physical[lane] = physical;
    if (physical < HBPROBE_LA_CHANNEL_COUNT) {
        s_prle_resolved_physical_to_logical[physical] = (uint8_t)lane;
        *valid_mask |= 1UL << lane;
    } else {
        *padding_mask |= 1UL << lane;
    }
    *logical_index = lane + 1U;
    return true;
}

static bool hbprobe_la_prle_first_mask_channel(uint32_t mask, uint32_t *channel)
{
    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if (mask & (1UL << ch)) {
            *channel = ch;
            return true;
        }
    }
    return false;
}

static void hbprobe_la_bs_add_bits(uint8_t *program,
                                   uint32_t *byte_pos,
                                   uint8_t *cur_byte,
                                   uint32_t *bit_pos,
                                   uint32_t value,
                                   uint32_t bits)
{
    for (uint32_t i = 0; i < bits; i++) {
        *cur_byte >>= 1;
        if (value & 1U) {
            *cur_byte |= 0x80U;
        }
        value >>= 1;
        (*bit_pos)++;
        if (*bit_pos == 8U) {
            program[(*byte_pos)++] = *cur_byte;
            *cur_byte = 0U;
            *bit_pos = 0U;
        }
    }
}

static bool hbprobe_la_bs_emit_instruction(uint8_t *program,
                                           uint32_t *byte_pos,
                                           const uint8_t mux[32],
                                           uint32_t opcode,
                                           uint32_t read_width,
                                           uint32_t write_width)
{
    const uint32_t start = *byte_pos;
    uint8_t cur_byte = 0U;
    uint32_t bit_pos = 0U;
    for (uint32_t i = 0; i < 32U; i++) {
        hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos,
                               mux[i], 7U);
    }
    hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos,
                           opcode, 26U);
    hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos,
                           read_width, 2U);
    hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos,
                           write_width, 2U);
    hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 1U);
    hbprobe_la_bs_add_bits(program, byte_pos, &cur_byte, &bit_pos, 0U, 31U);
    return bit_pos == 0U && (*byte_pos - start) == 36U;
}

static esp_err_t hbprobe_la_prle_build_runtime_bitscrambler(void)
{
    uint8_t *program = s_prle_runtime_bs_program;
    memset(program, 0, HBPROBE_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES);
    program[0] = 1U;  /* version */
    program[1] = 0U;  /* hw_rev */
    program[2] = 3U;  /* header words */
    program[3] = 3U;  /* instruction count */
    program[4] = 0U;  /* LUT word count LSB */
    program[5] = 0U;
    program[6] = 2U;  /* 32-bit LUT width encoding */
    program[7] = 1U;  /* prefetch */
    program[8] = 0U;  /* trailing bits LSB */
    program[9] = 0U;
    program[10] = 0U; /* eof_on downstream */
    program[11] = 0U;

    uint32_t byte_pos = 12U;
    for (uint32_t inst = 0; inst < 2U; inst++) {
        uint8_t mux[32];
        for (uint32_t out = 0; out < 32U; out++) {
            const uint32_t global_bit = inst * 32U + out;
            /*
             * The PARLIO/BitScrambler direct payload arrives at the PRLE block
             * encoder rotated by one pair byte. Pre-rotate the generated
             * program so the stored raw group layout remains logical pair0,
             * pair1, ... and the encoder/host only need the returned
             * logical-to-physical channel map.
             */
            const uint32_t output_pair = global_bit / 8U;
            const uint32_t pair_bit = global_bit & 7U;
            const uint32_t logical_pair =
                (output_pair + ((HBPROBE_LA_CHANNEL_COUNT / 2U) - 1U)) &
                ((HBPROBE_LA_CHANNEL_COUNT / 2U) - 1U);
            const uint32_t logical_ch =
                logical_pair * 2U + (pair_bit >> 2U);
            const uint32_t phase = pair_bit & 3U;
            uint8_t physical = s_prle_resolved_logical_to_physical[logical_ch];
            if (physical >= HBPROBE_LA_CHANNEL_COUNT) {
                /*
                 * Do not use the constant-low pseudo input in write
                 * instructions. Empirically it is safe for the final no-write
                 * jump instruction, but it can corrupt output lane alignment
                 * when used for inactive/padding channels in the two write
                 * instructions. Map ignored lanes to real physical lanes; the
                 * returned channel map still tells the host which logical lanes
                 * are valid.
                 */
                physical = (uint8_t)logical_ch;
            }
            mux[out] = (uint8_t)(phase * HBPROBE_LA_CHANNEL_COUNT + physical);
        }
        if (!hbprobe_la_bs_emit_instruction(program, &byte_pos, mux,
                                            HBPROBE_LA_PRLE_BS_OPCODE_NOP,
                                            inst == 0U ?
                                            HBPROBE_LA_PRLE_BS_READ_NONE :
                                            HBPROBE_LA_PRLE_BS_READ_32,
                                            HBPROBE_LA_PRLE_BS_WRITE_32)) {
            return ESP_ERR_INVALID_SIZE;
        }
    }

    uint8_t mux_low[32];
    memset(mux_low, HBPROBE_LA_PRLE_BS_IN_LOW, sizeof(mux_low));
    if (!hbprobe_la_bs_emit_instruction(program, &byte_pos, mux_low,
                                        HBPROBE_LA_PRLE_BS_OPCODE_JMP_LOOP,
                                        HBPROBE_LA_PRLE_BS_READ_32,
                                        HBPROBE_LA_PRLE_BS_WRITE_NONE)) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (byte_pos != HBPROBE_LA_PRLE_BS_RUNTIME_PROGRAM_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }
    s_prle_runtime_bs_program_valid = 1U;
    return ESP_OK;
}

static esp_err_t hbprobe_la_prle_resolve_channel_map(void)
{
    hbprobe_la_prle_map_clear();
    s_prle_resolved_map_version++;

    if (!s_prle_requested_physical_config_valid ||
        (s_prle_requested_physical_enabled_mask & HBPROBE_LA_DEFAULT_CHANNEL_MASK) == 0U) {
        uint32_t active = hbprobe_la_prle_active_channels();
        if (active < HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS ||
            active > HBPROBE_LA_PRLE_BENCH_MAX_ACTIVE_CHANNELS) {
            s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
        uint32_t valid = 0U;
        uint32_t padding = 0U;
        uint32_t logical = 0U;
        for (uint32_t ch = 0; ch < active; ch++) {
            if (!hbprobe_la_prle_map_append((uint8_t)ch, &logical,
                                            &valid, &padding)) {
                s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
                return ESP_ERR_INVALID_ARG;
            }
        }
        s_prle_resolved_physical_enabled_mask =
            active >= HBPROBE_LA_CHANNEL_COUNT ?
            HBPROBE_LA_DEFAULT_CHANNEL_MASK : ((1UL << active) - 1UL);
        s_prle_resolved_physical_raw_mask = 0U;
        s_prle_resolved_valid_logical_mask = valid;
        s_prle_resolved_padding_logical_mask = padding;
        s_prle_resolved_active_channels = active;
        uint32_t active_pairs = (active + 1U) / 2U;
        uint32_t all_pairs = active_pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
            ((1UL << (HBPROBE_LA_CHANNEL_COUNT / 2U)) - 1UL) :
            ((1UL << active_pairs) - 1UL);
        s_prle_resolved_pair_raw_mask = s_prle_requested_pair_raw_mask & all_pairs;
        esp_err_t ret = hbprobe_la_prle_build_runtime_bitscrambler();
        if (ret != ESP_OK) {
            s_prle_resolved_map_error = (uint32_t)ret;
            return ret;
        }
        s_prle_resolved_map_valid = 1U;
        return ESP_OK;
    }

    const uint32_t enabled =
        s_prle_requested_physical_enabled_mask & HBPROBE_LA_DEFAULT_CHANNEL_MASK;
    uint32_t raw = s_prle_requested_physical_raw_mask & enabled;
    uint32_t mix = enabled & ~raw;
    const uint32_t real_count = __builtin_popcount(enabled);
    if (real_count > HBPROBE_LA_CHANNEL_COUNT) {
        s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t valid = 0U;
    uint32_t padding = 0U;
    uint32_t logical = 0U;
    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if (raw & (1UL << ch)) {
            if (!hbprobe_la_prle_map_append((uint8_t)ch, &logical,
                                            &valid, &padding)) {
                s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
                return ESP_ERR_INVALID_ARG;
            }
        }
    }
    if (logical & 1U) {
        uint32_t stolen_mix_ch = 0U;
        if (real_count >= HBPROBE_LA_CHANNEL_COUNT &&
            hbprobe_la_prle_first_mask_channel(mix, &stolen_mix_ch)) {
            mix &= ~(1UL << stolen_mix_ch);
            if (!hbprobe_la_prle_map_append((uint8_t)stolen_mix_ch, &logical,
                                            &valid, &padding)) {
                s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
                return ESP_ERR_INVALID_ARG;
            }
            raw |= 1UL << stolen_mix_ch;
        } else if (!hbprobe_la_prle_map_append(0xFFU, &logical,
                                               &valid, &padding)) {
            s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }
    const uint32_t raw_pairs = logical / 2U;

    for (uint32_t ch = 0; ch < HBPROBE_LA_CHANNEL_COUNT; ch++) {
        if (mix & (1UL << ch)) {
            if (!hbprobe_la_prle_map_append((uint8_t)ch, &logical,
                                            &valid, &padding)) {
                s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
                return ESP_ERR_INVALID_ARG;
            }
        }
    }
    while (logical < HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS ||
           (logical & 1U)) {
        if (!hbprobe_la_prle_map_append(0xFFU, &logical, &valid, &padding)) {
            s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (logical > HBPROBE_LA_CHANNEL_COUNT) {
        s_prle_resolved_map_error = ESP_ERR_INVALID_ARG;
        return ESP_ERR_INVALID_ARG;
    }

    s_prle_resolved_physical_enabled_mask = enabled;
    s_prle_resolved_physical_raw_mask = raw & enabled;
    s_prle_resolved_valid_logical_mask = valid;
    s_prle_resolved_padding_logical_mask = padding;
    s_prle_resolved_active_channels = logical;
    s_prle_resolved_pair_raw_mask =
        raw_pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
        ((1UL << (HBPROBE_LA_CHANNEL_COUNT / 2U)) - 1UL) :
        ((1UL << raw_pairs) - 1UL);
    s_prle_requested_pair_raw_mask = s_prle_resolved_pair_raw_mask;
    s_prle_requested_active_channels = logical;

    esp_err_t ret = hbprobe_la_prle_build_runtime_bitscrambler();
    if (ret != ESP_OK) {
        s_prle_resolved_map_error = (uint32_t)ret;
        return ret;
    }
    s_prle_resolved_map_valid = 1U;
    return ESP_OK;
}

static void hbprobe_la_prle_get_channel_map(hbprobe_la_prle_channel_map_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = HBPROBE_LA_PRLE_CHANNEL_MAP_MAGIC;
    out->version = HBPROBE_LA_VERSION;
    out->size = sizeof(*out);
    out->map_version = s_prle_resolved_map_version;
    out->flags = s_prle_requested_physical_config_valid ? 1U : 0U;
    out->error = s_prle_resolved_map_error;
    out->requested_enabled_mask = s_prle_requested_physical_enabled_mask;
    out->requested_raw_mask = s_prle_requested_physical_raw_mask;
    out->resolved_enabled_mask = s_prle_resolved_physical_enabled_mask;
    out->resolved_raw_mask = s_prle_resolved_physical_raw_mask;
    out->valid_logical_mask = s_prle_resolved_valid_logical_mask;
    out->padding_logical_mask = s_prle_resolved_padding_logical_mask;
    out->active_channels = s_prle_resolved_active_channels;
    out->raw_pair_mask = s_prle_resolved_pair_raw_mask;
    memcpy(out->logical_to_physical, s_prle_resolved_logical_to_physical,
           sizeof(out->logical_to_physical));
    memcpy(out->physical_to_logical, s_prle_resolved_physical_to_logical,
           sizeof(out->physical_to_logical));
}

static esp_err_t hbprobe_la_start_bitscrambler(uint32_t layout)
{
    if (s_rx_bitscrambler != NULL) {
        return ESP_OK;
    }
    const void *program = s_la_rx_chmajor_4s_16ch_program;
    if (layout == HBPROBE_LA_RLE_BENCH_LAYOUT_8CH_8S) {
        program = s_la_rx_chmajor_8s_8ch_program;
    } else if (layout != HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S) {
        return ESP_ERR_INVALID_ARG;
    } else if (s_bench_mode == HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM &&
               s_prle_runtime_bs_program_valid) {
        program = s_prle_runtime_bs_program;
    }

    bitscrambler_config_t bs_cfg = {
        .dir = BITSCRAMBLER_DIR_RX,
        .attach_to = SOC_BITSCRAMBLER_ATTACH_PARL_IO,
    };
    esp_err_t ret = bitscrambler_new(&bs_cfg, &s_rx_bitscrambler);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "create RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_enable(s_rx_bitscrambler),
                      err, TAG, "enable RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_load_program(s_rx_bitscrambler, program),
                      err, TAG, "load RX BitScrambler program failed");
    ESP_GOTO_ON_ERROR(bitscrambler_reset(s_rx_bitscrambler),
                      err, TAG, "reset RX BitScrambler failed");
    ESP_GOTO_ON_ERROR(bitscrambler_start(s_rx_bitscrambler),
                      err, TAG, "start RX BitScrambler failed");
    return ESP_OK;

err:
    hbprobe_la_stop_bitscrambler();
    return ret;
}

static void hbprobe_la_stop_bitscrambler(void)
{
    if (s_rx_bitscrambler == NULL) {
        return;
    }

    (void)bitscrambler_reset(s_rx_bitscrambler);
    (void)bitscrambler_disable(s_rx_bitscrambler);
    bitscrambler_free(s_rx_bitscrambler);
    s_rx_bitscrambler = NULL;
}

static esp_err_t hbprobe_la_session_start_prepare(bool stop_pattern_sources,
                                                  bool release_stream_buffers,
                                                  bool release_raw_mem_buffers,
                                                  bool reset_raw_mem_setup)
{
    if (s_debug_capture_active) {
        ESP_RETURN_ON_ERROR(hbprobe_la_debug_capture_clear(), TAG,
                            "clear LA debug capture failed");
    }

    hbprobe_la_gpio_trigger_disarm(true);
    hbprobe_la_ep_in_bench_stop();
    hbprobe_la_ep_in_bench_recover_stale_inflight();
    ESP_RETURN_ON_ERROR(hbprobe_la_prle_usb_stream_stop_and_recover(100U),
                        TAG, "recover PRLE USB stream failed");
    if (stop_pattern_sources) {
        (void)hbprobe_la_pattern_stop();
        hbprobe_la_hw_pattern_stop();
    }
    if (s_active || s_rx_unit != NULL) {
        ESP_RETURN_ON_ERROR(hbprobe_la_stop(), TAG,
                            "stop previous LA session failed");
    }
    hbprobe_la_word_rle_destroy_prod_workers();
    hbprobe_la_prle_bench_release_buffers();
    ESP_RETURN_ON_ERROR(hbprobe_la_wait_usb_idle(pdMS_TO_TICKS(100)),
                        TAG, "wait LA USB idle failed");
    if (release_stream_buffers) {
        hbprobe_la_release_usb_buffers();
        hbprobe_la_release_capture_buffers();
    }
    if (release_raw_mem_buffers) {
        hbprobe_la_raw_mem_release_capture_buffers();
    }
    if (reset_raw_mem_setup) {
        hbprobe_la_raw_mem_setup_reset();
    }
    return ESP_OK;
}

static esp_err_t hbprobe_la_session_soft_reset(void)
{
    ESP_RETURN_ON_ERROR(hbprobe_la_session_start_prepare(true, true, true, true),
                        TAG, "LA session soft reset prepare failed");
    memset(&s_counters, 0, sizeof(s_counters));
    hbprobe_la_init_counter_mins();
    hbprobe_la_start_trace_reset();
    s_capture_start_us = esp_timer_get_time();
    s_comp_policy = HBPROBE_LA_COMP_AUTO;
    s_prle_requested_force_rle_validation = 0U;
    s_prle_requested_force_group_raw_validation = 0U;
    s_prle_requested_pair_raw_mask = 0U;
    s_prle_requested_physical_config_valid = 0U;
    s_prle_requested_physical_enabled_mask = 0U;
    s_prle_requested_physical_raw_mask = 0U;
    hbprobe_la_prle_map_clear();
    s_raw_mem_clock_mode = HBPROBE_LA_RAW_MEM_CLOCK_INTERNAL;
    s_raw_mem_rx_clk_in_gpio = HBPROBE_LA_RAW_MEM_DEFAULT_RX_CLK_IN_GPIO;
    s_raw_mem_sample_edge = PARLIO_SAMPLE_EDGE_POS;
    return ESP_OK;
}

static esp_err_t hbprobe_la_start(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
    }

    hbprobe_la_start_trace_reset();
    s_la_start_stage = HBPROBE_LA_START_STAGE_WAIT_USB_IDLE;
    esp_err_t ret = hbprobe_la_session_start_prepare(false, true, true, true);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "LA session prepare failed: 0x%08" PRIx32, (uint32_t)ret);
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }
    memset(&s_counters, 0, sizeof(s_counters));
    hbprobe_la_init_counter_mins();
    s_sequence = 0;
    s_sample_rate_hz = sample_rate_hz;
    s_channel_mask = HBPROBE_LA_DEFAULT_CHANNEL_MASK;
    s_bench_mode = HBPROBE_LA_BENCH_OFF;
    s_counters.bench_mode = HBPROBE_LA_BENCH_OFF;
    s_capture_start_us = 0;

    s_la_start_stage = HBPROBE_LA_START_STAGE_CREATE_PARLIO;
    ret = hbprobe_la_create_parlio(sample_rate_hz, HBPROBE_LA_RAW_BLOCK_SIZE,
                                   HBPROBE_LA_RAW_BLOCK_SIZE,
                                   HBPROBE_LA_CHANNEL_COUNT,
                                   false, GPIO_NUM_NC,
                                   PARLIO_SAMPLE_EDGE_POS);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "create PARLIO failed: 0x%08" PRIx32, (uint32_t)ret);
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }
    s_la_start_stage = HBPROBE_LA_START_STAGE_START_BITSCRAMBLER;
    esp_err_t bs_ret = hbprobe_la_start_bitscrambler(HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S);
    if (bs_ret != ESP_OK) {
        hbprobe_la_start_failure_cleanup();
        return hbprobe_la_start_trace_fail(bs_ret, __LINE__);
    }
    s_la_start_stage = HBPROBE_LA_START_STAGE_PREALLOC_USB;
    ret = hbprobe_la_alloc_usb_buffers_limited(HBPROBE_LA_USB_START_PREALLOC_COUNT);
    if (ret != ESP_OK) {
        hbprobe_la_start_failure_cleanup();
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }
    s_la_start_stage = HBPROBE_LA_START_STAGE_ALLOC_CAPTURE;
    ret = hbprobe_la_alloc_capture_buffers();
    if (ret != ESP_OK) {
        hbprobe_la_start_failure_cleanup();
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }
    s_la_start_stage = HBPROBE_LA_START_STAGE_RESET_QUEUES;
    ret = hbprobe_la_reset_queues();
    if (ret != ESP_OK) {
        hbprobe_la_start_failure_cleanup();
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }

    s_la_start_stage = HBPROBE_LA_START_STAGE_ENABLE_RX;
    ret = parlio_rx_unit_enable(s_rx_unit, true);
    if (ret != ESP_OK) {
        hbprobe_la_start_failure_cleanup();
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }
    s_la_start_stage = HBPROBE_LA_START_STAGE_START_DELIMITER;
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    if (ret != ESP_OK) {
        (void)parlio_rx_unit_disable(s_rx_unit);
        hbprobe_la_start_failure_cleanup();
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = true,
    };

    if (s_comp_policy == HBPROBE_LA_COMP_RLE) {
        (void)hbprobe_la_word_rle_ensure_prod_workers();
    }

    s_la_start_stage = HBPROBE_LA_START_STAGE_RECEIVE;
    ret = parlio_rx_unit_receive(s_rx_unit, s_parlio_payload,
                                 HBPROBE_LA_RAW_BLOCK_SIZE, &recv_cfg);
    if (ret != ESP_OK) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
        (void)parlio_rx_unit_disable(s_rx_unit);
        hbprobe_la_start_failure_cleanup();
        return hbprobe_la_start_trace_fail(ret, __LINE__);
    }

    s_la_start_stage = HBPROBE_LA_START_STAGE_ALLOC_REMAINING_USB;
    ret = hbprobe_la_alloc_usb_buffers();
    if (ret == ESP_OK) {
        hbprobe_la_queue_usb_free_blocks_from(HBPROBE_LA_USB_START_PREALLOC_COUNT);
    } else {
        ESP_LOGW(TAG, "LA stream continuing with %u USB aggregate buffers",
                 (unsigned)HBPROBE_LA_USB_START_PREALLOC_COUNT);
    }
    ESP_LOGI(TAG, "LA USB aggregate buffers: count=%u size=%u caps=INTERNAL|DMA|8BIT",
             HBPROBE_LA_USB_BLOCK_COUNT, HBPROBE_LA_USB_BLOCK_SIZE);
    for (uint32_t i = 0; i < HBPROBE_LA_USB_BLOCK_COUNT; i++) {
        ESP_LOGI(TAG, "LA USB aggregate buffer[%u]=%p", i, s_usb_blocks[i].data);
    }
    hbprobe_la_force_rx_clk_output();
    s_capture_start_us = esp_timer_get_time();
    s_active = true;
    s_la_start_stage = HBPROBE_LA_START_STAGE_STARTED;
    s_la_start_result = ESP_OK;

    ESP_LOGI(TAG, "LA stream started: %" PRIu32 " Hz, mask=0x%08" PRIx32,
             s_sample_rate_hz, s_channel_mask);
    return ESP_OK;
}

static uint32_t hbprobe_la_prle_active_channels(void)
{
    if (s_prle_resolved_map_valid &&
        s_prle_resolved_active_channels >= HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS &&
        s_prle_resolved_active_channels <= HBPROBE_LA_PRLE_BENCH_MAX_ACTIVE_CHANNELS) {
        return s_prle_resolved_active_channels;
    }
    if (s_prle_requested_active_channels == 0U) {
        return HBPROBE_LA_PRLE_BENCH_MAX_ACTIVE_CHANNELS;
    }
    return s_prle_requested_active_channels;
}

static uint32_t hbprobe_la_prle_psram_bytes(void)
{
    if (s_prle_requested_psram_bytes == 0U) {
        return HBPROBE_LA_PRLE_BENCH_DEFAULT_PSRAM_BYTES;
    }
    return s_prle_requested_psram_bytes;
}

static void hbprobe_la_prle_bench_reset_info(uint32_t sample_rate_hz)
{
    const bool direct_mode = hbprobe_la_prle_direct_mode();
    hbprobe_la_prle_usb_stream_reset_state();
    hbprobe_la_prle_hot_reset();
    memset(&s_prle_info, 0, sizeof(s_prle_info));
    s_prle_info.magic = HBPROBE_LA_PRLE_BENCH_MAGIC;
    s_prle_info.version = HBPROBE_LA_VERSION;
    s_prle_info.sample_rate_hz = sample_rate_hz;
    s_prle_info.active_channels = hbprobe_la_prle_active_channels();
    s_prle_info.channel_mask =
        s_prle_info.active_channels >= HBPROBE_LA_CHANNEL_COUNT ?
        HBPROBE_LA_DEFAULT_CHANNEL_MASK :
        ((1UL << s_prle_info.active_channels) - 1UL);
    s_prle_info.rx_bytes = direct_mode ?
        HBPROBE_LA_PRLE_ZC_BLOCK_BYTES : HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES;
    s_prle_info.raw_block_bytes = direct_mode ?
        HBPROBE_LA_PRLE_ZC_BLOCK_BYTES : HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES;
    s_prle_info.raw_block_count = direct_mode ?
        (s_prle_direct_block_count ? s_prle_direct_block_count : 1U) :
        HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT;
    s_prle_info.psram_buffer_bytes = hbprobe_la_prle_psram_bytes();
    s_prle_info.target_bytes = s_prle_requested_target_bytes;
    s_prle_info.direct_mode = s_prle_requested_mode;
    s_prle_info.direct_payload_bytes = s_prle_direct_payload_bytes;
    s_prle_info.direct_block_bytes = s_prle_direct_block_bytes;
    s_prle_info.direct_block_count = s_prle_direct_block_count;
    const uint32_t active_pairs =
        s_prle_info.active_channels >= HBPROBE_LA_CHANNEL_COUNT ?
        (HBPROBE_LA_CHANNEL_COUNT / 2U) :
        ((s_prle_info.active_channels + 1U) / 2U);
    hbprobe_la_prle_note_raw_policy(active_pairs, 0U);
    s_prle_info.partial_min_bytes = UINT32_MAX;
    s_prle_info.min_frame_bytes = UINT32_MAX;
}

static esp_err_t hbprobe_la_prle_bench_config(uint32_t selector, uint32_t value)
{
    if (s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (selector) {
    case 1:
        if (value < HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS ||
            value > HBPROBE_LA_PRLE_BENCH_MAX_ACTIVE_CHANNELS) {
            return ESP_ERR_INVALID_ARG;
        }
        s_prle_requested_active_channels = value;
        return ESP_OK;
    case 2:
        value = (value + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
        if (value < HBPROBE_LA_PRLE_BENCH_FRAME_BYTES) {
            return ESP_ERR_INVALID_ARG;
        }
        s_prle_requested_psram_bytes = value;
        return ESP_OK;
    case 3:
        s_prle_requested_target_bytes = value & ~(uint32_t)127U;
        return ESP_OK;
    case 4:
        if (value != HBPROBE_LA_PRLE_MODE_COPY_PARTIAL &&
            value != HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_PAIR &&
            value != HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK) {
            return ESP_ERR_INVALID_ARG;
        }
        s_prle_requested_mode = value;
        return ESP_OK;
    case 5:
        if (value == 0U) {
            value = HBPROBE_LA_PRLE_ZC_DEFAULT_PAYLOAD_BYTES;
        }
        value = (value + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
        if (!hbprobe_la_prle_direct_payload_bytes_valid(value)) {
            return ESP_ERR_INVALID_ARG;
        }
        s_prle_requested_direct_payload_bytes = value;
        return ESP_OK;
    case 6:
        s_prle_requested_cache_counters = value ? 1U : 0U;
        return ESP_OK;
    case 7:
        s_prle_requested_force_rle_validation = value ? 1U : 0U;
        return ESP_OK;
    case 8:
        s_prle_requested_force_group_raw_validation = value ? 1U : 0U;
        return ESP_OK;
    case 9:
        s_prle_requested_physical_config_valid = 0U;
        hbprobe_la_prle_map_clear();
        s_prle_requested_pair_raw_mask =
            value & ((1UL << (HBPROBE_LA_CHANNEL_COUNT / 2U)) - 1UL);
        return ESP_OK;
    case 10:
        s_prle_requested_physical_config_valid = 1U;
        s_prle_requested_physical_enabled_mask =
            value & HBPROBE_LA_DEFAULT_CHANNEL_MASK;
        hbprobe_la_prle_map_clear();
        return ESP_OK;
    case 11:
        s_prle_requested_physical_config_valid = 1U;
        s_prle_requested_physical_raw_mask =
            value & HBPROBE_LA_DEFAULT_CHANNEL_MASK;
        hbprobe_la_prle_map_clear();
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

static esp_err_t hbprobe_la_prle_bench_alloc_buffers(void)
{
    const bool direct_mode = hbprobe_la_prle_direct_mode();
    const bool block_worker_mode = hbprobe_la_prle_block_worker_mode();

    s_prle_frame_bytes = direct_mode ?
        HBPROBE_LA_PRLE_ZC_FRAME_BYTES : HBPROBE_LA_PRLE_BENCH_FRAME_BYTES;
    s_prle_direct_payload = NULL;
    s_prle_direct_payload_bytes = 0U;
    s_prle_direct_payload_heap = false;
    s_prle_direct_block_bytes = 0U;
    s_prle_direct_block_count = 0U;
    s_prle_direct_warmup_bytes = 0ULL;
    s_prle_direct_next_block_byte = 0ULL;
    s_prle_direct_next_block_idx = 0U;
    s_prle_direct_origin_offset = 0U;
    s_prle_direct_origin_valid = false;
    s_prle_direct_completed_blocks = 0U;
    s_prle_direct_encoded_blocks = 0U;

    if (direct_mode) {
        uint32_t payload_bytes = s_prle_requested_direct_payload_bytes;
        if (payload_bytes == 0U) {
            payload_bytes = HBPROBE_LA_PRLE_ZC_DEFAULT_PAYLOAD_BYTES;
        }
        payload_bytes = (payload_bytes + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                        ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
        ESP_RETURN_ON_FALSE(hbprobe_la_prle_direct_payload_bytes_valid(payload_bytes),
                            ESP_ERR_INVALID_ARG, TAG,
                            "direct PRLE payload must be a 32256-byte multiple up to 193536 bytes");
        s_prle_direct_block_bytes = HBPROBE_LA_PRLE_ZC_BLOCK_BYTES;
        uint32_t requested_blocks = payload_bytes / s_prle_direct_block_bytes;
        if (block_worker_mode) {
            uint32_t target_blocks = requested_blocks;
            if (target_blocks > HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_TARGET_COUNT) {
                target_blocks = HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_TARGET_COUNT;
            }
            for (uint32_t blocks = target_blocks;
                 blocks >= HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_MIN_COUNT;
                 blocks--) {
                const uint32_t alloc_bytes = blocks * s_prle_direct_block_bytes;
                s_prle_direct_payload =
                    heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                             alloc_bytes,
                                             MALLOC_CAP_INTERNAL |
                                             MALLOC_CAP_DMA |
                                             MALLOC_CAP_8BIT);
                if (s_prle_direct_payload != NULL) {
                    s_prle_direct_payload_heap = true;
                    s_prle_direct_payload_bytes = alloc_bytes;
                    s_prle_direct_block_count = blocks;
                    break;
                }
                if (blocks == HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_MIN_COUNT) {
                    break;
                }
            }
            ESP_RETURN_ON_FALSE(s_prle_direct_payload != NULL,
                                ESP_ERR_NO_MEM, TAG,
                                "no internal direct PRLE raw ring memory");
        } else {
            s_prle_direct_payload = s_prle_static_direct_payload;
            s_prle_direct_payload_bytes = payload_bytes;
            s_prle_direct_block_count = requested_blocks;
        }
        ESP_RETURN_ON_FALSE(s_prle_direct_block_count != 0U,
                            ESP_ERR_INVALID_ARG, TAG,
                            "invalid direct PRLE block count");
        s_prle_direct_warmup_bytes =
            (uint64_t)s_prle_direct_payload_bytes *
            HBPROBE_LA_PRLE_DIRECT_WARMUP_RINGS;
        s_prle_direct_next_block_byte = 0ULL;
        s_prle_direct_next_block_idx = 0U;
        s_prle_direct_origin_offset = 0U;
        s_prle_direct_origin_valid = false;
        memset(s_prle_direct_payload, 0, s_prle_direct_payload_bytes);
        s_prle_frame = s_prle_static_frame;
        memset(s_prle_frame, 0, s_prle_frame_bytes);
        s_prle_dma2d_tx_desc =
            heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                     HBPROBE_LA_CACHE_LINE_SIZE,
                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                     MALLOC_CAP_8BIT);
        s_prle_dma2d_rx_desc =
            heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                     HBPROBE_LA_CACHE_LINE_SIZE,
                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                     MALLOC_CAP_8BIT);
        ESP_RETURN_ON_FALSE(s_prle_dma2d_tx_desc != NULL &&
                            s_prle_dma2d_rx_desc != NULL,
                            ESP_ERR_NO_MEM, TAG,
                            "no PRLE DMA2D descriptor memory");
        s_prle_dma2d_transaction =
            heap_caps_calloc(1,
                             sizeof(*s_prle_dma2d_transaction) +
                             SIZEOF_DMA2D_TRANS_T,
                             MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        s_prle_dma2d_done_sem = xSemaphoreCreateBinary();
        ESP_RETURN_ON_FALSE(s_prle_dma2d_transaction != NULL &&
                            s_prle_dma2d_done_sem != NULL,
                            ESP_ERR_NO_MEM, TAG,
                            "no PRLE DMA2D transaction memory");
        if (block_worker_mode && HBPROBE_LA_PRLE_ENCODER_OWNED_DMA2D) {
            for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_COORDINATOR_COUNT; i++) {
                for (uint32_t slot = 0; slot < HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT; slot++) {
                    s_prle_worker_dma2d_tx_desc[i][slot] =
                        heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                 HBPROBE_LA_CACHE_LINE_SIZE,
                                                 MALLOC_CAP_INTERNAL |
                                                 MALLOC_CAP_DMA |
                                                 MALLOC_CAP_8BIT);
                    s_prle_worker_dma2d_rx_desc[i][slot] =
                        heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                 HBPROBE_LA_CACHE_LINE_SIZE,
                                                 MALLOC_CAP_INTERNAL |
                                                 MALLOC_CAP_DMA |
                                                 MALLOC_CAP_8BIT);
                    s_prle_worker_dma2d_transaction[i][slot] =
                        heap_caps_calloc(1,
                                         sizeof(*s_prle_worker_dma2d_transaction[i][slot]) +
                                         SIZEOF_DMA2D_TRANS_T,
                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
                    s_prle_worker_dma2d_done_sem[i][slot] = xSemaphoreCreateBinary();
                    ESP_RETURN_ON_FALSE(s_prle_worker_dma2d_tx_desc[i][slot] != NULL &&
                                        s_prle_worker_dma2d_rx_desc[i][slot] != NULL &&
                                        s_prle_worker_dma2d_transaction[i][slot] != NULL &&
                                        s_prle_worker_dma2d_done_sem[i][slot] != NULL,
                                        ESP_ERR_NO_MEM, TAG,
                                        "no PRLE worker DMA2D slot memory");
                    s_prle_worker_dma2d_stage_idx[i][slot] = UINT32_MAX;
                    s_prle_worker_dma2d_inflight[i][slot] = false;
                    s_prle_worker_dma2d_start_us[i][slot] = 0;
                    s_prle_worker_dma2d_len[i][slot] = 0U;
                }
            }
        }
        dma2d_pool_config_t pool_config = {
            .pool_id = 0,
            .intr_priority = 0,
        };
        ESP_RETURN_ON_ERROR(dma2d_acquire_pool(&pool_config, &s_prle_dma2d_pool),
                            TAG, "acquire PRLE DMA2D pool failed");
    } else {
        ESP_RETURN_ON_ERROR(hbprobe_la_alloc_parlio_payload(HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES),
                            TAG, "alloc PARLIO payload failed");
    }

    if (!direct_mode) {
        for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT; i++) {
            if (s_prle_raw_blocks[i].data == NULL) {
                s_prle_raw_blocks[i].data =
                    heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                             HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES,
                                             MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA |
                                             MALLOC_CAP_8BIT);
                ESP_RETURN_ON_FALSE(s_prle_raw_blocks[i].data != NULL, ESP_ERR_NO_MEM,
                                    TAG, "no PRLE internal raw block memory");
            }
            s_prle_raw_blocks[i].len = 0;
        }
    }

    if (!direct_mode && s_prle_frame == NULL) {
        s_prle_frame = heap_caps_aligned_calloc(HBPROBE_LA_CACHE_LINE_SIZE, 1,
                                                HBPROBE_LA_PRLE_BENCH_FRAME_BYTES,
                                                MALLOC_CAP_INTERNAL |
                                                MALLOC_CAP_8BIT);
        ESP_RETURN_ON_FALSE(s_prle_frame != NULL, ESP_ERR_NO_MEM,
                            TAG, "no PRLE frame scratch memory");
        s_prle_frame_bytes = HBPROBE_LA_PRLE_BENCH_FRAME_BYTES;
    }

    uint32_t psram_bytes = hbprobe_la_prle_psram_bytes();
    psram_bytes = (psram_bytes + HBPROBE_LA_CACHE_LINE_SIZE - 1U) &
                  ~(HBPROBE_LA_CACHE_LINE_SIZE - 1U);
    if (s_prle_psram == NULL || s_prle_psram_bytes != psram_bytes) {
        heap_caps_free(s_prle_psram);
        s_prle_psram = NULL;
        s_prle_psram_bytes = 0;
        s_prle_psram = heap_caps_aligned_alloc(HBPROBE_LA_CACHE_LINE_SIZE,
                                               psram_bytes,
                                               MALLOC_CAP_SPIRAM |
                                               MALLOC_CAP_8BIT);
        ESP_RETURN_ON_FALSE(s_prle_psram != NULL, ESP_ERR_NO_MEM,
                            TAG, "no PRLE PSRAM ring memory");
        s_prle_psram_bytes = psram_bytes;
    }
    return ESP_OK;
}

static void hbprobe_la_prle_bench_release_buffers_ex(bool keep_capture)
{
    hbprobe_la_start_trigger_end();
    hbprobe_la_marker_release();
    bool free_capture = !keep_capture;
    if (free_capture) {
        (void)hbprobe_la_prle_usb_stream_stop_and_recover(100U);
    }
    hbprobe_la_prle_stop_block_workers(1000U);
    hbprobe_la_prle_destroy_pair_workers();
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT; i++) {
        heap_caps_free(s_prle_raw_blocks[i].data);
        s_prle_raw_blocks[i].data = NULL;
        s_prle_raw_blocks[i].len = 0;
    }
    if (s_prle_frame != s_prle_static_frame) {
        heap_caps_free(s_prle_frame);
    }
    s_prle_frame = NULL;
    s_prle_frame_bytes = 0U;
    if (s_prle_direct_payload_heap) {
        heap_caps_free(s_prle_direct_payload);
    }
    s_prle_direct_payload = NULL;
    s_prle_direct_payload_bytes = 0U;
    s_prle_direct_payload_heap = false;
    s_prle_direct_block_bytes = 0U;
    s_prle_direct_block_count = 0U;
    s_prle_direct_warmup_bytes = 0ULL;
    s_prle_direct_next_block_byte = 0ULL;
    s_prle_direct_next_block_idx = 0U;
    s_prle_direct_origin_offset = 0U;
    s_prle_direct_origin_valid = false;
    s_prle_direct_completed_blocks = 0U;
    s_prle_direct_encoded_blocks = 0U;
    s_prle_block_worker_stop = false;
    hbprobe_la_prle_stop_psram_writer(1000U);
    if (s_prle_dma2d_pool != NULL) {
        (void)dma2d_release_pool(s_prle_dma2d_pool);
        s_prle_dma2d_pool = NULL;
    }
    heap_caps_free(s_prle_dma2d_tx_desc);
    heap_caps_free(s_prle_dma2d_rx_desc);
    s_prle_dma2d_tx_desc = NULL;
    s_prle_dma2d_rx_desc = NULL;
    heap_caps_free(s_prle_dma2d_transaction);
    s_prle_dma2d_transaction = NULL;
    if (s_prle_dma2d_done_sem != NULL) {
        vSemaphoreDelete(s_prle_dma2d_done_sem);
        s_prle_dma2d_done_sem = NULL;
    }
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
        for (uint32_t slot = 0; slot < HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT; slot++) {
            heap_caps_free(s_prle_worker_dma2d_tx_desc[i][slot]);
            heap_caps_free(s_prle_worker_dma2d_rx_desc[i][slot]);
            heap_caps_free(s_prle_worker_dma2d_transaction[i][slot]);
            s_prle_worker_dma2d_tx_desc[i][slot] = NULL;
            s_prle_worker_dma2d_rx_desc[i][slot] = NULL;
            s_prle_worker_dma2d_transaction[i][slot] = NULL;
            if (s_prle_worker_dma2d_done_sem[i][slot] != NULL) {
                vSemaphoreDelete(s_prle_worker_dma2d_done_sem[i][slot]);
                s_prle_worker_dma2d_done_sem[i][slot] = NULL;
            }
            s_prle_worker_dma2d_wait_ctx[i][slot].done_sem = NULL;
            s_prle_worker_dma2d_wait_ctx[i][slot].marker_on_done = false;
            s_prle_worker_dma2d_inflight[i][slot] = false;
            s_prle_worker_dma2d_stage_idx[i][slot] = UINT32_MAX;
            s_prle_worker_dma2d_start_us[i][slot] = 0;
            s_prle_worker_dma2d_len[i][slot] = 0U;
        }
    }
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
        heap_caps_free(s_prle_block_worker_scratch[i]);
        s_prle_block_worker_scratch[i] = NULL;
    }
    s_prle_block_worker_scratch_bytes = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT; i++) {
        if (!hbprobe_la_prle_output_stage_ptr_is_static(s_prle_output_stages[i].data)) {
            heap_caps_free(s_prle_output_stages[i].data);
        }
        memset(&s_prle_output_stages[i], 0, sizeof(s_prle_output_stages[i]));
        s_prle_output_stages[i].block_idx = UINT32_MAX;
    }
    s_prle_psram_block_staging = NULL;
    s_prle_psram_block_staging_index = UINT32_MAX;
    s_prle_psram_block_staging_count = 0U;
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT; i++) {
        s_prle_psram_block_output_stage_indices[i] = UINT32_MAX;
    }
    s_prle_output_stage_bytes = 0U;
    if (s_prle_output_stage_free_q != NULL) {
        vQueueDelete(s_prle_output_stage_free_q);
        s_prle_output_stage_free_q = NULL;
    }
    if (s_prle_output_stage_ready_q != NULL) {
        vQueueDelete(s_prle_output_stage_ready_q);
        s_prle_output_stage_ready_q = NULL;
    }
    if (free_capture) {
        heap_caps_free(s_prle_psram);
        s_prle_psram = NULL;
        s_prle_psram_bytes = 0;
        heap_caps_free(s_prle_psram_block_state);
        s_prle_psram_block_state = NULL;
        heap_caps_free(s_prle_psram_block_header);
        s_prle_psram_block_header = NULL;
        s_prle_psram_block_bytes = 0U;
        s_prle_psram_block_payload_bytes = 0U;
        s_prle_psram_block_count = 0U;
        s_prle_psram_block_write_index = 0U;
        s_prle_psram_block_payload_offset = 0U;
        s_prle_psram_block_frames = 0U;
        s_prle_psram_block_ready_count = 0U;
        s_prle_psram_block_free_count = 0U;
        s_prle_psram_block_finalized_count = 0U;
        s_prle_psram_block_header_write_count = 0U;
        s_prle_psram_block_header_error_count = 0U;
        s_prle_psram_block_frame_split_count = 0U;
        s_prle_psram_block_padding_bytes = 0U;
        s_prle_psram_block_overflow_count = 0U;
        s_prle_psram_block_next_sequence = 0ULL;
        s_prle_psram_block_open = false;
        hbprobe_la_prle_configure_worker_block_ranges(0U);
        hbprobe_la_prle_usb_stream_reset_state();
    }
    if (s_prle_raw_free_q != NULL) {
        vQueueDelete(s_prle_raw_free_q);
        s_prle_raw_free_q = NULL;
    }
    if (s_prle_raw_ready_q != NULL) {
        vQueueDelete(s_prle_raw_ready_q);
        s_prle_raw_ready_q = NULL;
    }
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
        if (s_prle_block_ready_q[i] != NULL) {
            vQueueDelete(s_prle_block_ready_q[i]);
            s_prle_block_ready_q[i] = NULL;
        }
    }
}

static void hbprobe_la_prle_bench_release_buffers(void)
{
    hbprobe_la_prle_bench_release_buffers_ex(false);
}

static void hbprobe_la_prle_bench_start_failure_cleanup(void)
{
    s_active = false;
    s_bench_mode = HBPROBE_LA_BENCH_OFF;
    s_counters.bench_mode = HBPROBE_LA_BENCH_OFF;
    s_prle_info.active = 0U;
    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    hbprobe_la_stop_bitscrambler();
    hbprobe_la_destroy_parlio();
    s_prle_encode_task_stop = true;
    s_prle_block_worker_stop = true;
    for (uint32_t i = 0; s_prle_encode_task != NULL && i < 1000U; i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    hbprobe_la_prle_stop_block_workers(1000U);
    if (s_prle_stop_task != NULL &&
        s_prle_stop_task != xTaskGetCurrentTaskHandle()) {
        vTaskDelete(s_prle_stop_task);
        s_prle_stop_task = NULL;
    }
    hbprobe_la_prle_bench_release_buffers();
}

static esp_err_t hbprobe_la_prle_bench_reset_queues(void)
{
    if (s_prle_raw_free_q == NULL) {
        s_prle_raw_free_q = xQueueCreate(HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT,
                                         sizeof(uint32_t));
    }
    if (s_prle_raw_ready_q == NULL) {
        s_prle_raw_ready_q = xQueueCreate(HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT,
                                          sizeof(uint32_t));
    }
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
        if (s_prle_block_ready_q[i] == NULL) {
            s_prle_block_ready_q[i] =
                xQueueCreate(HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT,
                             sizeof(hbprobe_la_prle_block_work_item_t));
        }
    }
    ESP_RETURN_ON_FALSE(s_prle_raw_free_q && s_prle_raw_ready_q &&
                        s_prle_block_ready_q[0] && s_prle_block_ready_q[1],
                        ESP_ERR_INVALID_STATE, TAG, "PRLE queues not initialized");
    xQueueReset(s_prle_raw_free_q);
    xQueueReset(s_prle_raw_ready_q);
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT; i++) {
        xQueueReset(s_prle_block_ready_q[i]);
    }
    portENTER_CRITICAL(&s_la_state_lock);
    s_prle_raw_blocks_in_use = 0;
    portEXIT_CRITICAL(&s_la_state_lock);
    for (uint32_t i = 0; i < HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT; i++) {
        s_prle_raw_blocks[i].len = 0;
        (void)xQueueSend(s_prle_raw_free_q, &i, 0);
    }
    return ESP_OK;
}

static esp_err_t hbprobe_la_prle_bench_start(uint32_t sample_rate_hz)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
    }

    ESP_RETURN_ON_ERROR(hbprobe_la_session_start_prepare(false, true, true, false),
                        TAG, "prepare PRLE session failed");
    esp_err_t prep_ret = hbprobe_la_prle_resolve_channel_map();
    if (prep_ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)prep_ret;
        ESP_LOGE(TAG, "resolve PRLE channel map failed: 0x%08" PRIx32,
                 (uint32_t)prep_ret);
        return prep_ret;
    }
    const bool direct_mode = hbprobe_la_prle_direct_mode();
    s_la_marker_split_worker_pins =
        direct_mode && hbprobe_la_prle_block_worker_mode();
    prep_ret = hbprobe_la_prle_bench_alloc_buffers();
    if (prep_ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)prep_ret;
        hbprobe_la_prle_bench_release_buffers();
        ESP_LOGE(TAG, "alloc PRLE benchmark buffers failed: 0x%08" PRIx32,
                 (uint32_t)prep_ret);
        return prep_ret;
    }
    prep_ret = hbprobe_la_prle_bench_reset_queues();
    if (prep_ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)prep_ret;
        hbprobe_la_prle_bench_release_buffers();
        return prep_ret;
    }
    memset(&s_counters, 0, sizeof(s_counters));
    hbprobe_la_init_counter_mins();
    hbprobe_la_prle_bench_reset_info(sample_rate_hz);
    hbprobe_la_prle_cache_counter_start_if_requested();
    if (direct_mode && hbprobe_la_prle_block_worker_mode()) {
        (void)esp_cache_msync(s_prle_psram, s_prle_psram_bytes,
                              ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                              ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    } else {
        memset(s_prle_psram, 0, s_prle_psram_bytes);
    }
    s_prle_info.psram_buffer_bytes = s_prle_psram_bytes;
    prep_ret = hbprobe_la_prle_configure_psram_segments();
    if (prep_ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)prep_ret;
        hbprobe_la_prle_bench_release_buffers();
        return prep_ret;
    }
    const uint32_t receive_bytes = direct_mode ?
        s_prle_direct_payload_bytes : HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES;
    const uint32_t eof_bytes = direct_mode ?
        s_prle_direct_block_bytes : HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES;
    const bool use_external_clk =
        s_raw_mem_clock_mode == HBPROBE_LA_RAW_MEM_CLOCK_EXTERNAL;
    esp_err_t ret = hbprobe_la_create_parlio(sample_rate_hz,
                                             receive_bytes,
                                             eof_bytes,
                                             HBPROBE_LA_CHANNEL_COUNT,
                                             use_external_clk,
                                             use_external_clk ?
                                             s_raw_mem_rx_clk_in_gpio :
                                             GPIO_NUM_NC,
                                             use_external_clk ?
                                             s_raw_mem_sample_edge :
                                             PARLIO_SAMPLE_EDGE_POS);
    if (ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)ret;
        hbprobe_la_prle_bench_release_buffers();
        return ret;
    }
    if (!(direct_mode && hbprobe_la_prle_block_worker_mode() &&
          HBPROBE_LA_PRLE_ENCODER_OWNED_DMA2D)) {
        prep_ret = hbprobe_la_prle_start_psram_writer();
        if (prep_ret != ESP_OK) {
            s_prle_info.last_error = (uint32_t)prep_ret;
            hbprobe_la_prle_bench_start_failure_cleanup();
            return prep_ret;
        }
    }
    s_prle_encode_task_stop = false;
    if (!direct_mode) {
        prep_ret = hbprobe_la_word_rle_ensure_prod_workers() ?
            ESP_OK : ESP_ERR_NO_MEM;
        if (prep_ret != ESP_OK) {
            s_prle_info.last_error = (uint32_t)prep_ret;
            hbprobe_la_prle_bench_release_buffers();
            return prep_ret;
        }
    } else if (hbprobe_la_prle_block_worker_mode()) {
        prep_ret = hbprobe_la_prle_start_block_workers() ?
            ESP_OK : ESP_ERR_NO_MEM;
        if (prep_ret != ESP_OK) {
            s_prle_info.last_error = (uint32_t)prep_ret;
            hbprobe_la_prle_bench_release_buffers();
            return prep_ret;
        }
    } else {
        prep_ret = hbprobe_la_prle_ensure_pair_workers() ?
            ESP_OK : ESP_ERR_NO_MEM;
        if (prep_ret != ESP_OK) {
            s_prle_info.last_error = (uint32_t)prep_ret;
            hbprobe_la_prle_bench_release_buffers();
            return prep_ret;
        }
    }
    s_prle_info.internal_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_prle_info.internal_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_prle_info.psram_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_prle_info.psram_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    s_prle_stop_requested = false;
    s_prle_stop_completed = false;
    s_sample_rate_hz = sample_rate_hz;
    s_channel_mask = s_prle_info.channel_mask;
    s_sequence = 0;
    s_bench_mode = HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM;
    s_counters.bench_mode = HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM;
    s_capture_start_us = esp_timer_get_time();
    s_prle_start_us = (uint64_t)s_capture_start_us;
    s_prle_stop_us = 0;

    BaseType_t task_ret = pdPASS;
    if (!hbprobe_la_prle_block_worker_mode()) {
        task_ret = xTaskCreatePinnedToCore(hbprobe_la_prle_encode_task,
                                           "la_prle_enc", 8192, NULL,
                                           HBPROBE_LA_PRLE_ENCODE_TASK_PRIORITY,
                                           &s_prle_encode_task, 1);
        if (task_ret != pdPASS) {
            ESP_LOGE(TAG, "no PRLE encode task");
            hbprobe_la_prle_bench_start_failure_cleanup();
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_prle_stop_task == NULL) {
        task_ret = xTaskCreatePinnedToCore(hbprobe_la_prle_stop_task,
                                           "la_prle_stop", 4096, NULL,
                                           HBPROBE_LA_PRLE_STOP_TASK_PRIORITY,
                                           &s_prle_stop_task, 0);
        if (task_ret != pdPASS) {
            ESP_LOGE(TAG, "no PRLE stop task");
            hbprobe_la_prle_bench_start_failure_cleanup();
            return ESP_ERR_NO_MEM;
        }
    }

    ret = hbprobe_la_start_bitscrambler(HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S);
    if (ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)ret;
        hbprobe_la_prle_bench_start_failure_cleanup();
        return ret;
    }
    ret = parlio_rx_unit_enable(s_rx_unit, true);
    if (ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)ret;
        hbprobe_la_prle_bench_start_failure_cleanup();
        return ret;
    }
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    if (ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)ret;
        hbprobe_la_prle_bench_start_failure_cleanup();
        return ret;
    }
    if (direct_mode) {
        s_la_marker_split_worker_pins = hbprobe_la_prle_block_worker_mode();
        esp_err_t marker_ret = hbprobe_la_marker_init();
        if (marker_ret != ESP_OK) {
            ESP_LOGW(TAG, "PRLE direct marker disabled: %s",
                     esp_err_to_name(marker_ret));
        }
        esp_err_t trigger_ret = hbprobe_la_start_trigger_begin();
        if (trigger_ret != ESP_OK) {
            ESP_LOGW(TAG, "PRLE direct start trigger disabled: %s",
                     esp_err_to_name(trigger_ret));
        }
    }

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = direct_mode ? false : true,
    };
    s_active = true;
    s_prle_info.active = 1U;
    uint8_t *receive_payload = direct_mode ? s_prle_direct_payload : s_parlio_payload;
    ret = parlio_rx_unit_receive(s_rx_unit, receive_payload, receive_bytes, &recv_cfg);
    if (ret != ESP_OK) {
        s_prle_info.last_error = (uint32_t)ret;
        hbprobe_la_prle_bench_start_failure_cleanup();
        return ret;
    }
    if (!use_external_clk) {
        hbprobe_la_force_rx_clk_output();
    }
    ESP_LOGI(TAG, "PRLE start mode=%" PRIu32 " rate=%" PRIu32
             " recv=%" PRIu32 " eof=%" PRIu32,
             s_prle_requested_mode, sample_rate_hz, receive_bytes, eof_bytes);
    return ESP_OK;
}

static esp_err_t hbprobe_la_bench_rx_start(uint32_t sample_rate_hz,
                                           hbprobe_la_bench_mode_t mode)
{
    const uint64_t start_call_us = (uint64_t)esp_timer_get_time();
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (mode != HBPROBE_LA_BENCH_RX_COUNT_ONLY &&
        mode != HBPROBE_LA_BENCH_RX_MEMCPY_ONLY &&
        mode != HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY &&
        mode != HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM &&
        !hbprobe_la_bench_mode_is_raw_mem_direct(mode)) {
        return ESP_ERR_INVALID_ARG;
    }
    ESP_RETURN_ON_ERROR(hbprobe_la_session_start_prepare(false, true, true, false),
                        TAG, "prepare LA RX benchmark session failed");
    const bool raw_mem_mode = mode == HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY ||
                              mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM ||
                              hbprobe_la_bench_mode_is_raw_mem_direct(mode);
    const bool raw_mem_direct_mode = hbprobe_la_bench_mode_is_raw_mem_direct(mode);
    if (!raw_mem_mode || mode == HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY) {
        hbprobe_la_raw_mem_release_capture_buffers();
    }
    if (raw_mem_direct_mode) {
        hbprobe_la_raw_mem_setup_reset();
    } else {
        s_raw_mem_setup_only = false;
    }
    uint32_t bench_rx_bytes = raw_mem_mode ? s_raw_mem_rx_bytes : HBPROBE_LA_RAW_BLOCK_SIZE;
    if (mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM) {
        uint32_t buffer_bytes = s_raw_mem_requested_buffer_bytes;
        if (buffer_bytes == 0U) {
            buffer_bytes = HBPROBE_LA_RAW_MEM_DEFAULT_BUFFER_BYTES;
        }
        ESP_RETURN_ON_ERROR(hbprobe_la_raw_mem_set_buffer(buffer_bytes), TAG,
                            "alloc raw memory benchmark buffer failed");
    }
    if (raw_mem_direct_mode) {
        s_la_marker_split_worker_pins = false;
        uint32_t buffer_bytes = s_raw_mem_requested_direct_payload_bytes;
        if (buffer_bytes == 0U) {
            buffer_bytes = HBPROBE_LA_RAW_MEM_DIRECT_DEFAULT_BUFFER_BYTES;
        }
        esp_err_t alloc_ret = hbprobe_la_raw_mem_alloc_direct_payload(mode, buffer_bytes);
        if (alloc_ret != ESP_OK) {
            hbprobe_la_raw_mem_setup_error(alloc_ret, __LINE__);
            ESP_LOGE(TAG, "alloc direct raw memory benchmark payload failed");
            return alloc_ret;
        }
        bench_rx_bytes = s_raw_mem_direct_payload_bytes;
        if (s_raw_mem_est_descriptor_count > HBPROBE_LA_RAW_MEM_DIRECT_SETUP_DESC_GUARD) {
            memset(&s_counters, 0, sizeof(s_counters));
            hbprobe_la_init_counter_mins();
            s_counters.raw_mem_bench_mode = mode;
            s_counters.raw_mem_target_sample_rate_hz = sample_rate_hz;
            s_counters.raw_mem_target_bytes = s_raw_mem_target_bytes;
            s_counters.raw_mem_auto_stop = s_raw_mem_auto_stop ? 1U : 0U;
            s_counters.raw_mem_rx_bytes = s_raw_mem_rx_bytes;
            s_counters.raw_mem_indirect_mount = 0U;
            s_counters.raw_mem_direct_mode =
                mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_INTERNAL_DMA ?
                HBPROBE_LA_RAW_MEM_DIRECT_INTERNAL : HBPROBE_LA_RAW_MEM_DIRECT_PSRAM;
            s_counters.raw_mem_payload_addr = (uint32_t)(uintptr_t)s_raw_mem_direct_payload;
            s_counters.raw_mem_payload_size = s_raw_mem_direct_payload_bytes;
            s_counters.raw_mem_payload_caps = s_raw_mem_direct_payload_caps;
            s_counters.raw_mem_buffer_bytes = s_raw_mem_direct_payload_bytes;
            hbprobe_la_raw_mem_setup_error(ESP_ERR_NOT_SUPPORTED, __LINE__);
            ESP_LOGE(TAG, "direct raw memory payload requires %" PRIu32
                     " DMA descriptors, above USB control task guard %" PRIu32,
                     s_raw_mem_est_descriptor_count,
                     (uint32_t)HBPROBE_LA_RAW_MEM_DIRECT_SETUP_DESC_GUARD);
            heap_caps_free(s_raw_mem_direct_payload);
            s_raw_mem_direct_payload = NULL;
            s_raw_mem_direct_payload_bytes = 0;
            s_raw_mem_direct_payload_caps = 0;
            return ESP_ERR_NOT_SUPPORTED;
        }
    }
    if ((mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM || raw_mem_direct_mode) &&
        s_raw_mem_auto_stop && s_raw_mem_stop_task == NULL) {
        BaseType_t task_ret = xTaskCreatePinnedToCore(hbprobe_la_raw_mem_stop_task,
                                                      "la_raw_stop", 4096, NULL, 10,
                                                      &s_raw_mem_stop_task, 0);
        ESP_RETURN_ON_FALSE(task_ret == pdPASS, ESP_ERR_NO_MEM, TAG,
                            "no LA raw memory stop task");
    }

    ESP_RETURN_ON_ERROR(hbprobe_la_wait_usb_idle(pdMS_TO_TICKS(100)), TAG,
                        "wait USB idle failed");
    if (raw_mem_direct_mode) {
        ESP_RETURN_ON_FALSE(s_raw_mem_direct_payload != NULL, ESP_ERR_INVALID_STATE,
                            TAG, "direct raw memory payload not allocated");
    } else if (raw_mem_mode) {
        ESP_RETURN_ON_ERROR(hbprobe_la_alloc_debug_buffers(bench_rx_bytes), TAG,
                            "alloc LA raw memory benchmark buffers failed");
    } else {
        ESP_RETURN_ON_ERROR(hbprobe_la_alloc_buffers(), TAG, "alloc LA buffers failed");
    }
    ESP_RETURN_ON_ERROR(hbprobe_la_reset_queues(), TAG, "reset LA queues failed");
    memset(&s_counters, 0, sizeof(s_counters));
    hbprobe_la_init_counter_mins();
    s_sequence = 0;
    s_sample_rate_hz = sample_rate_hz;
    uint32_t bench_data_width = raw_mem_mode ? s_raw_mem_data_width : HBPROBE_LA_CHANNEL_COUNT;
    uint32_t bench_layout = raw_mem_mode ? s_raw_mem_bitscrambler_layout :
        HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S;
    if (!raw_mem_mode || !hbprobe_la_raw_mem_format_valid(bench_data_width, bench_layout)) {
        bench_data_width = HBPROBE_LA_CHANNEL_COUNT;
        bench_layout = HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S;
    }
    s_raw_mem_captured_data_width = bench_data_width;
    s_raw_mem_captured_bitscrambler_layout = bench_layout;
    s_channel_mask = bench_data_width >= HBPROBE_LA_CHANNEL_COUNT ?
        HBPROBE_LA_DEFAULT_CHANNEL_MASK : ((1UL << bench_data_width) - 1U);
    s_bench_raw_write_idx = 0;
    s_bench_raw_blocks_seen = 0;
    s_raw_mem_write_offset = 0;
    s_raw_mem_stop_requested = false;
    s_raw_mem_stop_completed = false;
    s_raw_mem_stop_request_us = 0;
    s_raw_mem_last_edata_addr = 0;
    s_raw_mem_direct_segment_count = 0;
    s_raw_mem_direct_segment_bytes = 0;
    s_bench_mode = mode;
    s_counters.bench_mode = mode;
    if (raw_mem_mode) {
        s_counters.raw_mem_start_call_us = start_call_us;
        s_counters.raw_mem_bench_mode = mode;
        s_counters.raw_mem_target_sample_rate_hz = sample_rate_hz;
        s_counters.raw_mem_target_bytes = s_raw_mem_target_bytes;
        s_counters.raw_mem_auto_stop = s_raw_mem_auto_stop ? 1U : 0U;
        s_counters.raw_mem_rx_bytes = raw_mem_direct_mode ? s_raw_mem_rx_bytes : bench_rx_bytes;
        s_counters.raw_mem_indirect_mount = raw_mem_direct_mode ? 0U : 1U;
        if (raw_mem_direct_mode) {
            s_counters.raw_mem_direct_mode =
                mode == HBPROBE_LA_BENCH_RAW_MEM_DIRECT_INTERNAL_DMA ?
                HBPROBE_LA_RAW_MEM_DIRECT_INTERNAL : HBPROBE_LA_RAW_MEM_DIRECT_PSRAM;
            s_counters.raw_mem_payload_addr = (uint32_t)(uintptr_t)s_raw_mem_direct_payload;
            s_counters.raw_mem_payload_size = s_raw_mem_direct_payload_bytes;
            s_counters.raw_mem_payload_caps = s_raw_mem_direct_payload_caps;
            s_counters.raw_mem_buffer_bytes = s_raw_mem_direct_payload_bytes;
        } else {
            s_counters.raw_mem_direct_mode = HBPROBE_LA_RAW_MEM_DIRECT_OFF;
        }
        s_counters.raw_mem_buffer_bytes =
            mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM ? s_raw_mem_buffer_bytes :
            s_counters.raw_mem_buffer_bytes;
    }
    s_capture_start_us = esp_timer_get_time();

    uint32_t bench_eof_bytes = raw_mem_direct_mode ? s_raw_mem_rx_bytes : bench_rx_bytes;
    bool use_external_clk = raw_mem_mode &&
                            s_raw_mem_clock_mode == HBPROBE_LA_RAW_MEM_CLOCK_EXTERNAL;
    esp_err_t ret = hbprobe_la_create_parlio(sample_rate_hz, bench_rx_bytes,
                                             bench_eof_bytes, bench_data_width,
                                             use_external_clk,
                                             use_external_clk ? s_raw_mem_rx_clk_in_gpio : GPIO_NUM_NC,
                                             use_external_clk ? s_raw_mem_sample_edge :
                                             PARLIO_SAMPLE_EDGE_POS);
    if (ret != ESP_OK) {
        if (raw_mem_direct_mode) {
            hbprobe_la_raw_mem_setup_error(ret, __LINE__);
        }
        if (raw_mem_direct_mode) {
            heap_caps_free(s_raw_mem_direct_payload);
            s_raw_mem_direct_payload = NULL;
            s_raw_mem_direct_payload_bytes = 0;
            s_raw_mem_direct_payload_caps = 0;
        }
        return ret;
    }
    if (raw_mem_direct_mode) {
        s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_PARLIO_READY;
    }
    esp_err_t bs_ret = hbprobe_la_start_bitscrambler(bench_layout);
    if (bs_ret != ESP_OK) {
        if (raw_mem_direct_mode) {
            hbprobe_la_raw_mem_setup_error(bs_ret, __LINE__);
        }
        s_bench_mode = HBPROBE_LA_BENCH_OFF;
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        return bs_ret;
    }
    ret = parlio_rx_unit_enable(s_rx_unit, true);
    if (ret != ESP_OK) {
        if (raw_mem_direct_mode) {
            hbprobe_la_raw_mem_setup_error(ret, __LINE__);
        }
        s_bench_mode = HBPROBE_LA_BENCH_OFF;
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        return ret;
    }
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    if (ret != ESP_OK) {
        if (raw_mem_direct_mode) {
            hbprobe_la_raw_mem_setup_error(ret, __LINE__);
        }
        s_bench_mode = HBPROBE_LA_BENCH_OFF;
        (void)parlio_rx_unit_disable(s_rx_unit);
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        return ret;
    }

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = raw_mem_direct_mode ? false : true,
    };

    uint8_t *receive_payload = raw_mem_direct_mode ? s_raw_mem_direct_payload : s_parlio_payload;
    if (raw_mem_direct_mode) {
        esp_err_t marker_ret = hbprobe_la_marker_init();
        s_gpio_trigger_error = (uint32_t)marker_ret;
        if (marker_ret != ESP_OK) {
            ESP_LOGW(TAG, "LA direct raw marker disabled: %s", esp_err_to_name(marker_ret));
        }
        esp_err_t trigger_ret = hbprobe_la_start_trigger_begin();
        if (trigger_ret != ESP_OK) {
            s_gpio_trigger_error = (uint32_t)trigger_ret;
            ESP_LOGW(TAG, "LA direct raw start trigger disabled: %s",
                     esp_err_to_name(trigger_ret));
        }
    }
    s_active = true;
    if (raw_mem_direct_mode) {
        s_raw_mem_receive_call_entered = 1;
        s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_RECEIVE_ENTERED;
    }
    ret = parlio_rx_unit_receive(s_rx_unit, receive_payload, bench_rx_bytes, &recv_cfg);
    if (raw_mem_direct_mode) {
        s_raw_mem_receive_call_result = (uint32_t)ret;
    }
    if (ret != ESP_OK) {
        if (raw_mem_direct_mode) {
            hbprobe_la_raw_mem_setup_error(ret, __LINE__);
        }
        s_active = false;
        s_bench_mode = HBPROBE_LA_BENCH_OFF;
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
        (void)parlio_rx_unit_disable(s_rx_unit);
        hbprobe_la_stop_bitscrambler();
        hbprobe_la_destroy_parlio();
        if (raw_mem_direct_mode) {
            hbprobe_la_marker_release();
            hbprobe_la_start_trigger_end();
        }
        return ret;
    }
    if (raw_mem_direct_mode) {
        s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_RECEIVE_OK;
        if (s_raw_mem_setup_only) {
            ESP_LOGI(TAG, "LA raw memory direct setup-only receive succeeded");
            (void)hbprobe_la_stop();
            return ESP_OK;
        }
        s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_STARTED;
    }
    if (!use_external_clk) {
        hbprobe_la_force_rx_clk_output();
    }

    ESP_LOGI(TAG, "LA RX benchmark started: mode=%" PRIu32 ", %" PRIu32
             " Hz, rx_bytes=%" PRIu32,
             (uint32_t)mode, s_sample_rate_hz, bench_rx_bytes);
    return ESP_OK;
}

static esp_err_t hbprobe_la_stop(void)
{
    if (!s_active && s_rx_unit == NULL) {
        hbprobe_la_marker_release();
        hbprobe_la_start_trigger_end();
        return ESP_OK;
    }

    hbprobe_la_bench_mode_t stopping_bench_mode = s_bench_mode;
    const bool stopping_raw_direct = hbprobe_la_bench_mode_is_raw_mem_direct(stopping_bench_mode);
    if (stopping_raw_direct) {
        hbprobe_la_marker_set_owner(HBPROBE_LA_MARKER_STOP_BODY);
    }
    s_active = false;
    s_bench_mode = HBPROBE_LA_BENCH_OFF;
    if (s_gpio_trigger_enabled &&
        s_gpio_trigger_mode == HBPROBE_LA_GPIO_TRIGGER_MODE_CAPTURE) {
        hbprobe_la_gpio_trigger_disarm(false);
    }
    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    hbprobe_la_stop_bitscrambler();
    hbprobe_la_destroy_parlio();
    if ((stopping_bench_mode == HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY ||
         stopping_bench_mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM ||
         hbprobe_la_bench_mode_is_raw_mem_direct(stopping_bench_mode)) &&
        s_capture_start_us != 0) {
        int64_t elapsed = esp_timer_get_time() - s_capture_start_us;
        if (elapsed > 0) {
            s_counters.raw_mem_elapsed_us =
                elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
        }
        if (s_raw_mem_stop_request_us > s_capture_start_us) {
            int64_t capture_duration = s_raw_mem_stop_request_us - s_capture_start_us;
            s_counters.raw_mem_capture_duration_us =
                capture_duration > UINT32_MAX ? UINT32_MAX : (uint32_t)capture_duration;
        } else if (elapsed > 0) {
            s_counters.raw_mem_capture_duration_us =
                elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
        }
        if (stopping_bench_mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM &&
            s_raw_mem_buffer != NULL && s_counters.raw_mem_bytes_captured > 0U) {
            uint32_t checksum_len = s_counters.raw_mem_bytes_captured > UINT32_MAX ?
                UINT32_MAX : (uint32_t)s_counters.raw_mem_bytes_captured;
            s_counters.raw_mem_checksum = hbprobe_la_checksum32(s_raw_mem_buffer, checksum_len);
        }
        if (hbprobe_la_bench_mode_is_raw_mem_direct(stopping_bench_mode) &&
            s_raw_mem_direct_payload != NULL && s_raw_mem_direct_payload_bytes > 0U) {
            (void)esp_cache_msync(s_raw_mem_direct_payload, s_raw_mem_direct_payload_bytes,
                                  ESP_CACHE_MSYNC_FLAG_DIR_M2C);
            uint32_t checksum_len = s_raw_mem_direct_payload_bytes;
            if (s_counters.raw_mem_bytes_observed < checksum_len) {
                checksum_len = (uint32_t)s_counters.raw_mem_bytes_observed;
            }
            if (checksum_len > 0U) {
                s_counters.raw_mem_checksum =
                    hbprobe_la_checksum32(s_raw_mem_direct_payload, checksum_len);
            }
        }
        if (hbprobe_la_bench_mode_is_raw_mem_direct(stopping_bench_mode)) {
            s_raw_mem_last_edata_addr = 0;
            s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_STOP_DONE;
        }
        s_counters.raw_mem_stop_done_us = (uint64_t)esp_timer_get_time();
        if (s_parlio_payload_bytes > HBPROBE_LA_RAW_BLOCK_SIZE) {
            heap_caps_free(s_parlio_payload);
            s_parlio_payload = NULL;
            s_parlio_payload_bytes = 0;
        }
        s_raw_mem_rx_bytes = HBPROBE_LA_RAW_MEM_DEFAULT_RX_BYTES;
        s_counters.raw_mem_capture_done = 1;
    }
    if (stopping_bench_mode == HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM) {
        if (hbprobe_la_prle_block_worker_mode() &&
            !hbprobe_la_prle_wait_direct_block_drain(1000U)) {
            s_prle_info.last_error = (uint32_t)ESP_ERR_TIMEOUT;
            s_prle_info.encode_overflow++;
        }
        s_prle_encode_task_stop = true;
        for (uint32_t i = 0; s_prle_encode_task != NULL && i < 1000U; i++) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
        if (s_prle_encode_task != NULL) {
            s_prle_info.last_error = (uint32_t)ESP_ERR_TIMEOUT;
            s_prle_info.encode_overflow++;
        }
        hbprobe_la_prle_stop_block_workers(1000U);
        hbprobe_la_prle_destroy_pair_workers();
        hbprobe_la_word_rle_destroy_prod_workers();
        hbprobe_la_prle_stop_psram_writer(1000U);
        s_prle_stop_us = (uint64_t)esp_timer_get_time();
        s_prle_info.capture_elapsed_us =
            s_prle_stop_us > s_prle_start_us ?
            (uint32_t)(s_prle_stop_us - s_prle_start_us) : 0U;
        s_prle_info.active = 0U;
        s_prle_info.done = 1U;
        s_prle_info.stop_completed = 1U;
        s_prle_stop_completed = true;
        if (s_prle_info.min_frame_bytes == UINT32_MAX) {
            s_prle_info.min_frame_bytes = 0U;
        }
        if (s_prle_psram != NULL && s_prle_psram_bytes > 0U) {
            uint32_t checksum_len = s_prle_psram_bytes;
            if (hbprobe_la_prle_fixed_blocks_enabled() &&
                s_prle_psram_block_finalized_count != 0U) {
                uint64_t committed_len = (uint64_t)s_prle_psram_block_finalized_count *
                                         s_prle_psram_block_bytes;
                if (committed_len < checksum_len) {
                    checksum_len = (uint32_t)committed_len;
                }
            } else if (s_prle_info.bytes_written < checksum_len) {
                checksum_len = (uint32_t)s_prle_info.bytes_written;
            }
            if (checksum_len > 0U) {
                (void)esp_cache_msync(s_prle_psram,
                                      hbprobe_la_cache_sync_len(checksum_len),
                                      ESP_CACHE_MSYNC_FLAG_DIR_M2C);
                s_prle_info.checksum = hbprobe_la_checksum32(s_prle_psram, checksum_len);
            }
        }
        hbprobe_la_prle_bench_release_buffers_ex(true);
        s_prle_info.internal_free_bytes =
            (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        s_prle_info.internal_largest_free_block =
            (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        s_prle_info.psram_free_bytes =
            (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_prle_info.psram_largest_free_block =
            (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_prle_stop_task != NULL &&
            s_prle_stop_task != xTaskGetCurrentTaskHandle()) {
            vTaskDelete(s_prle_stop_task);
            s_prle_stop_task = NULL;
        }
    }
    if (stopping_raw_direct) {
        hbprobe_la_marker_release();
        hbprobe_la_start_trigger_end();
    }
    ESP_LOGI(TAG, "LA stream stopped");
    for (uint32_t i = 0; s_word_rle_prod_busy && i < 100U; i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    hbprobe_la_word_rle_destroy_prod_workers();
    return ESP_OK;
}

static void hbprobe_la_prle_stop_task(void *arg)
{
    (void)arg;
    while (true) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!s_prle_stop_requested || s_prle_stop_completed) {
            continue;
        }
        if (s_active && s_bench_mode == HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM) {
            (void)hbprobe_la_stop();
        }
        s_prle_stop_completed = true;
        s_prle_info.stop_completed = 1U;
        s_prle_info.done = 1U;
        s_prle_stop_task = NULL;
        vTaskDelete(NULL);
    }
}

static void hbprobe_la_raw_mem_stop_task(void *arg)
{
    (void)arg;
    while (true) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!s_raw_mem_stop_requested || s_raw_mem_stop_completed) {
            continue;
        }
        hbprobe_la_bench_mode_t mode = s_bench_mode;
        if (s_active && (mode == HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM ||
                         hbprobe_la_bench_mode_is_raw_mem_direct(mode))) {
            (void)hbprobe_la_stop();
        }
        s_raw_mem_stop_completed = true;
        s_counters.raw_mem_stop_completed_by_task = 1;
        s_counters.raw_mem_capture_done = 1;
        s_raw_mem_setup_stage = HBPROBE_LA_RAW_MEM_SETUP_STOP_DONE;
        s_raw_mem_stop_task = NULL;
        vTaskDelete(NULL);
    }
}

static void hbprobe_la_gpio_trigger_task(void *arg)
{
    (void)arg;
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    s_gpio_trigger_task_us = (uint64_t)esp_timer_get_time();

    uint64_t stop_at = s_gpio_trigger_bytes_snapshot + s_gpio_trigger_post_bytes;
    while (s_active && !s_raw_mem_stop_requested &&
           s_counters.raw_mem_bytes_observed < stop_at) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    s_gpio_trigger_stop_request_us = (uint64_t)esp_timer_get_time();
    s_gpio_trigger_stop_requested = 1U;
    if (s_active && !s_raw_mem_stop_requested) {
        hbprobe_la_raw_mem_request_stop_from_task(HBPROBE_LA_RAW_MEM_STOP_GPIO_TRIGGER);
    }

    const TickType_t start_ticks = xTaskGetTickCount();
    while (s_active && (xTaskGetTickCount() - start_ticks) < pdMS_TO_TICKS(2000)) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    s_gpio_trigger_stop_done_us = (uint64_t)esp_timer_get_time();
    s_gpio_trigger_stop_completed = s_active ? 0U : 1U;
    s_gpio_trigger_task = NULL;
    vTaskDelete(NULL);
}

static void hbprobe_la_gpio_trigger_disarm(bool reset_state)
{
    uint32_t gpio = s_gpio_trigger_gpio;
    if (gpio != HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE && gpio < GPIO_NUM_MAX) {
        (void)gpio_intr_disable((gpio_num_t)gpio);
        if (s_gpio_trigger_isr_installed) {
            (void)gpio_isr_handler_remove((gpio_num_t)gpio);
            s_gpio_trigger_isr_installed = false;
        }
        (void)gpio_set_intr_type((gpio_num_t)gpio, GPIO_INTR_DISABLE);
    }
    s_gpio_trigger_enabled = false;
    if (reset_state) {
        hbprobe_la_gpio_trigger_reset_state();
    }
}

static esp_err_t hbprobe_la_gpio_trigger_start(uint32_t mode,
                                               uint32_t channel,
                                               uint32_t edge,
                                               uint32_t trigger_gpio,
                                               uint32_t debug_gpio)
{
    if (mode != HBPROBE_LA_GPIO_TRIGGER_MODE_IDLE &&
        mode != HBPROBE_LA_GPIO_TRIGGER_MODE_CAPTURE) {
        return ESP_ERR_INVALID_ARG;
    }
    if (channel >= HBPROBE_LA_CHANNEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (edge > HBPROBE_LA_GPIO_TRIGGER_EDGE_EITHER) {
        return ESP_ERR_INVALID_ARG;
    }
    bool same_pad = trigger_gpio == HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE;
    if (same_pad) {
        trigger_gpio = (uint32_t)s_la_data_gpios[channel];
    }
    if (!hbprobe_la_gpio_valid(trigger_gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (debug_gpio != HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE &&
        !hbprobe_la_gpio_valid(debug_gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (mode == HBPROBE_LA_GPIO_TRIGGER_MODE_CAPTURE &&
        (!s_active || !hbprobe_la_bench_mode_is_raw_mem_direct(s_bench_mode))) {
        return ESP_ERR_INVALID_STATE;
    }

    hbprobe_la_gpio_trigger_disarm(false);
    hbprobe_la_gpio_trigger_reset_state();
    s_gpio_trigger_mode = mode;
    s_gpio_trigger_same_pad = same_pad ? 1U : 0U;
    s_gpio_trigger_channel = channel;
    s_gpio_trigger_gpio = trigger_gpio;
    s_gpio_trigger_edge = edge;
    s_gpio_trigger_debug_toggle_gpio = debug_gpio;

    if (debug_gpio != HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE) {
        const gpio_config_t debug_cfg = {
            .pin_bit_mask = BIT64(debug_gpio),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&debug_cfg), TAG, "configure trigger debug GPIO failed");
        (void)gpio_set_level((gpio_num_t)debug_gpio, 0);
        s_gpio_trigger_debug_level = 0;
    }

    if (mode == HBPROBE_LA_GPIO_TRIGGER_MODE_CAPTURE && s_gpio_trigger_task == NULL) {
        BaseType_t task_ret = xTaskCreatePinnedToCore(hbprobe_la_gpio_trigger_task,
                                                      "la_gpio_trig", 3072, NULL, 11,
                                                      &s_gpio_trigger_task, 0);
        ESP_RETURN_ON_FALSE(task_ret == pdPASS, ESP_ERR_NO_MEM, TAG,
                            "no LA GPIO trigger task");
    }

    esp_err_t isr_ret = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (isr_ret != ESP_OK && isr_ret != ESP_ERR_INVALID_STATE) {
        s_gpio_trigger_error = (uint32_t)isr_ret;
        return isr_ret;
    }

    ESP_RETURN_ON_ERROR(gpio_input_enable((gpio_num_t)trigger_gpio),
                        TAG, "enable trigger GPIO input failed");
    (void)gpio_pullup_dis((gpio_num_t)trigger_gpio);
    (void)gpio_pulldown_dis((gpio_num_t)trigger_gpio);
    ESP_RETURN_ON_ERROR(gpio_set_intr_type((gpio_num_t)trigger_gpio,
                                           hbprobe_la_gpio_trigger_intr_type(edge)),
                        TAG, "set trigger GPIO interrupt failed");
    s_gpio_trigger_arm_us = (uint64_t)esp_timer_get_time();
    esp_err_t ret = gpio_isr_handler_add((gpio_num_t)trigger_gpio,
                                         hbprobe_la_gpio_trigger_isr, NULL);
    if (ret != ESP_OK) {
        s_gpio_trigger_error = (uint32_t)ret;
        (void)gpio_set_intr_type((gpio_num_t)trigger_gpio, GPIO_INTR_DISABLE);
        return ret;
    }
    s_gpio_trigger_isr_installed = true;
    s_gpio_trigger_enabled = true;
    return ESP_OK;
}

static esp_err_t hbprobe_la_gpio_trigger_set_post_bytes(uint32_t post_bytes)
{
    if (s_gpio_trigger_enabled) {
        return ESP_ERR_INVALID_STATE;
    }
    s_gpio_trigger_post_bytes = post_bytes;
    return ESP_OK;
}

static esp_err_t hbprobe_la_debug_capture_clear(void)
{
    s_debug_capture_active = false;
    s_debug_capture_done = false;
    s_debug_capture_len = 0;
    s_debug_capture_requested_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
    s_debug_capture_overflow = 0;
    s_debug_capture_last_error = 0;

    if (s_rx_unit != NULL && s_rx_delimiter != NULL) {
        (void)parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, false);
    }
    if (s_rx_unit != NULL) {
        (void)parlio_rx_unit_disable(s_rx_unit);
    }
    hbprobe_la_stop_bitscrambler();
    hbprobe_la_destroy_parlio();
    return ESP_OK;
}

static esp_err_t hbprobe_la_debug_capture_start(uint32_t sample_rate_hz, uint32_t capture_len)
{
    if (sample_rate_hz == 0U) {
        sample_rate_hz = HBPROBE_LA_DEFAULT_SAMPLE_RATE_HZ;
    }
    if (capture_len == 0U || capture_len > HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE) {
        capture_len = HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE;
    }
    capture_len &= ~(uint32_t)7U;
    if (capture_len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_active || s_debug_capture_active) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = hbprobe_la_debug_capture_clear();
    if (ret != ESP_OK) {
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }

    ret = hbprobe_la_alloc_debug_buffers(HBPROBE_LA_RAW_BLOCK_SIZE);
    if (ret != ESP_OK) {
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    memset(s_debug_capture, 0, HBPROBE_LA_DEBUG_CAPTURE_MAX_SIZE);
    s_debug_capture_sample_rate_hz = sample_rate_hz;
    s_debug_capture_requested_len = capture_len;
    s_debug_capture_len = 0;
    s_debug_capture_done = false;
    s_debug_capture_overflow = 0;
    s_debug_capture_last_error = 0;

    ret = hbprobe_la_create_parlio(sample_rate_hz, HBPROBE_LA_RAW_BLOCK_SIZE,
                                   HBPROBE_LA_RAW_BLOCK_SIZE,
                                   HBPROBE_LA_CHANNEL_COUNT,
                                   false, GPIO_NUM_NC,
                                   PARLIO_SAMPLE_EDGE_POS);
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    ret = hbprobe_la_start_bitscrambler(HBPROBE_LA_RLE_BENCH_LAYOUT_16CH_4S);
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    ret = parlio_rx_unit_enable(s_rx_unit, true);
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }
    ret = parlio_rx_soft_delimiter_start_stop(s_rx_unit, s_rx_delimiter, true);
    if (ret != ESP_OK) {
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }

    parlio_receive_config_t recv_cfg = {
        .delimiter = s_rx_delimiter,
        .flags.partial_rx_en = true,
        .flags.indirect_mount = true,
    };

    s_debug_capture_active = true;
    ret = parlio_rx_unit_receive(s_rx_unit, s_parlio_payload, capture_len, &recv_cfg);
    if (ret != ESP_OK) {
        s_debug_capture_active = false;
        hbprobe_la_debug_capture_clear();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret;
    }

    ESP_LOGI(TAG, "LA debug capture armed: %" PRIu32 " Hz, %" PRIu32 " bytes",
             sample_rate_hz, capture_len);
    return ESP_OK;
}

static void hbprobe_la_debug_capture_get_info(hbprobe_la_debug_capture_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_DEBUG_CAPTURE_MAGIC;
    info->version = HBPROBE_LA_VERSION;
    info->state = s_debug_capture_active ? 1U : (s_debug_capture_done ? 2U : 0U);
    info->sample_rate_hz = s_debug_capture_sample_rate_hz;
    info->requested_len = s_debug_capture_requested_len;
    info->captured_len = s_debug_capture_len;
    info->captured = s_debug_capture_done ? 1U : 0U;
    info->overflow = s_debug_capture_overflow;
    info->last_error = s_debug_capture_last_error;
}

static esp_err_t hbprobe_la_pattern_stop(void);

static esp_err_t hbprobe_la_loopback_set(bool enabled, uint32_t value_mask)
{
    if (enabled && (s_pattern_enabled || s_pattern_clock_enabled)) {
        esp_err_t stop_ret = hbprobe_la_pattern_stop();
        if (stop_ret != ESP_OK) {
            return stop_ret;
        }
    }

    uint64_t pin_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        pin_mask |= BIT64(s_la_loopback_gpios[i]);
    }

    if (!enabled) {
        const gpio_config_t input_cfg = {
            .pin_bit_mask = pin_mask,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t ret = gpio_config(&input_cfg);
        if (ret != ESP_OK) {
            return ret;
        }
        s_loopback_enabled = false;
        s_loopback_value_mask = 0;
        return ESP_OK;
    }

    const gpio_config_t output_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&output_cfg);
    if (ret != ESP_OK) {
        return ret;
    }

    for (uint32_t i = 0; i < 4; i++) {
        (void)gpio_set_drive_capability(s_la_loopback_gpios[i], GPIO_DRIVE_CAP_1);
        (void)gpio_set_level(s_la_loopback_gpios[i], (value_mask >> i) & 1U);
    }
    s_loopback_enabled = true;
    s_loopback_value_mask = value_mask & 0x0FU;
    return ESP_OK;
}

static void hbprobe_la_loopback_get_info(hbprobe_la_loopback_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_LOOPBACK_MAGIC;
    info->version = HBPROBE_LA_VERSION;
    info->enabled = s_loopback_enabled ? 1U : 0U;
    info->value_mask = s_loopback_value_mask;
    info->gpio0 = s_la_loopback_gpios[0];
    info->gpio1 = s_la_loopback_gpios[1];
    info->gpio2 = s_la_loopback_gpios[2];
    info->gpio3 = s_la_loopback_gpios[3];
}

static void hbprobe_la_pattern_clock_stop(void)
{
    for (uint32_t i = 0; i < HBPROBE_LA_PATTERN_CLOCK_COUNT; i++) {
        (void)ledc_stop(LEDC_LOW_SPEED_MODE, s_pattern_clock_channels[i], 0);
    }
    s_pattern_clock_enabled = false;
    s_pattern_clock_base_hz = 0;
}

static esp_err_t hbprobe_la_pattern_clock_start(uint32_t base_hz)
{
    if (base_hz == 0U) {
        base_hz = HBPROBE_LA_PATTERN_CLOCK_BASE_HZ;
    }
    if (base_hz != HBPROBE_LA_PATTERN_CLOCK_BASE_HZ) {
        return ESP_ERR_INVALID_ARG;
    }

    (void)hbprobe_la_pattern_stop();
    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_GPIO_ONLY, 0);

    esp_err_t ret = ESP_OK;
    for (uint32_t i = 0; i < HBPROBE_LA_PATTERN_CLOCK_COUNT; i++) {
        uint32_t freq_hz = base_hz >> i;
        ledc_timer_config_t timer_cfg = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .duty_resolution = LEDC_TIMER_1_BIT,
            .timer_num = s_pattern_clock_timers[i],
            .freq_hz = freq_hz,
            .clk_cfg = LEDC_USE_PLL_DIV_CLK,
        };
        ret = ledc_timer_config(&timer_cfg);
        if (ret != ESP_OK) {
            hbprobe_la_pattern_clock_stop();
            return ret;
        }

        ledc_channel_config_t chan_cfg = {
            .gpio_num = s_la_loopback_gpios[i],
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = s_pattern_clock_channels[i],
            .timer_sel = s_pattern_clock_timers[i],
            .duty = 1,
            .hpoint = 0,
            .sleep_mode = LEDC_SLEEP_MODE_NO_ALIVE_NO_PD,
        };
        ret = ledc_channel_config(&chan_cfg);
        if (ret != ESP_OK) {
            hbprobe_la_pattern_clock_stop();
            return ret;
        }
        (void)gpio_set_drive_capability(s_la_loopback_gpios[i], GPIO_DRIVE_CAP_3);
    }

    s_pattern_clock_enabled = true;
    s_pattern_clock_base_hz = base_hz;
    return ESP_OK;
}

static void hbprobe_la_hw_pattern_release_pins(void)
{
    uint64_t pin_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        pin_mask |= BIT64(s_la_loopback_gpios[i]);
    }
    for (uint32_t i = 0; i < HBPROBE_LA_CHANNEL_COUNT; i++) {
        if (s_la_counter12_gpios[i] >= 0) {
            pin_mask |= BIT64(s_la_counter12_gpios[i]);
        }
    }
    pin_mask |= BIT64(HBPROBE_LA_HW_PATTERN_TX_CLK_OUT_GPIO);
    const gpio_config_t input_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    (void)gpio_config(&input_cfg);
}

static esp_err_t hbprobe_la_hw_pattern_prepare_counter_bits(uint32_t bits,
                                                            bool gray,
                                                            const uint8_t **payload,
                                                            uint32_t *payload_bytes)
{
    if (payload == NULL || payload_bytes == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (bits == 0U || bits > 16U) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint32_t samples = 1UL << bits;
    const uint32_t mask = bits == 16U ? 0xFFFFU : ((1UL << bits) - 1U);
    const uint32_t bytes = samples * 2U;
    /*
     * PARLIO TX loop mode is used here as a diagnostic waveform source.  Large
     * loop payloads from PSRAM have been observed to repeat only the first few
     * samples on ESP32-P4, so keep counter payloads in internal DMA memory.
     */
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    heap_caps_free(s_hw_pattern_dynamic_payload);
    s_hw_pattern_dynamic_payload = heap_caps_aligned_alloc(
        HBPROBE_LA_CACHE_LINE_SIZE, bytes, caps);
    if (s_hw_pattern_dynamic_payload == NULL) {
        s_hw_pattern_dynamic_payload_bytes = 0;
        s_hw_pattern_dynamic_payload_caps = 0;
        return ESP_ERR_NO_MEM;
    }
    s_hw_pattern_dynamic_payload_bytes = bytes;
    s_hw_pattern_dynamic_payload_caps = caps;

    for (uint32_t sample = 0; sample < samples; sample++) {
        uint16_t value = (uint16_t)(sample & mask);
        if (gray) {
            value = (uint16_t)(value ^ (value >> 1));
        }
        value &= (uint16_t)mask;
        s_hw_pattern_dynamic_payload[2U * sample] = (uint8_t)(value & 0xFFU);
        s_hw_pattern_dynamic_payload[2U * sample + 1U] = (uint8_t)(value >> 8U);
    }
    ESP_RETURN_ON_ERROR(esp_cache_msync(s_hw_pattern_dynamic_payload, bytes,
                                        ESP_CACHE_MSYNC_FLAG_DIR_C2M),
                        TAG, "sync HW pattern payload for DMA failed");
    *payload = s_hw_pattern_dynamic_payload;
    *payload_bytes = bytes;
    return ESP_OK;
}

static uint8_t hbprobe_la_hw_pattern_hash8(uint32_t value)
{
    value ^= value >> 16U;
    value *= 0x7FEB352DU;
    value ^= value >> 15U;
    value *= 0x846CA68BU;
    value ^= value >> 16U;
    return (uint8_t)value;
}

static uint8_t hbprobe_la_hw_pattern_density_pair_byte(uint32_t kind,
                                                       uint32_t pair,
                                                       uint32_t word,
                                                       uint32_t group)
{
    bool raw_word = false;
    if (kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK) {
        raw_word = true;
    } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK) {
        raw_word = pair == 2U || pair == 3U || pair == 7U;
    }

    if (raw_word) {
        return hbprobe_la_hw_pattern_hash8((word + 1U) * 0x9E3779B9U ^
                                           pair * 0x45D9F3BU ^
                                           group * 0x119DE1F3U);
    }

    static const uint8_t base[8] = {
        0x00U, 0xFFU, 0x0FU, 0xF0U,
        0x33U, 0xCCU, 0x55U, 0xAAU,
    };
    uint8_t out = base[(pair + group) & 7U];
    if (kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK) {
        if (pair == 4U && ((word >> 4U) & 1U)) {
            out ^= 0xFFU;
        } else if (pair == 5U && ((word >> 3U) & 1U)) {
            out ^= 0x33U;
        }
    } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK) {
        if (pair == 6U && ((word >> 5U) & 1U)) {
            out ^= 0xFFU;
        }
    }
    return out;
}

static esp_err_t hbprobe_la_hw_pattern_prepare_density_payload(uint32_t kind,
                                                               const uint8_t **payload,
                                                               uint32_t *payload_bytes)
{
    if (payload == NULL || payload_bytes == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    ESP_RETURN_ON_FALSE(HBPROBE_LA_HW_PATTERN_DENSITY_BYTES <=
                        sizeof(s_hw_pattern_counter_payload),
                        ESP_ERR_INVALID_SIZE, TAG,
                        "density pattern buffer too small");

    for (uint32_t sample = 0; sample < HBPROBE_LA_HW_PATTERN_DENSITY_SAMPLES; sample++) {
        const uint32_t word = sample >> 5U;
        const uint32_t group = (sample >> 2U) & 7U;
        const uint32_t phase = sample & 3U;
        uint16_t value = 0;
        for (uint32_t pair = 0; pair < HBPROBE_LA_CHANNEL_COUNT / 2U; pair++) {
            const uint8_t pair_byte =
                hbprobe_la_hw_pattern_density_pair_byte(kind, pair, word, group);
            const uint32_t even_ch = pair * 2U;
            const uint32_t odd_ch = even_ch + 1U;
            if (pair_byte & (1U << phase)) {
                value |= (uint16_t)(1U << even_ch);
            }
            if (odd_ch < 15U && (pair_byte & (1U << (phase + 4U)))) {
                value |= (uint16_t)(1U << odd_ch);
            }
        }
        s_hw_pattern_counter_payload[2U * sample] = (uint8_t)(value & 0xFFU);
        s_hw_pattern_counter_payload[2U * sample + 1U] = (uint8_t)(value >> 8U);
    }
    *payload = s_hw_pattern_counter_payload;
    *payload_bytes = HBPROBE_LA_HW_PATTERN_DENSITY_BYTES;
    return ESP_OK;
}

static void hbprobe_la_hw_pattern_spi_task(void *arg)
{
    (void)arg;
    uint8_t tx[64];
    for (uint32_t i = 0; i < sizeof(tx); i++) {
        tx[i] = (i & 1U) ? 0xA5U : 0x3CU;
    }
    spi_transaction_t trans = {
        .length = sizeof(tx) * 8U,
        .tx_buffer = tx,
    };
    while (!s_hw_pattern_task_stop) {
        esp_err_t ret = spi_device_polling_transmit(s_hw_pattern_spi_device, &trans);
        if (ret == ESP_OK) {
            s_hw_pattern_tx_bytes += sizeof(tx);
        } else {
            s_hw_pattern_error_count++;
            s_hw_pattern_last_error = (uint32_t)ret;
            vTaskDelay(pdMS_TO_TICKS(1));
        }
        taskYIELD();
    }
    s_hw_pattern_task = NULL;
    vTaskDelete(NULL);
}

static inline void hbprobe_la_hw_pattern_i2c_scl(int level)
{
    gpio_set_level(s_la_loopback_gpios[0], level);
}

static inline void hbprobe_la_hw_pattern_i2c_sda(int level)
{
    gpio_set_level(s_la_loopback_gpios[1], level);
}

static void hbprobe_la_hw_pattern_i2c_delay(uint32_t half_period_us)
{
    esp_rom_delay_us(half_period_us);
}

static void hbprobe_la_hw_pattern_i2c_write_bit(bool bit, uint32_t half_period_us)
{
    hbprobe_la_hw_pattern_i2c_sda(bit ? 1 : 0);
    hbprobe_la_hw_pattern_i2c_delay(half_period_us);
    hbprobe_la_hw_pattern_i2c_scl(1);
    hbprobe_la_hw_pattern_i2c_delay(half_period_us);
    hbprobe_la_hw_pattern_i2c_scl(0);
}

static void hbprobe_la_hw_pattern_i2c_write_byte(uint8_t value,
                                                 uint32_t half_period_us)
{
    for (int bit = 7; bit >= 0; bit--) {
        hbprobe_la_hw_pattern_i2c_write_bit((value >> bit) & 1U,
                                            half_period_us);
    }
    hbprobe_la_hw_pattern_i2c_write_bit(false, half_period_us);
}

static void hbprobe_la_hw_pattern_i2c_start(uint32_t half_period_us)
{
    hbprobe_la_hw_pattern_i2c_sda(1);
    hbprobe_la_hw_pattern_i2c_scl(1);
    hbprobe_la_hw_pattern_i2c_delay(half_period_us);
    hbprobe_la_hw_pattern_i2c_sda(0);
    hbprobe_la_hw_pattern_i2c_delay(half_period_us);
    hbprobe_la_hw_pattern_i2c_scl(0);
}

static void hbprobe_la_hw_pattern_i2c_stop(uint32_t half_period_us)
{
    hbprobe_la_hw_pattern_i2c_sda(0);
    hbprobe_la_hw_pattern_i2c_delay(half_period_us);
    hbprobe_la_hw_pattern_i2c_scl(1);
    hbprobe_la_hw_pattern_i2c_delay(half_period_us);
    hbprobe_la_hw_pattern_i2c_sda(1);
    hbprobe_la_hw_pattern_i2c_delay(half_period_us);
}

static void hbprobe_la_hw_pattern_i2c_task(void *arg)
{
    (void)arg;
    const uint32_t clock_hz = s_hw_pattern_spi_clock_hz ?
        s_hw_pattern_spi_clock_hz : HBPROBE_LA_HW_PATTERN_DEFAULT_I2C_CLOCK_HZ;
    uint32_t half_period_us = 500000U / clock_hz;
    if (half_period_us == 0U) {
        half_period_us = 1U;
    }

    uint8_t seq = 0;
    while (!s_hw_pattern_task_stop) {
        hbprobe_la_hw_pattern_i2c_start(half_period_us);
        hbprobe_la_hw_pattern_i2c_write_byte(0xA0U, half_period_us);
        hbprobe_la_hw_pattern_i2c_write_byte(0x00U, half_period_us);
        hbprobe_la_hw_pattern_i2c_write_byte(seq, half_period_us);
        hbprobe_la_hw_pattern_i2c_write_byte((uint8_t)(seq ^ 0xA5U),
                                             half_period_us);
        hbprobe_la_hw_pattern_i2c_write_byte(0x5AU, half_period_us);
        hbprobe_la_hw_pattern_i2c_stop(half_period_us);
        s_hw_pattern_tx_bytes += 1U + HBPROBE_LA_HW_PATTERN_I2C_DATA_BYTES;
        seq++;
        esp_rom_delay_us(half_period_us * 8U);
        taskYIELD();
    }
    s_hw_pattern_task = NULL;
    vTaskDelete(NULL);
}

static uint32_t hbprobe_la_hw_pattern_uart_build_symbols(uint32_t baud)
{
    static const uint8_t tx[] = {
        0x55, 0x00, 0xFF, 0xA5, 0x5A, 0x33, 0xCC, 0x7E,
        0x81, 0x18, 0x42, 0x24, 0x66, 0x99, 0x0F, 0xF0,
    };
    if (baud == 0U) {
        baud = HBPROBE_LA_HW_PATTERN_DEFAULT_UART_BAUD;
    }
    uint32_t ticks = HBPROBE_LA_HW_PATTERN_UART_RMT_RESOLUTION_HZ / baud;
    if (ticks == 0U) {
        ticks = 1U;
    }
    uint32_t out = 0;
    for (uint32_t i = 0; i < sizeof(tx); i++) {
        uint16_t bits = (uint16_t)(1U << 9) | ((uint16_t)tx[i] << 1);
        for (uint32_t bit = 0; bit < 10U; bit += 2U) {
            uint32_t bit0 = (bits >> bit) & 1U;
            uint32_t bit1 = (bits >> (bit + 1U)) & 1U;
            s_hw_pattern_uart_symbols[out++] = (rmt_symbol_word_t) {
                .level0 = bit0,
                .duration0 = ticks,
                .level1 = bit1,
                .duration1 = ticks,
            };
        }
    }
    return out;
}

static void hbprobe_la_hw_pattern_stop(void)
{
    s_hw_pattern_enabled = false;
    s_hw_pattern_task_stop = true;
    for (uint32_t i = 0; s_hw_pattern_task != NULL && i < 200U; i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (s_hw_pattern_task != NULL) {
        vTaskDelete(s_hw_pattern_task);
        s_hw_pattern_task = NULL;
    }

    if (s_hw_pattern_spi_device != NULL) {
        (void)spi_bus_remove_device(s_hw_pattern_spi_device);
        s_hw_pattern_spi_device = NULL;
    }
    if (s_hw_pattern_spi_bus_ready) {
        (void)spi_bus_free(HBPROBE_LA_HW_PATTERN_SPI_HOST);
        s_hw_pattern_spi_bus_ready = false;
    }
    if (s_hw_pattern_counter_tx_unit != NULL) {
        (void)parlio_tx_unit_disable(s_hw_pattern_counter_tx_unit);
        (void)parlio_del_tx_unit(s_hw_pattern_counter_tx_unit);
        s_hw_pattern_counter_tx_unit = NULL;
    }
    heap_caps_free(s_hw_pattern_dynamic_payload);
    s_hw_pattern_dynamic_payload = NULL;
    s_hw_pattern_dynamic_payload_bytes = 0;
    s_hw_pattern_dynamic_payload_caps = 0;
    if (s_hw_pattern_rmt_channel != NULL) {
        (void)rmt_disable(s_hw_pattern_rmt_channel);
        (void)rmt_del_channel(s_hw_pattern_rmt_channel);
        s_hw_pattern_rmt_channel = NULL;
    }
    if (s_hw_pattern_rmt_encoder != NULL) {
        (void)rmt_del_encoder(s_hw_pattern_rmt_encoder);
        s_hw_pattern_rmt_encoder = NULL;
    }
    hbprobe_la_pattern_clock_stop();
    s_hw_pattern_kind = HBPROBE_LA_HW_PATTERN_KIND_NONE;
    hbprobe_la_hw_pattern_release_pins();
}

static esp_err_t hbprobe_la_hw_pattern_config(uint32_t selector, uint32_t value)
{
    if (s_hw_pattern_enabled) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (selector) {
	    case 1:
	        if (value != HBPROBE_LA_HW_PATTERN_KIND_SPI &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_UART &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_PWM &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_COUNTER &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_COUNTER12 &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_I2C &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_WALKING16 &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_COUNTER16 &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_GRAY16 &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK &&
	            value != HBPROBE_LA_HW_PATTERN_KIND_COUNTER8CLK) {
	            return ESP_ERR_INVALID_ARG;
	        }
        s_hw_pattern_requested_kind = value;
        return ESP_OK;
    case 2:
        if (value == 0U) {
            value = HBPROBE_LA_HW_PATTERN_DEFAULT_SPI_CLOCK_HZ;
        }
        s_hw_pattern_requested_spi_clock_hz = value;
        return ESP_OK;
    case 3:
        if (value == 0U) {
            value = HBPROBE_LA_HW_PATTERN_DEFAULT_UART_BAUD;
        }
        s_hw_pattern_requested_uart_baud = value;
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

static esp_err_t hbprobe_la_hw_pattern_start(uint32_t kind)
{
    if (kind == HBPROBE_LA_HW_PATTERN_KIND_NONE) {
        kind = s_hw_pattern_requested_kind;
    }
	    if (kind != HBPROBE_LA_HW_PATTERN_KIND_SPI &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_UART &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_PWM &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_COUNTER &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_COUNTER12 &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_I2C &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_WALKING16 &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_COUNTER16 &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_GRAY16 &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK &&
	        kind != HBPROBE_LA_HW_PATTERN_KIND_COUNTER8CLK) {
	        return ESP_ERR_INVALID_ARG;
	    }

    hbprobe_la_hw_pattern_stop();
    (void)hbprobe_la_pattern_stop();
    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_GPIO_ONLY, 0);
    s_hw_pattern_tx_bytes = 0;
    s_hw_pattern_error_count = 0;
    s_hw_pattern_last_error = (uint32_t)ESP_OK;
    s_hw_pattern_task_stop = false;
    s_hw_pattern_kind = kind;
    s_hw_pattern_spi_clock_hz = s_hw_pattern_requested_spi_clock_hz;
    s_hw_pattern_uart_baud = s_hw_pattern_requested_uart_baud;

    if (kind == HBPROBE_LA_HW_PATTERN_KIND_PWM) {
        esp_err_t ret = hbprobe_la_pattern_clock_start(s_hw_pattern_spi_clock_hz);
        s_hw_pattern_last_error = (uint32_t)ret;
        if (ret == ESP_OK) {
            s_hw_pattern_enabled = true;
        }
        return ret;
    }

    if (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER12 ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_WALKING16 ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER16 ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY16 ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK ||
        kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER8CLK) {
        if (s_hw_pattern_spi_clock_hz == 0U) {
            s_hw_pattern_spi_clock_hz = 10U * 1000U * 1000U;
        }
        uint32_t data_width = 4U;
        uint32_t payload_bytes = HBPROBE_LA_HW_PATTERN_COUNTER4_BYTES;
        const uint8_t *payload = s_hw_pattern_counter_payload;
        if (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER8CLK) {
            data_width = 8U;
            payload_bytes = 256U;
            for (uint32_t sample = 0; sample < payload_bytes; sample++) {
                s_hw_pattern_counter_payload[sample] = (uint8_t)sample;
            }
        } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER12) {
            data_width = 16U;
            payload_bytes = HBPROBE_LA_HW_PATTERN_COUNTER12_BYTES;
            for (uint32_t sample = 0; sample < HBPROBE_LA_HW_PATTERN_COUNTER12_SAMPLES; sample++) {
                uint16_t value = sample & ((1U << HBPROBE_LA_HW_PATTERN_COUNTER12_BITS) - 1U);
                s_hw_pattern_counter_payload[2U * sample] = (uint8_t)(value & 0xFFU);
                s_hw_pattern_counter_payload[2U * sample + 1U] = (uint8_t)(value >> 8U);
            }
        } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_WALKING16) {
            data_width = 16U;
            payload_bytes = HBPROBE_LA_HW_PATTERN_WALKING16_BYTES;
            for (uint32_t sample = 0; sample < HBPROBE_LA_HW_PATTERN_WALKING16_SAMPLES; sample++) {
                uint16_t value = (uint16_t)(1U << sample);
                s_hw_pattern_counter_payload[2U * sample] = (uint8_t)(value & 0xFFU);
                s_hw_pattern_counter_payload[2U * sample + 1U] = (uint8_t)(value >> 8U);
            }
        } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER16 ||
                   kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY16) {
            data_width = 16U;
            esp_err_t prep_ret = hbprobe_la_hw_pattern_prepare_counter_bits(
                16U, kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY16,
                &payload, &payload_bytes);
            if (prep_ret != ESP_OK) {
                s_hw_pattern_last_error = (uint32_t)prep_ret;
                return prep_ret;
            }
        } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK ||
                   kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK) {
            data_width = 16U;
            esp_err_t prep_ret = hbprobe_la_hw_pattern_prepare_counter_bits(
                HBPROBE_LA_HW_PATTERN_COUNTER15_BITS,
                kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK,
                &payload, &payload_bytes);
            if (prep_ret != ESP_OK) {
                s_hw_pattern_last_error = (uint32_t)prep_ret;
                return prep_ret;
            }
        } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK ||
                   kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK) {
            data_width = 16U;
            esp_err_t prep_ret = hbprobe_la_hw_pattern_prepare_counter_bits(
                HBPROBE_LA_HW_PATTERN_COUNTER14_BITS,
                kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK,
                &payload, &payload_bytes);
            if (prep_ret != ESP_OK) {
                s_hw_pattern_last_error = (uint32_t)prep_ret;
                return prep_ret;
            }
        } else if (kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK ||
                   kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK ||
                   kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK) {
            data_width = 16U;
            esp_err_t prep_ret =
                hbprobe_la_hw_pattern_prepare_density_payload(kind,
                                                              &payload,
                                                              &payload_bytes);
            if (prep_ret != ESP_OK) {
                s_hw_pattern_last_error = (uint32_t)prep_ret;
                return prep_ret;
            }
        } else {
            for (uint32_t i = 0; i < payload_bytes; i++) {
                const uint8_t lo = (uint8_t)((2U * i) & 0x0FU);
                const uint8_t hi = (uint8_t)((2U * i + 1U) & 0x0FU);
                s_hw_pattern_counter_payload[i] = (uint8_t)(lo | (hi << 4U));
            }
        }

        parlio_tx_unit_config_t tx_cfg = {
            .clk_src = PARLIO_CLK_SRC_DEFAULT,
            .clk_in_gpio_num = -1,
            .input_clk_src_freq_hz = 0,
            .output_clk_freq_hz = s_hw_pattern_spi_clock_hz,
            .data_width = data_width,
            .clk_out_gpio_num =
                (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER16 ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY16 ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK ||
                 kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER8CLK) ?
                HBPROBE_LA_HW_PATTERN_TX_CLK_OUT_GPIO : -1,
            .valid_gpio_num = -1,
            .trans_queue_depth = 2,
            .max_transfer_size = payload_bytes,
            .dma_burst_size = 16,
            .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
            .shift_edge = PARLIO_SHIFT_EDGE_POS,
        };
        if (tx_cfg.clk_out_gpio_num >= 0) {
            (void)gpio_set_drive_capability(tx_cfg.clk_out_gpio_num,
                                            GPIO_DRIVE_CAP_3);
        }
        for (uint32_t i = 0; i < PARLIO_TX_UNIT_MAX_DATA_WIDTH; i++) {
            tx_cfg.data_gpio_nums[i] = -1;
        }
        if (kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER12 ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_WALKING16 ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER16 ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY16 ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK ||
            kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER8CLK) {
            for (uint32_t i = 0; i < data_width; i++) {
                if ((kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER15CLK ||
                     kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY15CLK ||
                     kind == HBPROBE_LA_HW_PATTERN_KIND_COUNTER14CLK ||
                     kind == HBPROBE_LA_HW_PATTERN_KIND_GRAY14CLK ||
                     kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_LOWCLK ||
                     kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_MIXEDCLK ||
                     kind == HBPROBE_LA_HW_PATTERN_KIND_DENSITY_HIGHCLK) &&
                    i == 15U) {
                    continue;
                }
                tx_cfg.data_gpio_nums[i] = s_la_counter12_gpios[i];
                if (s_la_counter12_gpios[i] >= 0) {
                    (void)gpio_set_drive_capability(s_la_counter12_gpios[i],
                                                    GPIO_DRIVE_CAP_3);
                }
            }
        } else {
            for (uint32_t i = 0; i < 4; i++) {
                tx_cfg.data_gpio_nums[i] = s_la_loopback_gpios[i];
                (void)gpio_set_drive_capability(s_la_loopback_gpios[i],
                                                GPIO_DRIVE_CAP_3);
            }
        }

        esp_err_t ret = parlio_new_tx_unit(&tx_cfg, &s_hw_pattern_counter_tx_unit);
        if (ret != ESP_OK) {
            s_hw_pattern_last_error = (uint32_t)ret;
            return ret;
        }
        ret = parlio_tx_unit_enable(s_hw_pattern_counter_tx_unit);
        if (ret != ESP_OK) {
            s_hw_pattern_last_error = (uint32_t)ret;
            hbprobe_la_hw_pattern_stop();
            return ret;
        }
        parlio_transmit_config_t trans_cfg = {
            .idle_value = 0,
            .flags = {
                .loop_transmission = true,
            },
        };
        ret = esp_cache_msync((void *)payload, payload_bytes,
                              ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        if (ret != ESP_OK) {
            s_hw_pattern_last_error = (uint32_t)ret;
            hbprobe_la_hw_pattern_stop();
            return ret;
        }
        ret = parlio_tx_unit_transmit(s_hw_pattern_counter_tx_unit,
                                      payload,
                                      payload_bytes * 8U,
                                      &trans_cfg);
        if (ret != ESP_OK) {
            s_hw_pattern_last_error = (uint32_t)ret;
            hbprobe_la_hw_pattern_stop();
            return ret;
        }
        s_hw_pattern_tx_bytes = payload_bytes;
        s_hw_pattern_enabled = true;
        return ESP_OK;
    }

	    if (kind == HBPROBE_LA_HW_PATTERN_KIND_SPI) {
	        (void)gpio_set_drive_capability(s_la_loopback_gpios[0], GPIO_DRIVE_CAP_3);
        (void)gpio_set_drive_capability(s_la_loopback_gpios[1], GPIO_DRIVE_CAP_3);
        (void)gpio_set_drive_capability(s_la_loopback_gpios[2], GPIO_DRIVE_CAP_3);
        const gpio_config_t idle_cfg = {
            .pin_bit_mask = BIT64(s_la_loopback_gpios[3]),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        (void)gpio_config(&idle_cfg);
        (void)gpio_set_level(s_la_loopback_gpios[3], 0);

        spi_bus_config_t bus_cfg = {
            .mosi_io_num = s_la_loopback_gpios[2],
            .miso_io_num = -1,
            .sclk_io_num = s_la_loopback_gpios[1],
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = 256,
        };
        esp_err_t ret = spi_bus_initialize(HBPROBE_LA_HW_PATTERN_SPI_HOST,
                                           &bus_cfg, SPI_DMA_CH_AUTO);
        if (ret != ESP_OK) {
            s_hw_pattern_last_error = (uint32_t)ret;
            return ret;
        }
        s_hw_pattern_spi_bus_ready = true;

        spi_device_interface_config_t dev_cfg = {
            .clock_speed_hz = (int)s_hw_pattern_spi_clock_hz,
            .mode = 0,
            .spics_io_num = s_la_loopback_gpios[0],
            .queue_size = 4,
        };
        ret = spi_bus_add_device(HBPROBE_LA_HW_PATTERN_SPI_HOST,
                                 &dev_cfg, &s_hw_pattern_spi_device);
        if (ret != ESP_OK) {
            s_hw_pattern_last_error = (uint32_t)ret;
            hbprobe_la_hw_pattern_stop();
            return ret;
        }
        BaseType_t task_ret = xTaskCreatePinnedToCore(hbprobe_la_hw_pattern_spi_task,
                                                      "la_hw_spi", 4096, NULL, 4,
                                                      &s_hw_pattern_task, 0);
        if (task_ret != pdPASS) {
            s_hw_pattern_last_error = (uint32_t)ESP_ERR_NO_MEM;
            hbprobe_la_hw_pattern_stop();
            return ESP_ERR_NO_MEM;
        }
        s_hw_pattern_enabled = true;
	        return ESP_OK;
	    }

	    if (kind == HBPROBE_LA_HW_PATTERN_KIND_I2C) {
	        if (s_hw_pattern_spi_clock_hz == 0U) {
	            s_hw_pattern_spi_clock_hz = HBPROBE_LA_HW_PATTERN_DEFAULT_I2C_CLOCK_HZ;
	        }
	        if (s_hw_pattern_spi_clock_hz > 500U * 1000U) {
	            s_hw_pattern_spi_clock_hz = 500U * 1000U;
	        }
	        const gpio_config_t i2c_cfg = {
	            .pin_bit_mask = BIT64(s_la_loopback_gpios[0]) |
	                            BIT64(s_la_loopback_gpios[1]) |
	                            BIT64(s_la_loopback_gpios[2]) |
	                            BIT64(s_la_loopback_gpios[3]),
	            .mode = GPIO_MODE_OUTPUT,
	            .pull_up_en = GPIO_PULLUP_DISABLE,
	            .pull_down_en = GPIO_PULLDOWN_DISABLE,
	            .intr_type = GPIO_INTR_DISABLE,
	        };
	        esp_err_t ret = gpio_config(&i2c_cfg);
	        if (ret != ESP_OK) {
	            s_hw_pattern_last_error = (uint32_t)ret;
	            return ret;
	        }
	        for (uint32_t i = 0; i < 4; i++) {
	            (void)gpio_set_drive_capability(s_la_loopback_gpios[i],
	                                            GPIO_DRIVE_CAP_3);
	        }
	        hbprobe_la_hw_pattern_i2c_scl(1);
	        hbprobe_la_hw_pattern_i2c_sda(1);
	        (void)gpio_set_level(s_la_loopback_gpios[2], 0);
	        (void)gpio_set_level(s_la_loopback_gpios[3], 0);

	        BaseType_t task_ret = xTaskCreatePinnedToCore(hbprobe_la_hw_pattern_i2c_task,
	                                                      "la_hw_i2c", 4096, NULL, 4,
	                                                      &s_hw_pattern_task, 0);
	        if (task_ret != pdPASS) {
	            s_hw_pattern_last_error = (uint32_t)ESP_ERR_NO_MEM;
	            hbprobe_la_hw_pattern_stop();
	            return ESP_ERR_NO_MEM;
	        }
	        s_hw_pattern_enabled = true;
	        return ESP_OK;
	    }

	    uint32_t symbol_count =
	        hbprobe_la_hw_pattern_uart_build_symbols(s_hw_pattern_uart_baud);
    rmt_tx_channel_config_t rmt_cfg = {
        .gpio_num = s_la_loopback_gpios[0],
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = HBPROBE_LA_HW_PATTERN_UART_RMT_RESOLUTION_HZ,
        .mem_block_symbols = 128,
        .trans_queue_depth = 1,
        .intr_priority = 0,
        .flags = {
            .init_level = 1,
        },
    };
    esp_err_t ret = rmt_new_tx_channel(&rmt_cfg, &s_hw_pattern_rmt_channel);
    if (ret != ESP_OK) {
        s_hw_pattern_last_error = (uint32_t)ret;
        return ret;
    }
    rmt_copy_encoder_config_t encoder_cfg = {};
    ret = rmt_new_copy_encoder(&encoder_cfg, &s_hw_pattern_rmt_encoder);
    if (ret != ESP_OK) {
        s_hw_pattern_last_error = (uint32_t)ret;
        hbprobe_la_hw_pattern_stop();
        return ret;
    }
    ret = rmt_enable(s_hw_pattern_rmt_channel);
    if (ret != ESP_OK) {
        s_hw_pattern_last_error = (uint32_t)ret;
        hbprobe_la_hw_pattern_stop();
        return ret;
    }
    for (uint32_t i = 1; i < 4; i++) {
        const gpio_config_t idle_cfg = {
            .pin_bit_mask = BIT64(s_la_loopback_gpios[i]),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        (void)gpio_config(&idle_cfg);
        (void)gpio_set_level(s_la_loopback_gpios[i], 0);
    }
    rmt_transmit_config_t tx_cfg = {
        .loop_count = -1,
        .flags = {
            .eot_level = 1,
        },
    };
    ret = rmt_transmit(s_hw_pattern_rmt_channel, s_hw_pattern_rmt_encoder,
                       s_hw_pattern_uart_symbols,
                       symbol_count * sizeof(s_hw_pattern_uart_symbols[0]),
                       &tx_cfg);
    if (ret != ESP_OK) {
        s_hw_pattern_last_error = (uint32_t)ret;
        hbprobe_la_hw_pattern_stop();
        return ret;
    }
    s_hw_pattern_tx_bytes = HBPROBE_LA_HW_PATTERN_UART_PAYLOAD_BYTES;
    s_hw_pattern_enabled = true;
    return ESP_OK;
}

static void hbprobe_la_hw_pattern_get_info(hbprobe_la_hw_pattern_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_HW_PATTERN_MAGIC;
    info->version = HBPROBE_LA_VERSION;
    info->enabled = s_hw_pattern_enabled ? 1U : 0U;
    info->kind = s_hw_pattern_kind;
    info->gpio0 = s_la_loopback_gpios[0];
    info->gpio1 = s_la_loopback_gpios[1];
    info->gpio2 = s_la_loopback_gpios[2];
    info->gpio3 = s_la_loopback_gpios[3];
    info->spi_clock_hz = s_hw_pattern_spi_clock_hz;
    info->uart_baud = s_hw_pattern_uart_baud;
    info->tx_bytes = s_hw_pattern_tx_bytes;
    info->error_count = s_hw_pattern_error_count;
    info->last_error = s_hw_pattern_last_error;
    info->task_running = s_hw_pattern_task != NULL ? 1U : 0U;
}

static void hbprobe_la_pattern_drive(uint32_t value_mask)
{
    value_mask &= 0x0FU;
    if (s_pattern_dedicated_ready) {
        dedic_gpio_cpu_ll_write_all(value_mask << s_pattern_dedicated_out_offset);
        s_pattern_value_mask = value_mask;
        return;
    }

    uint32_t set_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        set_mask |= ((value_mask >> i) & 1U) << s_la_loopback_gpios[i];
    }
    GPIO.out.val = (GPIO.out.val & ~HBPROBE_LA_PATTERN_GPIO_MASK) | set_mask;
    s_pattern_value_mask = value_mask;
}

static uint32_t hbprobe_la_pattern_next_value(void)
{
    uint32_t value;
    switch (s_pattern_mode) {
    case HBPROBE_LA_PATTERN_ALT_5A:
        value = (s_pattern_step & 1U) ? 0x0AU : 0x05U;
        break;
    case HBPROBE_LA_PATTERN_COUNTER:
        value = s_pattern_step & 0x0FU;
        break;
    case HBPROBE_LA_PATTERN_WALKING:
        value = 1U << (s_pattern_step & 3U);
        break;
    default:
        value = 0;
        break;
    }
    s_pattern_step++;
    return value;
}

static void hbprobe_la_pattern_timer_cb(void *arg)
{
    (void)arg;
    hbprobe_la_pattern_drive(hbprobe_la_pattern_next_value());
}

static void hbprobe_la_pattern_task(void *arg)
{
    const uint32_t period_us = (uint32_t)(uintptr_t)arg;
    uint32_t yield_counter = 0;
    while (!s_pattern_task_stop) {
        esp_rom_delay_us(period_us);
        if (!s_pattern_task_stop) {
            hbprobe_la_pattern_drive(hbprobe_la_pattern_next_value());
        }
        yield_counter++;
        if ((yield_counter & 0x3FFU) == 0) {
            vTaskDelay(pdMS_TO_TICKS(1));
        } else {
            taskYIELD();
        }
    }
    s_pattern_task = NULL;
    vTaskDelete(NULL);
}

static void hbprobe_la_pattern_dedicated_release(void)
{
    if (s_pattern_dedicated_bundle != NULL) {
        (void)dedic_gpio_del_bundle(s_pattern_dedicated_bundle);
        s_pattern_dedicated_bundle = NULL;
    }
    s_pattern_dedicated_out_mask = 0;
    s_pattern_dedicated_out_offset = 0;
    s_pattern_dedicated_ready = false;
}

static esp_err_t hbprobe_la_pattern_dedicated_try_init(void)
{
    hbprobe_la_pattern_dedicated_release();
    if (hbprobe_dedicated_io_ready()) {
        s_pattern_dedicated_init_err = ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }

    const int gpio_array[] = {
        s_la_loopback_gpios[0],
        s_la_loopback_gpios[1],
        s_la_loopback_gpios[2],
        s_la_loopback_gpios[3],
    };
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = gpio_array,
        .array_size = 4,
        .flags = {
            .out_en = 1,
        },
    };

    esp_err_t ret = dedic_gpio_new_bundle(&config, &s_pattern_dedicated_bundle);
    if (ret != ESP_OK) {
        s_pattern_dedicated_init_err = ret;
        hbprobe_la_pattern_dedicated_release();
        return ret;
    }

    ret = dedic_gpio_get_out_mask(s_pattern_dedicated_bundle, &s_pattern_dedicated_out_mask);
    if (ret != ESP_OK) {
        s_pattern_dedicated_init_err = ret;
        hbprobe_la_pattern_dedicated_release();
        return ret;
    }
    ret = dedic_gpio_get_out_offset(s_pattern_dedicated_bundle, &s_pattern_dedicated_out_offset);
    if (ret != ESP_OK) {
        s_pattern_dedicated_init_err = ret;
        hbprobe_la_pattern_dedicated_release();
        return ret;
    }

    if (s_pattern_dedicated_out_mask != 0x0FU || s_pattern_dedicated_out_offset != 0) {
        s_pattern_dedicated_init_err = ESP_ERR_NOT_SUPPORTED;
        hbprobe_la_pattern_dedicated_release();
        return ESP_ERR_NOT_SUPPORTED;
    }

    dedic_gpio_cpu_ll_enable_output(s_pattern_dedicated_out_mask);
    s_pattern_dedicated_ready = true;
    s_pattern_dedicated_init_err = ESP_OK;
    return ESP_OK;
}

static esp_err_t hbprobe_la_pattern_stop(void)
{
    hbprobe_la_pattern_clock_stop();

    if (s_pattern_timer != NULL) {
        (void)esp_timer_stop(s_pattern_timer);
    }
    s_pattern_task_stop = true;
    for (uint32_t i = 0; s_pattern_task != NULL && i < 100; i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (s_pattern_task != NULL) {
        return ESP_ERR_TIMEOUT;
    }
    hbprobe_la_pattern_dedicated_release();
    s_pattern_enabled = false;
    s_pattern_mode = HBPROBE_LA_PATTERN_OFF;
    s_pattern_frequency_hz = 0;
    s_pattern_value_mask = 0;

    uint64_t pin_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        pin_mask |= BIT64(s_la_loopback_gpios[i]);
    }
    const gpio_config_t input_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&input_cfg);
    if (ret != ESP_OK) {
        return ret;
    }
    s_loopback_enabled = false;
    s_loopback_value_mask = 0;
    return ESP_OK;
}

static esp_err_t hbprobe_la_pattern_start(uint32_t mode, uint32_t frequency_hz)
{
    if (mode < HBPROBE_LA_PATTERN_ALT_5A || mode > HBPROBE_LA_PATTERN_WALKING) {
        return ESP_ERR_INVALID_ARG;
    }
    if (frequency_hz == 0) {
        frequency_hz = 1000U;
    }
    if (frequency_hz > 50000U) {
        frequency_hz = 50000U;
    }

    (void)hbprobe_la_pattern_stop();
    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_GPIO_ONLY, 0);

    uint64_t pin_mask = 0;
    for (uint32_t i = 0; i < 4; i++) {
        pin_mask |= BIT64(s_la_loopback_gpios[i]);
    }
    const gpio_config_t output_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&output_cfg);
    if (ret != ESP_OK) {
        return ret;
    }
    for (uint32_t i = 0; i < 4; i++) {
        (void)gpio_set_drive_capability(s_la_loopback_gpios[i], GPIO_DRIVE_CAP_1);
    }
    (void)hbprobe_la_pattern_dedicated_try_init();

    s_pattern_mode = mode;
    s_pattern_frequency_hz = frequency_hz;
    s_pattern_step = 0;
    hbprobe_la_pattern_drive(hbprobe_la_pattern_next_value());
    s_pattern_enabled = true;
    s_loopback_enabled = false;
    s_loopback_value_mask = 0;

    uint32_t period_us = 1000000U / frequency_hz;
    if (period_us == 0) {
        period_us = 1;
    }

    if (s_pattern_dedicated_ready) {
        s_pattern_task_stop = false;
        BaseType_t task_ret = xTaskCreatePinnedToCore(hbprobe_la_pattern_task,
                                                      "la_pattern",
                                                      2048,
                                                      (void *)(uintptr_t)period_us,
                                                      tskIDLE_PRIORITY + 1,
                                                      &s_pattern_task,
                                                      xPortGetCoreID());
        if (task_ret != pdPASS) {
            (void)hbprobe_la_pattern_stop();
            return ESP_ERR_NO_MEM;
        }
    } else {
        if (s_pattern_timer == NULL) {
            const esp_timer_create_args_t timer_args = {
                .callback = hbprobe_la_pattern_timer_cb,
                .name = "la_pattern",
            };
            ret = esp_timer_create(&timer_args, &s_pattern_timer);
            if (ret != ESP_OK) {
                (void)hbprobe_la_pattern_stop();
                return ret;
            }
        }

        ret = esp_timer_start_periodic(s_pattern_timer, period_us);
        if (ret != ESP_OK) {
            (void)hbprobe_la_pattern_stop();
            return ret;
        }
    }
    return ESP_OK;
}

static void hbprobe_la_pattern_get_info(hbprobe_la_pattern_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_LA_PATTERN_MAGIC;
    info->version = HBPROBE_LA_VERSION;
    info->enabled = s_pattern_enabled ? 1U : 0U;
    info->mode = s_pattern_mode;
    info->frequency_hz = s_pattern_frequency_hz;
    info->value_mask = s_pattern_value_mask;
    info->step = s_pattern_step;
    info->gpio0 = s_la_loopback_gpios[0];
    info->gpio1 = s_la_loopback_gpios[1];
    info->gpio2 = s_la_loopback_gpios[2];
    info->gpio3 = s_la_loopback_gpios[3];
    info->dedicated_enabled = s_pattern_dedicated_ready ? 1U : 0U;
    info->dedicated_out_mask = s_pattern_dedicated_out_mask;
    info->dedicated_out_offset = s_pattern_dedicated_out_offset;
    info->dedicated_init_err = (int32_t)s_pattern_dedicated_init_err;
}

static void hbprobe_la_prle_bench_get_info(hbprobe_la_prle_bench_info_t *info)
{
    hbprobe_la_prle_bench_info_t snapshot = s_prle_info;
    uint32_t elapsed_us = snapshot.capture_elapsed_us;
    if (elapsed_us == 0U && s_prle_start_us != 0ULL) {
        uint64_t now = (uint64_t)esp_timer_get_time();
        if (now > s_prle_start_us) {
            uint64_t elapsed = now - s_prle_start_us;
            elapsed_us = elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
        }
    }
    snapshot.active = (s_active &&
                       s_bench_mode == HBPROBE_LA_BENCH_PARLIO_RLE_PSRAM) ? 1U : 0U;
    snapshot.done = s_prle_info.done;
    snapshot.partial_callback_count = s_counters.partial_callback_count;
    snapshot.partial_min_bytes =
        s_counters.partial_min_bytes == UINT32_MAX ? 0U : s_counters.partial_min_bytes;
    snapshot.partial_avg_bytes =
        s_counters.partial_callback_count ?
        (uint32_t)(s_counters.partial_total_bytes /
                   s_counters.partial_callback_count) : 0U;
    snapshot.partial_max_bytes = s_counters.partial_max_bytes;
    snapshot.capture_elapsed_us = elapsed_us;
    if (s_counters.partial_callback_count != 0U) {
        const uint64_t cpu_hz = esp_clk_cpu_freq();
        snapshot.callback_avg_us =
            cpu_hz ? (uint32_t)((s_counters.callback_total_cycles * 1000000ULL) /
                                (cpu_hz * s_counters.partial_callback_count)) : 0U;
        snapshot.callback_max_us =
            cpu_hz ? (uint32_t)(((uint64_t)s_counters.callback_max_cycles * 1000000ULL) /
                                cpu_hz) : 0U;
    }
    snapshot.observed_bytes_per_sec = hbprobe_la_rate_u64(snapshot.bytes_observed, elapsed_us);
    snapshot.copied_bytes_per_sec = hbprobe_la_rate_u64(snapshot.bytes_copied, elapsed_us);
    snapshot.encoded_bytes_per_sec = hbprobe_la_rate_u64(snapshot.raw_bytes_encoded, elapsed_us);
    snapshot.written_bytes_per_sec = hbprobe_la_rate_u64(snapshot.bytes_written, elapsed_us);
    snapshot.stop_requested = s_prle_stop_requested ? 1U : snapshot.stop_requested;
    snapshot.stop_completed = s_prle_stop_completed ? 1U : snapshot.stop_completed;
    snapshot.direct_mode = s_prle_requested_mode;
    if (s_prle_direct_payload_bytes != 0U) {
        snapshot.direct_payload_bytes = s_prle_direct_payload_bytes;
    }
    if (s_prle_direct_block_bytes != 0U) {
        snapshot.direct_block_bytes = s_prle_direct_block_bytes;
    }
    if (s_prle_direct_block_count != 0U) {
        snapshot.direct_block_count = s_prle_direct_block_count;
    }
    if (s_prle_direct_completed_blocks != 0U) {
        snapshot.direct_completed_blocks = s_prle_direct_completed_blocks;
    }
    if (s_prle_direct_encoded_blocks != 0U) {
        snapshot.direct_encoded_blocks = s_prle_direct_encoded_blocks;
    }
    uint32_t active_pairs =
        snapshot.active_channels >= HBPROBE_LA_CHANNEL_COUNT ?
        (HBPROBE_LA_CHANNEL_COUNT / 2U) :
        ((snapshot.active_channels + 1U) / 2U);
    if (active_pairs > HBPROBE_LA_CHANNEL_COUNT / 2U) {
        active_pairs = HBPROBE_LA_CHANNEL_COUNT / 2U;
    }
    const uint32_t all_pairs_mask =
        active_pairs >= HBPROBE_LA_CHANNEL_COUNT / 2U ?
        ((1UL << (HBPROBE_LA_CHANNEL_COUNT / 2U)) - 1UL) :
        ((1UL << active_pairs) - 1UL);
    snapshot.pair_policy_raw_mask = s_prle_requested_pair_raw_mask & all_pairs_mask;
    snapshot.pair_policy_mix_mask = all_pairs_mask & ~snapshot.pair_policy_raw_mask;
    snapshot.last_entropy_raw_mask &= all_pairs_mask;
    snapshot.last_user_raw_mask &= all_pairs_mask;
    if (hbprobe_la_prle_direct_mode() &&
        snapshot.direct_block_bytes != 0U && snapshot.direct_block_count != 0U) {
        snapshot.raw_block_bytes = snapshot.direct_block_bytes;
        snapshot.raw_block_count = snapshot.direct_block_count;
        snapshot.rx_bytes = snapshot.direct_block_bytes;
    } else {
        snapshot.raw_block_bytes = HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES;
        snapshot.raw_block_count = HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_COUNT;
        snapshot.rx_bytes = HBPROBE_LA_PRLE_BENCH_RAW_BLOCK_BYTES;
    }
    if (snapshot.active) {
        snapshot.psram_buffer_bytes = s_prle_psram_bytes;
    }
    snapshot.internal_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    snapshot.internal_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    snapshot.psram_free_bytes =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    snapshot.psram_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (snapshot.min_frame_bytes == UINT32_MAX) {
        snapshot.min_frame_bytes = 0U;
    }
    if (s_prle_psram_block_bytes != 0U) {
        snapshot.psram_block_bytes = s_prle_psram_block_bytes;
        snapshot.psram_block_header_bytes = HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES;
        snapshot.psram_block_payload_bytes = s_prle_psram_block_payload_bytes;
        snapshot.psram_block_count = s_prle_psram_block_count;
        snapshot.psram_block_write_index = s_prle_psram_block_write_index;
        snapshot.psram_block_ready_count = s_prle_psram_block_ready_count;
        snapshot.psram_block_free_count = s_prle_psram_block_free_count;
        snapshot.psram_block_filling =
            hbprobe_la_prle_block_filling_status() ? 1U : 0U;
        snapshot.psram_block_finalized_count = s_prle_psram_block_finalized_count;
        snapshot.psram_block_header_write_count = s_prle_psram_block_header_write_count;
        snapshot.psram_block_header_error_count = s_prle_psram_block_header_error_count;
        snapshot.psram_block_frame_split_count = s_prle_psram_block_frame_split_count;
        snapshot.psram_block_padding_bytes = s_prle_psram_block_padding_bytes;
        snapshot.psram_block_overflow_count = s_prle_psram_block_overflow_count;
        if (snapshot.psram_full_stop_threshold_blocks == 0U) {
            snapshot.psram_full_stop_threshold_blocks =
                hbprobe_la_prle_psram_full_stop_threshold();
        }
    }
    snapshot.usb_stream_active = s_prle_usb_stream_active ? 1U : 0U;
    snapshot.usb_stream_ep_count = s_prle_usb_stream_ep_count;
    snapshot.usb_stream_ready_count = s_prle_psram_block_ready_count;
    snapshot.usb_stream_inflight_count = hbprobe_la_prle_usb_stream_inflight_count();
    snapshot.usb_stream_submit_count = s_prle_usb_stream_submit_count;
    snapshot.usb_stream_complete_count = s_prle_usb_stream_complete_count;
    snapshot.usb_stream_claim_fail_count = s_prle_usb_stream_claim_fail_count;
    snapshot.usb_stream_xfer_fail_count = s_prle_usb_stream_xfer_fail_count;
    snapshot.usb_stream_stale_complete_count = s_prle_usb_stream_stale_complete_count;
    snapshot.usb_stream_inflight_mask = hbprobe_la_prle_usb_stream_inflight_mask();
    snapshot.usb_stream_current_block = s_prle_usb_stream_current_block;
    snapshot.usb_stream_block_bytes = s_prle_psram_block_bytes;
    snapshot.usb_stream_cache_sync_count = s_prle_usb_stream_cache_sync_count;
    snapshot.usb_stream_cache_sync_avg_us =
        s_prle_usb_stream_cache_sync_count ?
        (uint32_t)(s_prle_usb_stream_cache_sync_total_us /
                   s_prle_usb_stream_cache_sync_count) : 0U;
    snapshot.usb_stream_cache_sync_max_us = s_prle_usb_stream_cache_sync_max_us;
    snapshot.usb_stream_last_error = s_prle_usb_stream_last_error;
    uint32_t seq_count = 0;
    uint32_t seq_first_low = 0;
    uint32_t seq_last_low = 0;
    uint32_t seq_missing_count = 0;
    uint32_t seq_error_count = 0;
    uint32_t seq_duplicate_count = 0;
    hbprobe_la_prle_sequence_diag_snapshot(
        &s_prle_seq_ready,
        &seq_count,
        &seq_first_low,
        &seq_last_low,
        &seq_missing_count,
        &seq_error_count,
        &seq_duplicate_count);
    snapshot.prle_seq_ready_count = seq_count;
    snapshot.prle_seq_ready_first_low = seq_first_low;
    snapshot.prle_seq_ready_last_low = seq_last_low;
    snapshot.prle_seq_ready_missing_count = seq_missing_count;
    snapshot.prle_seq_ready_error_count = seq_error_count;
    snapshot.prle_seq_ready_duplicate_count = seq_duplicate_count;
    seq_count = 0;
    seq_first_low = 0;
    seq_last_low = 0;
    seq_missing_count = 0;
    seq_error_count = 0;
    seq_duplicate_count = 0;
    hbprobe_la_prle_sequence_diag_snapshot(
        &s_prle_seq_submit,
        &seq_count,
        &seq_first_low,
        &seq_last_low,
        &seq_missing_count,
        &seq_error_count,
        &seq_duplicate_count);
    snapshot.prle_seq_submit_count = seq_count;
    snapshot.prle_seq_submit_first_low = seq_first_low;
    snapshot.prle_seq_submit_last_low = seq_last_low;
    snapshot.prle_seq_submit_missing_count = seq_missing_count;
    snapshot.prle_seq_submit_error_count = seq_error_count;
    snapshot.prle_seq_submit_duplicate_count = seq_duplicate_count;
    seq_count = 0;
    seq_first_low = 0;
    seq_last_low = 0;
    seq_missing_count = 0;
    seq_error_count = 0;
    seq_duplicate_count = 0;
    hbprobe_la_prle_sequence_diag_snapshot(
        &s_prle_seq_complete,
        &seq_count,
        &seq_first_low,
        &seq_last_low,
        &seq_missing_count,
        &seq_error_count,
        &seq_duplicate_count);
    snapshot.prle_seq_complete_count = seq_count;
    snapshot.prle_seq_complete_first_low = seq_first_low;
    snapshot.prle_seq_complete_last_low = seq_last_low;
    snapshot.prle_seq_complete_missing_count = seq_missing_count;
    snapshot.prle_seq_complete_error_count = seq_error_count;
    snapshot.prle_seq_complete_duplicate_count = seq_duplicate_count;
    snapshot.usb_stream_inflight_seq0_low =
        s_prle_usb_stream_inflight_sequence[0] == UINT64_MAX ?
        UINT32_MAX : (uint32_t)s_prle_usb_stream_inflight_sequence[0];
    snapshot.usb_stream_inflight_seq1_low =
        s_prle_usb_stream_inflight_sequence[1] == UINT64_MAX ?
        UINT32_MAX : (uint32_t)s_prle_usb_stream_inflight_sequence[1];
    const uint32_t hot_cpu_hz = (uint32_t)esp_clk_cpu_freq();
    snapshot.hot_tick_cpu_hz = hot_cpu_hz;
    snapshot.hot_tick_ring_count = s_prle_hot_tick_count;
    snapshot.hot_tick_ring_write_index = s_prle_hot_tick_write_index;
    const uint64_t hot_raw_bps =
        (uint64_t)snapshot.sample_rate_hz * 2ULL;
    snapshot.hot_block_interval_us =
        hot_raw_bps && snapshot.raw_block_bytes ?
        (uint32_t)(((uint64_t)snapshot.raw_block_bytes * 1000000ULL) /
                   hot_raw_bps) : 0U;
    snapshot.hot_isr_direct_queue_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_ISR_DIRECT_QUEUE,
                                   hot_cpu_hz);
    snapshot.hot_isr_direct_queue_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_ISR_DIRECT_QUEUE,
                                   hot_cpu_hz);
    snapshot.hot_raw_msync_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_RAW_MSYNC, hot_cpu_hz);
    snapshot.hot_raw_msync_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_RAW_MSYNC, hot_cpu_hz);
    snapshot.hot_pair_encode_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_PAIR_ENCODE, hot_cpu_hz);
    snapshot.hot_pair_encode_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_PAIR_ENCODE, hot_cpu_hz);
    snapshot.hot_pair_local_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_PAIR_LOCAL, hot_cpu_hz);
    snapshot.hot_pair_local_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_PAIR_LOCAL, hot_cpu_hz);
    snapshot.hot_pair_wait_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_PAIR_WAIT, hot_cpu_hz);
    snapshot.hot_pair_wait_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_PAIR_WAIT, hot_cpu_hz);
    snapshot.hot_frame_compact_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_FRAME_COMPACT,
                                   hot_cpu_hz);
    snapshot.hot_frame_compact_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_FRAME_COMPACT,
                                   hot_cpu_hz);
    snapshot.hot_append_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_APPEND, hot_cpu_hz);
    snapshot.hot_append_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_APPEND, hot_cpu_hz);
    snapshot.hot_stage_acquire_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_STAGE_ACQUIRE,
                                   hot_cpu_hz);
    snapshot.hot_stage_acquire_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_STAGE_ACQUIRE,
                                   hot_cpu_hz);
    snapshot.hot_stage_copy_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_STAGE_COPY, hot_cpu_hz);
    snapshot.hot_stage_copy_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_STAGE_COPY, hot_cpu_hz);
    snapshot.hot_stage_finalize_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_STAGE_FINALIZE,
                                   hot_cpu_hz);
    snapshot.hot_stage_finalize_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_STAGE_FINALIZE,
                                   hot_cpu_hz);
    snapshot.hot_psram_writer_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_PSRAM_WRITER,
                                   hot_cpu_hz);
    snapshot.hot_psram_writer_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_PSRAM_WRITER,
                                   hot_cpu_hz);
    snapshot.hot_usb_submit_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_USB_SUBMIT,
                                   hot_cpu_hz);
    snapshot.hot_usb_submit_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_USB_SUBMIT,
                                   hot_cpu_hz);
    if (snapshot.hot_block_interval_us != 0U) {
        snapshot.hot_total_over_interval_x1000 =
            (uint32_t)(((uint64_t)snapshot.total_avg_us * 1000ULL) /
                       snapshot.hot_block_interval_us);
        snapshot.hot_encode_over_interval_x1000 =
            (uint32_t)(((uint64_t)snapshot.encode_avg_us * 1000ULL) /
                       snapshot.hot_block_interval_us);
        snapshot.hot_append_over_interval_x1000 =
            (uint32_t)(((uint64_t)snapshot.hot_append_avg_us * 1000ULL) /
                       snapshot.hot_block_interval_us);
    }
    snapshot.hot_pair_worker_enabled = s_prle_hot_pair_worker_used;
    snapshot.hot_pair_worker_timeout_count = s_prle_hot_pair_worker_timeout_count;
    snapshot.hot_stage_acquire_fail_count = s_prle_hot_stage_acquire_fail_count;
    snapshot.entropy_precheck_sample_words = HBPROBE_LA_PRLE_ENTROPY_SAMPLE_WORDS;
    snapshot.entropy_precheck_ratio_num = HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_NUM;
    snapshot.entropy_precheck_ratio_den = HBPROBE_LA_PRLE_ENTROPY_RAW_RATIO_DEN;
    snapshot.entropy_precheck_count = s_prle_entropy_precheck_count;
    snapshot.entropy_precheck_raw_forced_count =
        s_prle_entropy_precheck_raw_forced_count;
    snapshot.entropy_precheck_rle_allowed_count =
        s_prle_entropy_precheck_rle_allowed_count;
    snapshot.entropy_precheck_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_PAIR_ENTROPY_PRECHECK,
                                   hot_cpu_hz);
    snapshot.entropy_precheck_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_PAIR_ENTROPY_PRECHECK,
                                   hot_cpu_hz);
    snapshot.profile_pair_rle_emit_count = s_prle_profile_pair_rle_emit_count;
    snapshot.profile_pair_rle_emit_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_PAIR_RLE_EMIT,
                                   hot_cpu_hz);
    snapshot.profile_pair_rle_emit_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_PAIR_RLE_EMIT,
                                   hot_cpu_hz);
    snapshot.profile_pair_rle_abort_count = s_prle_profile_pair_rle_abort_count;
    snapshot.profile_pair_raw_emit_count = s_prle_profile_pair_raw_emit_count;
    snapshot.profile_pair_raw_emit_avg_us =
        hbprobe_la_prle_hot_avg_us(HBPROBE_LA_PRLE_HOT_PAIR_RAW_EMIT,
                                   hot_cpu_hz);
    snapshot.profile_pair_raw_emit_max_us =
        hbprobe_la_prle_hot_max_us(HBPROBE_LA_PRLE_HOT_PAIR_RAW_EMIT,
                                   hot_cpu_hz);
    snapshot.profile_pair_raw_entropy_count = s_prle_profile_pair_raw_entropy_count;
    snapshot.profile_group_raw_fast_count = s_prle_profile_group_raw_fast_count;
    snapshot.profile_compact_memmove_count = s_prle_profile_compact_memmove_count;
    snapshot.profile_compact_memmove_bytes = s_prle_profile_compact_memmove_bytes;
    snapshot.direct_block_worker_count =
        s_prle_requested_mode == HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK ?
        HBPROBE_LA_PRLE_BLOCK_WORKER_COUNT : 0U;
    snapshot.direct_block_worker0_blocks = s_prle_block_worker_blocks[0];
    snapshot.direct_block_worker1_blocks = s_prle_block_worker_blocks[1];
    snapshot.direct_block_worker0_avg_us = s_prle_block_worker_blocks[0] ?
        (uint32_t)(s_prle_block_worker_total_us[0] /
                   s_prle_block_worker_blocks[0]) : 0U;
    snapshot.direct_block_worker0_max_us = s_prle_block_worker_max_us[0];
    snapshot.direct_block_worker1_avg_us = s_prle_block_worker_blocks[1] ?
        (uint32_t)(s_prle_block_worker_total_us[1] /
                   s_prle_block_worker_blocks[1]) : 0U;
    snapshot.direct_block_worker1_max_us = s_prle_block_worker_max_us[1];
    snapshot.direct_block_worker0_encode_avg_us = s_prle_block_worker_blocks[0] ?
        (uint32_t)(s_prle_block_worker_encode_us[0] /
                   s_prle_block_worker_blocks[0]) : 0U;
    snapshot.direct_block_worker0_encode_max_us =
        s_prle_block_worker_encode_max_us[0];
    snapshot.direct_block_worker1_encode_avg_us = s_prle_block_worker_blocks[1] ?
        (uint32_t)(s_prle_block_worker_encode_us[1] /
                   s_prle_block_worker_blocks[1]) : 0U;
    snapshot.direct_block_worker1_encode_max_us =
        s_prle_block_worker_encode_max_us[1];
    snapshot.direct_block_psram_count = s_prle_block_direct_frame_count;
    snapshot.direct_block_psram_avg_us = s_prle_block_direct_frame_count ?
        (uint32_t)(s_prle_block_direct_psram_us /
                   s_prle_block_direct_frame_count) : 0U;
    snapshot.direct_block_psram_max_us = s_prle_block_direct_psram_max_us;
    snapshot.direct_block_msync_avg_us = s_prle_block_direct_frame_count ?
        (uint32_t)(s_prle_block_direct_msync_us /
                   s_prle_block_direct_frame_count) : 0U;
    snapshot.direct_block_msync_max_us = s_prle_block_direct_msync_max_us;
    snapshot.direct_block_alloc_fail_count = s_prle_block_direct_alloc_fail_count;
    snapshot.direct_block_frame_count = s_prle_block_direct_frame_count;
    snapshot.direct_block_worker_active_count = s_prle_block_worker_active_count;
    snapshot.direct_block_worker0_routed = s_prle_block_worker_route_count[0];
    snapshot.direct_block_worker1_routed = s_prle_block_worker_route_count[1];
    snapshot.direct_block_worker0_consumed = s_prle_block_worker_consumed_count[0];
    snapshot.direct_block_worker1_consumed = s_prle_block_worker_consumed_count[1];
    if (HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE &&
        s_prle_requested_mode == HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_BLOCK) {
        const uint32_t consumed =
            snapshot.direct_block_worker0_consumed +
            snapshot.direct_block_worker1_consumed;
        snapshot.direct_block_worker0_pending =
            snapshot.direct_block_worker0_routed >= consumed ?
            snapshot.direct_block_worker0_routed - consumed : 0U;
        snapshot.direct_block_worker1_pending = 0U;
    } else {
        snapshot.direct_block_worker0_pending =
            snapshot.direct_block_worker0_routed >= snapshot.direct_block_worker0_consumed ?
            snapshot.direct_block_worker0_routed - snapshot.direct_block_worker0_consumed : 0U;
        snapshot.direct_block_worker1_pending =
            snapshot.direct_block_worker1_routed >= snapshot.direct_block_worker1_consumed ?
            snapshot.direct_block_worker1_routed - snapshot.direct_block_worker1_consumed : 0U;
    }
    snapshot.direct_block_worker0_queue_high_watermark =
        s_prle_block_worker_queue_high_watermark[0];
    snapshot.direct_block_worker1_queue_high_watermark =
        s_prle_block_worker_queue_high_watermark[1];
    snapshot.cache_counter_enabled = s_prle_cache_counter_enabled;
    snapshot.cache_counter_overflow_count = s_prle_cache_counter_overflow_count;
#define HBPROBE_LA_PRLE_CACHE_SNAPSHOT(prefix, scope_id) do {                    \
        const hbprobe_la_prle_cache_accum_t *cache_accum =                     \
            &s_prle_cache_accum[(scope_id)];                                   \
        snapshot.cache_##prefix##_count = cache_accum->count;                  \
        snapshot.cache_##prefix##_l1_hit = cache_accum->l1_hit;                \
        snapshot.cache_##prefix##_l1_miss = cache_accum->l1_miss;              \
        snapshot.cache_##prefix##_l2_hit = cache_accum->l2_hit;                \
        snapshot.cache_##prefix##_l2_miss = cache_accum->l2_miss;              \
        snapshot.cache_##prefix##_l2_rd = cache_accum->l2_rd;                  \
        snapshot.cache_##prefix##_l2_wr = cache_accum->l2_wr;                  \
    } while (0)
    HBPROBE_LA_PRLE_CACHE_SNAPSHOT(entropy, HBPROBE_LA_PRLE_CACHE_ENTROPY);
    HBPROBE_LA_PRLE_CACHE_SNAPSHOT(rle_emit, HBPROBE_LA_PRLE_CACHE_RLE_EMIT);
    HBPROBE_LA_PRLE_CACHE_SNAPSHOT(raw_emit, HBPROBE_LA_PRLE_CACHE_RAW_EMIT);
    HBPROBE_LA_PRLE_CACHE_SNAPSHOT(stage_copy, HBPROBE_LA_PRLE_CACHE_STAGE_COPY);
    HBPROBE_LA_PRLE_CACHE_SNAPSHOT(psram_writer, HBPROBE_LA_PRLE_CACHE_PSRAM_WRITER);
    HBPROBE_LA_PRLE_CACHE_SNAPSHOT(final_msync, HBPROBE_LA_PRLE_CACHE_FINAL_MSYNC);
    HBPROBE_LA_PRLE_CACHE_SNAPSHOT(group_raw_append,
                                   HBPROBE_LA_PRLE_CACHE_GROUP_RAW_APPEND);
#undef HBPROBE_LA_PRLE_CACHE_SNAPSHOT
    snapshot.usb_stream_bytes_submitted = s_prle_usb_stream_bytes_submitted;
    snapshot.usb_stream_bytes_completed = s_prle_usb_stream_bytes_completed;
    uint64_t stream_elapsed_us = 0ULL;
    uint64_t stream_start_us = s_prle_usb_stream_first_submit_us ?
        s_prle_usb_stream_first_submit_us : s_prle_usb_stream_start_us;
    if (stream_start_us != 0ULL) {
        uint64_t now_us = (uint64_t)esp_timer_get_time();
        if (now_us > stream_start_us) {
            stream_elapsed_us = now_us - stream_start_us;
        }
    }
    snapshot.usb_stream_bytes_per_sec =
        hbprobe_la_rate_u64(snapshot.usb_stream_bytes_completed, stream_elapsed_us);
    *info = snapshot;
}

static void hbprobe_la_get_status(hbprobe_la_status_t *status)
{
    memset(status, 0, sizeof(*status));
    status->magic = HBPROBE_LA_STATUS_MAGIC;
    status->version = HBPROBE_LA_VERSION;
    status->state = s_active ? 1U : 0U;
    status->sample_rate_hz = s_sample_rate_hz;
    status->channel_mask = s_channel_mask;
    status->raw_block_size = HBPROBE_LA_RAW_BLOCK_SIZE;
    status->comp_block_size = HBPROBE_LA_COMP_BLOCK_SIZE;
    status->comp_block_count = HBPROBE_LA_COMP_BLOCK_COUNT;
    status->raw_bytes = s_counters.raw_bytes;
    status->compressed_bytes = s_counters.compressed_bytes;
    status->usb_bytes = s_counters.usb_bytes;
    status->frames = s_counters.frames;
    status->rx_overflow = s_counters.rx_overflow;
    status->comp_overflow = s_counters.comp_overflow;
    status->usb_overflow = s_counters.usb_overflow;
    status->active = s_active ? 1U : 0U;
    status->usb_open = s_usb_open ? 1U : 0U;
    status->usb_inflight = s_usb_inflight ? 1U : 0U;
    status->last_error = s_counters.last_error;
    status->la_start_stage = s_la_start_stage;
    status->la_start_error = s_la_start_error;
    status->la_start_error_line = s_la_start_error_line;
    status->la_start_result = s_la_start_result;
    status->psram_free_bytes = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    status->psram_largest_free_block = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    status->internal_free_bytes = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    status->internal_largest_free_block =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint32_t elapsed_us = 0;
    if (s_capture_start_us != 0) {
        int64_t elapsed = esp_timer_get_time() - s_capture_start_us;
        if (elapsed > 0) {
            elapsed_us = elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
        }
    }
    status->usb_transfers = s_counters.usb_transfers;
    status->usb_aggregate_frames = s_counters.usb_aggregate_frames;
    status->usb_aggregate_max_frames = s_counters.usb_aggregate_max_frames;
    status->usb_aggregate_max_bytes = s_counters.usb_aggregate_max_bytes;
    status->usb_submit_count = s_counters.usb_submit_count;
    status->usb_complete_count = s_counters.usb_complete_count;
    status->usb_stale_complete_count = s_counters.usb_stale_complete_count;
    status->usb_double_free_detected = s_counters.usb_double_free_detected;
    status->usb_inflight_high_watermark = s_counters.usb_inflight_high_watermark;
    status->partial_callback_count = s_counters.partial_callback_count;
    status->partial_callbacks_per_sec = elapsed_us ?
        (uint32_t)((s_counters.partial_callback_count * 1000000ULL) / elapsed_us) : 0U;
    status->partial_min_bytes =
        s_counters.partial_min_bytes == UINT32_MAX ? 0U : s_counters.partial_min_bytes;
    status->partial_avg_bytes = s_counters.partial_callback_count ?
        (uint32_t)(s_counters.partial_total_bytes / s_counters.partial_callback_count) : 0U;
    status->partial_max_bytes = s_counters.partial_max_bytes;
    status->capture_elapsed_us = elapsed_us;
    status->raw_bytes_per_sec = elapsed_us ?
        (uint32_t)((s_counters.raw_bytes * 1000000ULL) / elapsed_us) : 0U;
    status->isr_memcpy_bytes_per_sec = elapsed_us ?
        (uint32_t)((s_counters.isr_memcpy_bytes * 1000000ULL) / elapsed_us) : 0U;
    status->raw_ring_high_watermark = s_counters.raw_ring_high_watermark;
    status->comp_ring_high_watermark = s_counters.comp_ring_high_watermark;
    status->encode_max_us = s_counters.encode_max_us;
    status->encode_avg_us = s_counters.encode_avg_us;
    status->comp_policy_current = s_counters.comp_policy_current;
    status->comp_raw_frame_count = s_counters.comp_raw_frame_count;
    status->comp_rle_frame_count = s_counters.comp_rle_frame_count;
    status->comp_auto_raw_forced_count = s_counters.comp_auto_raw_forced_count;
    status->comp_auto_rle_attempt_count = s_counters.comp_auto_rle_attempt_count;
    status->comp_rle_rejected_count = s_counters.comp_rle_rejected_count;
    status->estimated_raw_bytes_per_sec = hbprobe_la_estimated_raw_bytes_per_sec();
    status->auto_raw_safe_limit_bytes_per_sec = HBPROBE_LA_AUTO_RAW_SAFE_BYTES_PER_SEC;
    status->comp_auto_raw_bandwidth_forced_count = s_counters.comp_auto_raw_bandwidth_forced_count;
    status->comp_auto_raw_pressure_forced_count = s_counters.comp_auto_raw_pressure_forced_count;
    status->comp_auto_raw_cooldown_count = s_counters.comp_auto_raw_cooldown_count;
    status->comp_rle_attempt_count = s_counters.comp_rle_attempt_count;
    status->comp_rle_early_abort_count = s_counters.comp_rle_early_abort_count;
    status->raw_path_avg_us = s_counters.raw_path_avg_us;
    status->raw_path_max_us = s_counters.raw_path_max_us;
    status->rle_path_avg_us = s_counters.rle_path_avg_us;
    status->rle_path_max_us = s_counters.rle_path_max_us;
    status->compression_ratio_x1000 = s_counters.compressed_payload_bytes ?
        (uint32_t)((s_counters.raw_bytes * 1000ULL) / s_counters.compressed_payload_bytes) : 0U;
    status->rle_useful_count = s_counters.rle_useful_count;
    status->rle_raw_fallback_count = s_counters.rle_raw_fallback_count;
    status->usb_aggregate_min_frames =
        s_counters.usb_aggregate_min_frames == UINT32_MAX ? 0U : s_counters.usb_aggregate_min_frames;
    status->usb_aggregate_avg_frames = s_counters.usb_complete_count ?
        (uint32_t)(s_counters.usb_aggregate_total_frames / s_counters.usb_complete_count) : 0U;
    status->usb_aggregate_min_bytes =
        s_counters.usb_aggregate_min_bytes == UINT32_MAX ? 0U : s_counters.usb_aggregate_min_bytes;
    status->usb_aggregate_avg_bytes = s_counters.usb_complete_count ?
        (uint32_t)(s_counters.usb_aggregate_total_bytes / s_counters.usb_complete_count) : 0U;
    status->raw_pack_impl = s_counters.raw_pack_impl;
    status->raw_pack_validated = s_counters.raw_pack_validated;
    status->raw_direct_pack_count = s_counters.raw_direct_pack_count;
    status->raw_direct_pack_avg_us = s_counters.raw_direct_pack_avg_us;
    status->raw_direct_pack_max_us = s_counters.raw_direct_pack_max_us;
    status->raw_lut_pack_count = s_counters.raw_lut_pack_count;
    status->raw_lut_pack_avg_us = s_counters.raw_lut_pack_avg_us;
    status->raw_lut_pack_max_us = s_counters.raw_lut_pack_max_us;
    status->partial_bytes_total = s_counters.partial_total_bytes;
    status->isr_memcpy_bytes_total = s_counters.isr_memcpy_bytes;
    status->bench_mode = s_counters.bench_mode;
    status->partial_bytes_per_sec = elapsed_us ?
        (uint32_t)((s_counters.partial_total_bytes * 1000000ULL) / elapsed_us) : 0U;
    status->benchmark_raw_overflow = s_counters.benchmark_raw_overflow;
    const uint32_t cpu_freq_hz = (uint32_t)esp_clk_cpu_freq();
    if (cpu_freq_hz != 0U && s_counters.partial_callback_count != 0U &&
        s_counters.callback_total_cycles != 0U) {
        status->callback_avg_us =
            (uint32_t)((s_counters.callback_total_cycles * 1000000ULL) /
                       ((uint64_t)s_counters.partial_callback_count * cpu_freq_hz));
        status->callback_max_us =
            (uint32_t)(((uint64_t)s_counters.callback_max_cycles * 1000000ULL) /
                       cpu_freq_hz);
    }
    status->raw_mem_bench_mode = s_counters.raw_mem_bench_mode;
    status->raw_mem_target_sample_rate_hz = s_counters.raw_mem_target_sample_rate_hz;
    uint32_t raw_mem_elapsed_us = s_counters.raw_mem_elapsed_us != 0U ?
        s_counters.raw_mem_elapsed_us : elapsed_us;
    uint32_t raw_mem_capture_duration_us = s_counters.raw_mem_capture_duration_us != 0U ?
        s_counters.raw_mem_capture_duration_us : raw_mem_elapsed_us;
    uint32_t raw_mem_bytes_per_sample =
        (s_raw_mem_captured_data_width + 7U) / 8U;
    if (raw_mem_bytes_per_sample == 0U) {
        raw_mem_bytes_per_sample = 2U;
    }
    status->raw_mem_bytes_expected = raw_mem_capture_duration_us &&
        s_counters.raw_mem_target_sample_rate_hz ?
        ((uint64_t)s_counters.raw_mem_target_sample_rate_hz *
         raw_mem_bytes_per_sample * raw_mem_capture_duration_us) /
        1000000ULL : 0ULL;
    if (s_counters.raw_mem_bench_mode == HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY) {
        status->raw_mem_bytes_captured = s_counters.partial_total_bytes;
    } else {
        status->raw_mem_bytes_captured = s_counters.raw_mem_bytes_captured;
    }
    status->raw_mem_bytes_per_sec = raw_mem_elapsed_us ?
        (uint32_t)((status->raw_mem_bytes_captured * 1000000ULL) / raw_mem_elapsed_us) : 0U;
    status->raw_mem_buffer_bytes = s_counters.raw_mem_buffer_bytes;
    status->raw_mem_buffer_overflow = s_counters.raw_mem_buffer_overflow;
    status->raw_mem_copy_bytes_total = s_counters.raw_mem_copy_bytes_total;
    status->raw_mem_copy_bytes_per_sec = raw_mem_elapsed_us ?
        (uint32_t)((s_counters.raw_mem_copy_bytes_total * 1000000ULL) / raw_mem_elapsed_us) : 0U;
    status->raw_mem_checksum = s_counters.raw_mem_checksum;
    status->raw_mem_target_bytes = s_counters.raw_mem_target_bytes;
    status->raw_mem_auto_stop = s_counters.raw_mem_auto_stop;
    status->raw_mem_auto_stop_reason = s_counters.raw_mem_auto_stop_reason;
    status->raw_mem_late_callbacks_after_full = s_counters.raw_mem_late_callbacks_after_full;
    status->raw_mem_stop_requested_from_isr = s_counters.raw_mem_stop_requested_from_isr;
    status->raw_mem_stop_completed_by_task = s_counters.raw_mem_stop_completed_by_task;
    status->raw_mem_capture_done = s_counters.raw_mem_capture_done;
    status->raw_mem_capture_duration_us = raw_mem_capture_duration_us;
    status->raw_mem_effective_bytes_per_sec = raw_mem_capture_duration_us ?
        (uint32_t)((status->raw_mem_bytes_captured * 1000000ULL) / raw_mem_capture_duration_us) : 0U;
    status->raw_mem_rx_bytes = s_counters.raw_mem_rx_bytes != 0U ?
        s_counters.raw_mem_rx_bytes : s_raw_mem_rx_bytes;
    status->raw_mem_direct_mode = s_counters.raw_mem_direct_mode;
    status->raw_mem_indirect_mount = s_counters.raw_mem_indirect_mount;
    status->raw_mem_payload_addr = s_counters.raw_mem_payload_addr;
    status->raw_mem_payload_size = s_counters.raw_mem_payload_size;
    status->raw_mem_payload_caps = s_counters.raw_mem_payload_caps;
    status->raw_mem_edata_addr_min = s_counters.raw_mem_edata_addr_min;
    status->raw_mem_edata_addr_max = s_counters.raw_mem_edata_addr_max;
    status->raw_mem_edata_out_of_range_count = s_counters.raw_mem_edata_out_of_range_count;
    status->raw_mem_descriptor_wrap_count = s_counters.raw_mem_descriptor_wrap_count;
    status->raw_mem_bytes_observed = s_counters.raw_mem_bytes_observed;
    status->raw_mem_setup_stage = s_raw_mem_setup_stage;
    status->raw_mem_setup_error = s_raw_mem_setup_error;
    status->raw_mem_setup_error_line = s_raw_mem_setup_error_line;
    status->raw_mem_payload_alloc_ok = s_raw_mem_payload_alloc_ok;
    status->raw_mem_psram_free_before = s_raw_mem_psram_free_before;
    status->raw_mem_psram_largest_before = s_raw_mem_psram_largest_before;
    status->raw_mem_psram_free_after_alloc = s_raw_mem_psram_free_after_alloc;
    status->raw_mem_psram_largest_after_alloc = s_raw_mem_psram_largest_after_alloc;
    status->raw_mem_receive_call_entered = s_raw_mem_receive_call_entered;
    status->raw_mem_receive_call_result = s_raw_mem_receive_call_result;
    status->raw_mem_first_callback_seen = s_raw_mem_first_callback_seen;
    status->raw_mem_est_descriptor_count = s_raw_mem_est_descriptor_count;
    status->raw_mem_est_descriptor_max_len = s_raw_mem_est_descriptor_max_len;
    status->raw_mem_start_call_us = s_counters.raw_mem_start_call_us;
    status->raw_mem_first_callback_us = s_counters.raw_mem_first_callback_us;
    status->raw_mem_last_callback_us = s_counters.raw_mem_last_callback_us;
    status->raw_mem_stop_request_us = s_counters.raw_mem_stop_request_us;
    status->raw_mem_stop_done_us = s_counters.raw_mem_stop_done_us;
    status->raw_mem_bytes_at_first_callback = s_counters.raw_mem_bytes_at_first_callback;
    status->raw_mem_bytes_at_last_callback = s_counters.raw_mem_bytes_at_last_callback;
    status->raw_mem_theoretical_bytes_per_sec =
        s_counters.raw_mem_target_sample_rate_hz ?
        (uint64_t)s_counters.raw_mem_target_sample_rate_hz *
        raw_mem_bytes_per_sample : 0ULL;
    uint64_t callback_window_bytes = 0;
    if (s_counters.raw_mem_bytes_at_last_callback >
        s_counters.raw_mem_bytes_at_first_callback) {
        callback_window_bytes =
            s_counters.raw_mem_bytes_at_last_callback -
            s_counters.raw_mem_bytes_at_first_callback;
    }
    uint64_t callback_window_us = 0;
    if (s_counters.raw_mem_last_callback_us >
        s_counters.raw_mem_first_callback_us) {
        callback_window_us =
            s_counters.raw_mem_last_callback_us -
            s_counters.raw_mem_first_callback_us;
    }
    status->raw_mem_callback_window_bytes_per_sec =
        hbprobe_la_rate_u64(callback_window_bytes, callback_window_us);
    uint64_t start_to_request_us = 0;
    if (s_counters.raw_mem_stop_request_us >
        s_counters.raw_mem_start_call_us) {
        start_to_request_us =
            s_counters.raw_mem_stop_request_us -
            s_counters.raw_mem_start_call_us;
    }
    status->raw_mem_start_to_stop_request_bytes_per_sec =
        hbprobe_la_rate_u64(status->raw_mem_bytes_captured, start_to_request_us);
    uint64_t start_to_done_us = 0;
    if (s_counters.raw_mem_stop_done_us >
        s_counters.raw_mem_start_call_us) {
        start_to_done_us =
            s_counters.raw_mem_stop_done_us -
            s_counters.raw_mem_start_call_us;
    }
    status->raw_mem_start_to_done_bytes_per_sec =
        hbprobe_la_rate_u64(status->raw_mem_bytes_captured, start_to_done_us);
    status->gpio_trigger_enabled = s_gpio_trigger_enabled ? 1U : 0U;
    status->gpio_trigger_mode = s_gpio_trigger_mode;
    status->gpio_trigger_same_pad = s_gpio_trigger_same_pad;
    status->gpio_trigger_channel = s_gpio_trigger_channel;
    status->gpio_trigger_gpio = s_gpio_trigger_gpio;
    status->gpio_trigger_edge = s_gpio_trigger_edge;
    status->gpio_trigger_count = s_gpio_trigger_count;
    status->gpio_trigger_first_us = s_gpio_trigger_first_us;
    status->gpio_trigger_last_us = s_gpio_trigger_last_us;
    status->gpio_trigger_oneshot_disabled = s_gpio_trigger_oneshot_disabled;
    status->gpio_trigger_bytes_snapshot = s_gpio_trigger_bytes_snapshot;
    status->gpio_trigger_descriptor_wrap_snapshot = s_gpio_trigger_descriptor_wrap_snapshot;
    status->gpio_trigger_task_notified = s_gpio_trigger_task_notified;
    status->gpio_trigger_stop_requested = s_gpio_trigger_stop_requested;
    status->gpio_trigger_stop_completed = s_gpio_trigger_stop_completed;
    status->gpio_trigger_latency_arm_to_isr_us =
        s_gpio_trigger_isr_us > s_gpio_trigger_arm_us ?
        s_gpio_trigger_isr_us - s_gpio_trigger_arm_us : 0ULL;
    status->gpio_trigger_latency_isr_to_task_us =
        s_gpio_trigger_task_us > s_gpio_trigger_isr_us ?
        s_gpio_trigger_task_us - s_gpio_trigger_isr_us : 0ULL;
    status->gpio_trigger_debug_toggle_gpio = s_gpio_trigger_debug_toggle_gpio;
    status->gpio_trigger_error = s_gpio_trigger_error;
    status->gpio_trigger_arm_us = s_gpio_trigger_arm_us;
    status->gpio_trigger_isr_us = s_gpio_trigger_isr_us;
    status->gpio_trigger_task_us = s_gpio_trigger_task_us;
    status->gpio_trigger_stop_request_us = s_gpio_trigger_stop_request_us;
    status->gpio_trigger_stop_done_us = s_gpio_trigger_stop_done_us;
    status->word_rle_frame_count = s_counters.word_rle_frame_count;
    status->word_rle_last_rle_mask = s_counters.word_rle_last_rle_mask;
    status->word_rle_last_raw_mask = s_counters.word_rle_last_raw_mask;
    status->word_rle_fallback_count = s_counters.word_rle_fallback_count;
    status->word_rle_worker_timeout_count = s_counters.word_rle_worker_timeout_count;
    status->word_rle_slot_bytes = s_counters.word_rle_slot_bytes;
}

esp_err_t hbprobe_la_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_raw_free_q = xQueueCreate(HBPROBE_LA_RAW_BLOCK_COUNT, sizeof(uint32_t));
    s_raw_ready_q = xQueueCreate(HBPROBE_LA_RAW_BLOCK_COUNT, sizeof(uint32_t));
    s_comp_free_q = xQueueCreate(HBPROBE_LA_COMP_BLOCK_COUNT, sizeof(uint32_t));
    s_comp_unsynced_q = xQueueCreate(HBPROBE_LA_COMP_BLOCK_COUNT, sizeof(uint32_t));
    s_comp_synced_q = xQueueCreate(HBPROBE_LA_COMP_BLOCK_COUNT, sizeof(uint32_t));
    s_usb_free_q = xQueueCreate(HBPROBE_LA_USB_BLOCK_COUNT, sizeof(uint32_t));
    ESP_RETURN_ON_FALSE(s_raw_free_q && s_raw_ready_q && s_comp_free_q &&
                        s_comp_unsynced_q && s_comp_synced_q && s_usb_free_q,
                        ESP_ERR_NO_MEM, TAG, "no LA queue memory");
    ESP_RETURN_ON_ERROR(hbprobe_la_select_raw_pack_impl(), TAG,
                        "select raw pack implementation failed");

    xTaskCreatePinnedToCore(hbprobe_la_encode_task, "la_encode", 8192, NULL,
                            HBPROBE_LA_ENCODE_TASK_PRIORITY,
                            &s_encode_task, 1);
    xTaskCreatePinnedToCore(hbprobe_la_sync_task, "la_sync", 4096, NULL,
                            HBPROBE_LA_SYNC_TASK_PRIORITY,
                            &s_sync_task, 1);
    xTaskCreatePinnedToCore(hbprobe_la_usb_task, "la_usb", 4096, NULL,
                            HBPROBE_LA_USB_TASK_PRIORITY,
                            &s_usb_task, 0);
    xTaskCreatePinnedToCore(hbprobe_la_prle_usb_stream_task, "la_prle_usb",
                            4096, NULL,
                            HBPROBE_LA_PRLE_USB_STREAM_TASK_PRIORITY,
                            &s_prle_usb_stream_task, 0);
    xTaskCreatePinnedToCore(hbprobe_la_ep_in_bench_sync_task, "la_ep_sync", 4096,
                            NULL, 5, &s_ep_in_bench_sync_task, 1);
    ESP_RETURN_ON_FALSE(s_encode_task && s_sync_task && s_usb_task &&
                        s_prle_usb_stream_task && s_ep_in_bench_sync_task,
                        ESP_ERR_NO_MEM, TAG, "no LA task memory");

    s_initialized = true;
    return ESP_OK;
}

bool hbprobe_la_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *request)
{
    if (stage != CONTROL_STAGE_SETUP ||
        request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) {
        return false;
    }

    switch (request->bRequest) {
    case HBPROBE_REQ_LA_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_start(sample_rate_hz);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }
    case HBPROBE_REQ_LA_STOP:
        (void)hbprobe_la_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_RESET: {
        esp_err_t reset_ret = hbprobe_la_session_soft_reset();
        if (reset_ret != ESP_OK) {
            s_counters.last_error = (uint32_t)reset_ret;
            (void)hbprobe_la_start_trace_fail(reset_ret, __LINE__);
        }
        return tud_control_status(rhport, request);
    }

    case HBPROBE_REQ_LA_STATUS: {
        static hbprobe_la_status_t status;
        hbprobe_la_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t capture_len = request->wLength;
        esp_err_t ret = hbprobe_la_debug_capture_start(sample_rate_hz, capture_len);
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_CLEAR:
        (void)hbprobe_la_debug_capture_clear();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_INFO: {
        static hbprobe_la_debug_capture_info_t info;
        hbprobe_la_debug_capture_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_DEBUG_CAPTURE_READ: {
        if (s_debug_capture == NULL) {
            return false;
        }
        uint32_t offset = request->wValue;
        uint32_t length = request->wIndex;
        if (offset > s_debug_capture_len) {
            length = 0;
        } else if (offset + length > s_debug_capture_len) {
            length = s_debug_capture_len - offset;
        }
        if (length > request->wLength) {
            length = request->wLength;
        }
        return tud_control_xfer(rhport, request, s_debug_capture + offset, (uint16_t)length);
    }

    case HBPROBE_REQ_LA_LOOPBACK_SET: {
        bool enabled = (request->wValue & 1U) != 0U;
        uint32_t value_mask = request->wIndex & 0x0FU;
        esp_err_t ret = hbprobe_la_loopback_set(enabled, value_mask);
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_LOOPBACK_INFO: {
        static hbprobe_la_loopback_info_t info;
        hbprobe_la_loopback_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_PATTERN_START: {
        uint32_t mode = request->wValue;
        uint32_t frequency_hz = request->wIndex;
        esp_err_t ret = hbprobe_la_pattern_start(mode, frequency_hz);
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PATTERN_STOP: {
        esp_err_t ret = hbprobe_la_pattern_stop();
        s_debug_capture_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PATTERN_INFO: {
        static hbprobe_la_pattern_info_t info;
        hbprobe_la_pattern_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_PACK_BENCH: {
        static hbprobe_la_pack_bench_info_t info;
        uint32_t pattern = request->wValue;
        uint32_t iterations = request->wIndex;
        esp_err_t ret = hbprobe_la_run_pack_bench(pattern, iterations, &info);
        if (ret != ESP_OK) {
            info.last_error = (uint32_t)ret;
        }
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_RLE_BENCH_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_rle_bench_config(selector, value);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RLE_BENCH: {
        static hbprobe_la_rle_bench_info_t info;
        uint32_t layout = request->wValue;
        uint32_t scenario = request->wIndex;
        esp_err_t ret = hbprobe_la_run_rle_bench(layout, scenario, &info);
        if (ret != ESP_OK) {
            info.last_error = (uint32_t)ret;
        }
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_RAW_MEM_SET_FORMAT: {
        uint32_t data_width = request->wValue;
        uint32_t layout = request->wIndex;
        esp_err_t ret = hbprobe_la_raw_mem_set_format(data_width, layout);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_SET_CLOCK: {
        uint32_t mode = request->wValue & 0x3U;
        uint32_t sample_edge = (request->wValue >> 2) & 0x1U;
        uint32_t gpio = request->wIndex;
        esp_err_t ret = hbprobe_la_raw_mem_set_clock(mode, gpio, sample_edge);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_WORD_RLE_BENCH_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_word_rle_bench_config(selector, value);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_WORD_RLE_BENCH: {
        static hbprobe_la_word_rle_bench_info_t info;
        esp_err_t ret = hbprobe_la_run_word_rle_bench(&info);
        if (ret != ESP_OK) {
            info.last_error = (uint32_t)ret;
        }
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_COMP_POLICY: {
        if (s_active) {
            return false;
        }
        uint32_t policy = request->wValue;
        if (policy > HBPROBE_LA_COMP_RLE) {
            s_counters.last_error = (uint32_t)ESP_ERR_INVALID_ARG;
            return false;
        }
        s_comp_policy = (hbprobe_la_comp_policy_t)policy;
        s_counters.last_error = (uint32_t)ESP_OK;
        return tud_control_status(rhport, request);
    }

    case HBPROBE_REQ_LA_EP_IN_BENCH_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_ep_in_bench_config(selector, value);
        s_ep_in_bench_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_EP_IN_BENCH_START: {
        esp_err_t ret = hbprobe_la_ep_in_bench_start();
        s_ep_in_bench_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_EP_IN_BENCH_STOP:
        hbprobe_la_ep_in_bench_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_EP_IN_BENCH_STATUS: {
        static hbprobe_la_ep_in_bench_info_t info;
        hbprobe_la_ep_in_bench_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_BENCH_RX_COUNT_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_bench_rx_start(sample_rate_hz,
                                                  HBPROBE_LA_BENCH_RX_COUNT_ONLY);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_BENCH_RX_MEMCPY_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_bench_rx_start(sample_rate_hz,
                                                  HBPROBE_LA_BENCH_RX_MEMCPY_ONLY);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_BENCH_RX_STOP:
        (void)hbprobe_la_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_RAW_MEM_SET_BUFFER: {
        uint32_t buffer_bytes = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_raw_mem_set_buffer(buffer_bytes);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_SET_TARGET: {
        uint32_t target_bytes = (((uint32_t)request->wValue & 0x7FFFU) << 16) | request->wIndex;
        bool auto_stop = (request->wValue & 0x8000U) != 0U;
        esp_err_t ret = hbprobe_la_raw_mem_set_target(target_bytes, auto_stop);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_SET_RX_BYTES: {
        uint32_t rx_bytes = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_raw_mem_set_rx_bytes(rx_bytes);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_SET_DIRECT_BUFFER: {
        uint32_t buffer_bytes = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_raw_mem_set_direct_buffer(buffer_bytes);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_SET_SETUP_ONLY: {
        esp_err_t ret = hbprobe_la_raw_mem_set_setup_only(request->wValue != 0U);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PATTERN_CLOCK_START: {
        uint32_t base_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_pattern_clock_start(base_hz);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PATTERN_CLOCK_STOP: {
        hbprobe_la_pattern_clock_stop();
        return tud_control_status(rhport, request);
    }

    case HBPROBE_REQ_LA_RAW_MEM_READ: {
        if (s_active) {
            return false;
        }
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_raw_mem_read_bounce)) {
            length = sizeof(s_raw_mem_read_bounce);
        }
        length = hbprobe_la_raw_mem_read_copy(offset, s_raw_mem_read_bounce,
                                              length);
        return tud_control_xfer(rhport, request, s_raw_mem_read_bounce, (uint16_t)length);
    }

    case HBPROBE_REQ_LA_RAW_MEM_COUNT_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_bench_rx_start(sample_rate_hz,
                                                  HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_COPY_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_bench_rx_start(sample_rate_hz,
                                                  HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_DIRECT_INTERNAL_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_bench_rx_start(sample_rate_hz,
                                                  HBPROBE_LA_BENCH_RAW_MEM_DIRECT_INTERNAL_DMA);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_DIRECT_PSRAM_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_bench_rx_start(sample_rate_hz,
                                                  HBPROBE_LA_BENCH_RAW_MEM_DIRECT_PSRAM_DMA);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_RAW_MEM_STOP:
        (void)hbprobe_la_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_RAW_MEM_RELEASE:
        if (s_active) {
            return false;
        }
        hbprobe_la_raw_mem_release_capture_buffers();
        hbprobe_la_raw_mem_setup_reset();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_GPIO_TRIGGER_SET_POST_BYTES: {
        uint32_t post_bytes = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_gpio_trigger_set_post_bytes(post_bytes);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_GPIO_TRIGGER_START: {
        uint32_t mode = request->wValue & 0x3U;
        uint32_t edge = (request->wValue >> 2) & 0x3U;
        uint32_t channel = (request->wValue >> 4) & 0x1FU;
        uint32_t debug_plus_one = request->wIndex & 0x00FFU;
        uint32_t trigger_plus_one = (request->wIndex >> 8) & 0x00FFU;
        uint32_t debug_gpio = debug_plus_one == 0U ?
            HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE : debug_plus_one - 1U;
        uint32_t trigger_gpio = trigger_plus_one == 0U ?
            HBPROBE_LA_GPIO_TRIGGER_GPIO_NONE : trigger_plus_one - 1U;
        esp_err_t ret = hbprobe_la_gpio_trigger_start(mode, channel, edge,
                                                      trigger_gpio, debug_gpio);
        s_counters.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_GPIO_TRIGGER_STOP:
        hbprobe_la_gpio_trigger_disarm(false);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_PRLE_BENCH_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hbprobe_la_prle_bench_config(selector, value);
        s_prle_info.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PRLE_BENCH_START: {
        uint32_t sample_rate_hz = ((uint32_t)request->wValue << 16) | request->wIndex;
        esp_err_t ret = hbprobe_la_prle_bench_start(sample_rate_hz);
        s_prle_info.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PRLE_BENCH_STOP:
        (void)hbprobe_la_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_PRLE_BENCH_STATUS: {
        static hbprobe_la_prle_bench_info_t info;
        hbprobe_la_prle_bench_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    case HBPROBE_REQ_LA_PRLE_CHANNEL_MAP: {
        static hbprobe_la_prle_channel_map_t map;
        hbprobe_la_prle_get_channel_map(&map);
        return tud_control_xfer(rhport, request, &map, sizeof(map));
    }

    case HBPROBE_REQ_LA_PRLE_BENCH_READ: {
        if (s_active) {
            return false;
        }
        uint32_t offset = ((uint32_t)request->wValue << 16) | request->wIndex;
        uint32_t length = request->wLength;
        if (length > sizeof(s_raw_mem_read_bounce)) {
            length = sizeof(s_raw_mem_read_bounce);
        }
        const uint8_t *src = hbprobe_la_prle_bench_read_ptr(offset, &length);
        if (length > 0U && src != NULL) {
            memcpy(s_raw_mem_read_bounce, src, length);
        }
        return tud_control_xfer(rhport, request, s_raw_mem_read_bounce, (uint16_t)length);
    }

    case HBPROBE_REQ_LA_PRLE_STREAM_START: {
        uint32_t ep_count = request->wValue & 0x0003U;
        bool fake_complete = (request->wValue & 0x8000U) != 0U;
        if (ep_count == 0U) {
            ep_count = 1U;
        }
        esp_err_t ret = hbprobe_la_prle_usb_stream_start(ep_count, fake_complete);
        s_prle_info.last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_PRLE_STREAM_STOP:
        hbprobe_la_prle_usb_stream_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_HW_PATTERN_CONFIG: {
        uint32_t selector = (request->wValue >> 12) & 0x0FU;
        uint32_t value = ((uint32_t)(request->wValue & 0x0FFFU) << 16) |
                         request->wIndex;
        esp_err_t ret = hbprobe_la_hw_pattern_config(selector, value);
        s_hw_pattern_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_HW_PATTERN_START: {
        esp_err_t ret = hbprobe_la_hw_pattern_start(request->wValue);
        s_hw_pattern_last_error = (uint32_t)ret;
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_LA_HW_PATTERN_STOP:
        hbprobe_la_hw_pattern_stop();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_LA_HW_PATTERN_INFO: {
        static hbprobe_la_hw_pattern_info_t info;
        hbprobe_la_hw_pattern_get_info(&info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
    }

    default:
        return false;
    }
}

void hbprobe_la_set_usb_open(bool open)
{
    s_usb_open = open;
}

bool hbprobe_la_usb_in_complete(uint8_t ep_addr, uint32_t xferred_bytes)
{
    int ep_slot = hbprobe_la_ep_in_bench_slot(ep_addr);
    if (ep_slot < 0) {
        return false;
    }

    if (s_prle_usb_stream_active || !hbprobe_la_prle_usb_stream_idle()) {
        uint32_t slot = (uint32_t)ep_slot;
        if (slot < s_prle_usb_stream_ep_count &&
            s_prle_usb_stream_ep_in_flight[slot]) {
            uint32_t block = s_prle_usb_stream_inflight_block[slot];
            uint64_t sequence = s_prle_usb_stream_inflight_sequence[slot];
            s_prle_usb_stream_complete_count++;
            s_prle_usb_stream_bytes_completed += xferred_bytes;
            portENTER_CRITICAL(&s_la_state_lock);
            if (block < s_prle_psram_block_count &&
                s_prle_psram_block_state != NULL &&
                s_prle_psram_block_state[block] ==
                HBPROBE_LA_PRLE_PSRAM_BLOCK_IN_FLIGHT) {
                s_prle_psram_block_state[block] =
                    HBPROBE_LA_PRLE_PSRAM_BLOCK_FREE;
                hbprobe_la_prle_note_block_free_locked(block);
                if (sequence != UINT64_MAX) {
                    hbprobe_la_prle_sequence_diag_note(&s_prle_seq_complete,
                                                       sequence);
                }
                s_prle_usb_stream_ep_in_flight[slot] = false;
                s_prle_usb_stream_inflight_block[slot] = UINT32_MAX;
                s_prle_usb_stream_inflight_sequence[slot] = UINT64_MAX;
                hbprobe_la_prle_update_block_status_info();
            } else {
                s_prle_usb_stream_stale_complete_count++;
                s_prle_usb_stream_ep_in_flight[slot] = false;
                s_prle_usb_stream_inflight_block[slot] = UINT32_MAX;
                s_prle_usb_stream_inflight_sequence[slot] = UINT64_MAX;
            }
            portEXIT_CRITICAL(&s_la_state_lock);
            if (s_prle_usb_stream_active) {
                hbprobe_la_prle_usb_stream_kick();
            }
        } else {
            s_prle_usb_stream_stale_complete_count++;
        }
        return true;
    }

    if (s_ep_in_bench_active || s_ep_in_bench_in_flight) {
        uint32_t slot = (uint32_t)ep_slot;
        if (slot < s_ep_in_bench_ep_count && s_ep_in_bench_ep_in_flight[slot]) {
            s_ep_in_bench_complete_count++;
            s_ep_in_bench_bytes_completed += xferred_bytes;
            if (hbprobe_la_ep_in_bench_ring_source() &&
                s_ep_in_bench_block_state != NULL) {
                uint32_t block = s_ep_in_bench_inflight_block[slot];
                portENTER_CRITICAL(&s_la_state_lock);
                if (block < s_ep_in_bench_block_count &&
                    s_ep_in_bench_block_state[block] ==
                    HBPROBE_LA_EP_IN_BENCH_BLOCK_IN_FLIGHT) {
                    s_ep_in_bench_block_state[block] =
                        HBPROBE_LA_EP_IN_BENCH_BLOCK_FREE;
                    s_ep_in_bench_ring_free_blocks++;
                    if (s_ep_in_bench_ring_inflight_blocks > 0U) {
                        s_ep_in_bench_ring_inflight_blocks--;
                    }
                } else {
                    s_ep_in_bench_stale_complete_count++;
                }
                portEXIT_CRITICAL(&s_la_state_lock);
                if (s_ep_in_bench_sync_task != NULL) {
                    xTaskNotifyGive(s_ep_in_bench_sync_task);
                }
            }
            s_ep_in_bench_ep_in_flight[slot] = false;
            hbprobe_la_ep_in_bench_update_inflight_any();
            if (s_ep_in_bench_active) {
                hbprobe_la_ep_in_bench_submit_next();
            } else {
                hbprobe_la_ep_in_bench_release_buffers();
            }
        } else {
            s_ep_in_bench_stale_complete_count++;
        }
        return true;
    }

    if (ep_addr != HBPROBE_LA_EP_IN0) {
        return false;
    }

    int free_idx = -1;
    portENTER_CRITICAL(&s_la_state_lock);
    int idx = s_usb_inflight_idx;
    if (s_usb_inflight &&
        idx >= 0 && idx < (int)HBPROBE_LA_USB_BLOCK_COUNT &&
        s_usb_blocks[idx].state == HBPROBE_LA_BLOCK_USB_IN_FLIGHT &&
        s_usb_blocks[idx].generation == s_usb_inflight_generation &&
        s_usb_blocks[idx].generation == s_usb_stream_generation) {
        const uint32_t frames = s_usb_blocks[idx].frames;
        const uint32_t bytes = xferred_bytes;
        s_counters.usb_bytes += xferred_bytes;
        s_counters.usb_complete_count++;
        s_counters.usb_transfers = s_counters.usb_complete_count;
        s_counters.usb_aggregate_frames += frames;
        s_counters.usb_aggregate_total_frames += frames;
        if (frames > s_counters.usb_aggregate_max_frames) {
            s_counters.usb_aggregate_max_frames = frames;
        }
        if (frames < s_counters.usb_aggregate_min_frames) {
            s_counters.usb_aggregate_min_frames = frames;
        }
        if (xferred_bytes > s_counters.usb_aggregate_max_bytes) {
            s_counters.usb_aggregate_max_bytes = xferred_bytes;
        }
        if (bytes < s_counters.usb_aggregate_min_bytes) {
            s_counters.usb_aggregate_min_bytes = bytes;
        }
        s_counters.usb_aggregate_total_bytes += bytes;
        free_idx = idx;
        s_usb_inflight = false;
        s_usb_inflight_idx = -1;
        s_usb_inflight_generation = 0;
        s_usb_aggregate_frames = 0;
    } else {
        s_counters.usb_stale_complete_count++;
    }
    portEXIT_CRITICAL(&s_la_state_lock);

    if (free_idx >= 0) {
        hbprobe_la_free_usb_block((uint32_t)free_idx);
    }
    if (free_idx >= 0 && s_usb_task != NULL) {
        xTaskNotifyGive(s_usb_task);
    }
    return true;
}

bool hbprobe_la_usb_out_complete(uint8_t ep_addr, uint32_t xferred_bytes)
{
    (void)xferred_bytes;
    return ep_addr == HBPROBE_LA_EP_OUT;
}
