/*
 * Copyright (c) 2013-2017 ARM Limited. All rights reserved.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the License); you may
 * not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an AS IS BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * ----------------------------------------------------------------------
 *
 * $Date:        1. December 2017
 * $Revision:    V2.0.0
 *
 * Project:      CMSIS-DAP Source
 * Title:        SW_DP.c CMSIS-DAP SW DP I/O
 *
 *---------------------------------------------------------------------------*/

#include "DAP_config.h"
#include "DAP.h"
#include "hbprobe_dap.h"
#include "esp_clk_tree.h"
#include "esp_cpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static portMUX_TYPE s_swd_mux = portMUX_INITIALIZER_UNLOCKED;

/*
 * Keep the actual SWD wire-timing kernel in IRAM. The USB/DAP command
 * dispatcher stays in flash; only SWD_Transfer() and its dedicated GPIO
 * helpers need deterministic instruction fetch for high-speed SWD.
 */
#ifndef HBPROBE_SWD_HOT_CODE_IRAM
#define HBPROBE_SWD_HOT_CODE_IRAM 1
#endif

#if HBPROBE_SWD_HOT_CODE_IRAM
#define HBPROBE_SWD_HOT_ATTR IRAM_ATTR
#else
#define HBPROBE_SWD_HOT_ATTR
#endif

#define HBPROBE_SWD_TRACE_BUFFER_SIZE 128U
#define HBPROBE_ENABLE_DEPRECATED_SPI_ASSIST_TRANSFER 0
#define HBPROBE_SWD_BENCH_MAGIC 0x5344424dU
#define HBPROBE_SWD_BENCH_VERSION 1U
#define HBPROBE_SWD_BENCH_MAX_ITERATIONS 1000000U
#define HBPROBE_SWD_BENCH_STATUS_NOT_DEDICATED (1U << 0)
#define HBPROBE_SWD_BENCH_STATUS_CAPPED (1U << 1)

enum {
  HBPROBE_SWD_TRACE_TRANSFER_START = 1U,
  HBPROBE_SWD_TRACE_REQUEST_END = 2U,
  HBPROBE_SWD_TRACE_TURNAROUND_START = 3U,
  HBPROBE_SWD_TRACE_ACK_SAMPLE = 4U,
  HBPROBE_SWD_TRACE_ACK_VALUE = 5U,
  HBPROBE_SWD_TRACE_DATA_START = 6U,
  HBPROBE_SWD_TRACE_DATA_END = 7U,
  HBPROBE_SWD_TRACE_PARITY_CHECK = 8U,
  HBPROBE_SWD_TRACE_TRANSFER_END = 9U,
};

static swd_trace_t s_swd_trace_buffer[HBPROBE_SWD_TRACE_BUFFER_SIZE];
static volatile uint32_t s_swd_trace_write_index;
static volatile uint32_t s_swd_trace_overflow_count;
static volatile uint32_t s_swd_trace_enabled;
static volatile uint32_t s_swd_trace_armed_once;
static volatile uint32_t s_swd_trace_active;
static volatile uint32_t s_swd_trace_captured;
static uint32_t s_swd_trace_timer_freq_hz;
static volatile uint32_t s_swd_bench_phase_active;
static uint32_t s_swd_bench_request_cycles;
static uint32_t s_swd_bench_ack_cycles;
static uint32_t s_swd_bench_data_cycles;
static volatile uint32_t s_swd_marker_profile_enabled;

static inline uint32_t HBPROBE_SWD_HOT_ATTR hbprobe_swd_trace_tick(void)
{
  return esp_cpu_get_cycle_count();
}

void hbprobe_swd_marker_profile_set(bool enabled)
{
  s_swd_marker_profile_enabled = enabled ? 1U : 0U;
  HBPROBE_SWD_MARKER_CLR();
  HBPROBE_SWD_STAGE_CLR();
}

static inline bool HBPROBE_SWD_HOT_ATTR hbprobe_swd_marker_profile_active(void)
{
  return s_swd_marker_profile_enabled != 0U;
}

static inline void HBPROBE_SWD_HOT_ATTR hbprobe_swd_marker_transfer_begin(bool active)
{
  if (active) {
    HBPROBE_SWD_STAGE_CLR();
    HBPROBE_SWD_MARKER_SET();
  }
}

static inline void HBPROBE_SWD_HOT_ATTR hbprobe_swd_marker_phase_ack(bool active)
{
  if (active) {
    HBPROBE_SWD_STAGE_SET();
  }
}

static inline void HBPROBE_SWD_HOT_ATTR hbprobe_swd_marker_phase_data(bool active)
{
  if (active) {
    HBPROBE_SWD_STAGE_CLR();
  }
}

static inline void HBPROBE_SWD_HOT_ATTR hbprobe_swd_marker_phase_post(bool active)
{
  if (active) {
    HBPROBE_SWD_STAGE_SET();
  }
}

static inline void HBPROBE_SWD_HOT_ATTR hbprobe_swd_marker_transfer_end(bool active)
{
  if (active) {
    HBPROBE_SWD_STAGE_CLR();
    HBPROBE_SWD_MARKER_CLR();
  }
}

static inline bool HBPROBE_SWD_HOT_ATTR hbprobe_swd_trace_is_idcode_read(uint32_t request)
{
  return (request & (DAP_TRANSFER_APnDP |
                     DAP_TRANSFER_RnW |
                     DAP_TRANSFER_A2 |
                     DAP_TRANSFER_A3)) == DAP_TRANSFER_RnW;
}

static inline void HBPROBE_SWD_HOT_ATTR hbprobe_swd_trace_put(uint16_t tag, uint16_t arg)
{
  if (!s_swd_trace_active) {
    return;
  }

  uint32_t index = s_swd_trace_write_index;
  if (index < HBPROBE_SWD_TRACE_BUFFER_SIZE) {
    s_swd_trace_buffer[index] = (swd_trace_t) {
      .tag = tag,
      .arg = arg,
      .t = hbprobe_swd_trace_tick(),
    };
    s_swd_trace_write_index = index + 1U;
  } else {
    s_swd_trace_overflow_count++;
  }
}

static inline bool HBPROBE_SWD_HOT_ATTR hbprobe_swd_trace_begin_if_armed(uint32_t request)
{
  if (!s_swd_trace_enabled || !s_swd_trace_armed_once || s_swd_trace_captured ||
      !hbprobe_swd_trace_is_idcode_read(request)) {
    return false;
  }

  s_swd_trace_active = 1U;
  HBPROBE_SWD_MARKER_SET();
  hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_TRANSFER_START, (uint16_t)(request & 0xFFFFU));
  return true;
}

static inline void HBPROBE_SWD_HOT_ATTR hbprobe_swd_trace_finish(uint8_t ack)
{
  if (!s_swd_trace_active) {
    return;
  }

  hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_TRANSFER_END, ack);
  HBPROBE_SWD_MARKER_CLR();
  s_swd_trace_active = 0U;
  s_swd_trace_enabled = 0U;
  s_swd_trace_armed_once = 0U;
  s_swd_trace_captured = 1U;
}

void hbprobe_swd_trace_clear(void)
{
  s_swd_trace_write_index = 0U;
  s_swd_trace_overflow_count = 0U;
  s_swd_trace_enabled = 0U;
  s_swd_trace_armed_once = 0U;
  s_swd_trace_active = 0U;
  s_swd_trace_captured = 0U;
  HBPROBE_SWD_MARKER_CLR();
}

void hbprobe_swd_trace_enable_idcode_once(void)
{
  hbprobe_swd_trace_clear();
  s_swd_trace_enabled = 1U;
  s_swd_trace_armed_once = 1U;
}

void hbprobe_swd_trace_disable(void)
{
  s_swd_trace_enabled = 0U;
  s_swd_trace_armed_once = 0U;
  s_swd_trace_active = 0U;
  HBPROBE_SWD_MARKER_CLR();
}

void hbprobe_swd_trace_get_info(hbprobe_swd_trace_info_t *info)
{
  if (info == NULL) {
    return;
  }

  if (s_swd_trace_timer_freq_hz == 0U) {
    uint32_t cpu_freq_hz = 0U;
    if (esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_CPU, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &cpu_freq_hz) == ESP_OK) {
      s_swd_trace_timer_freq_hz = cpu_freq_hz;
    }
  }

  *info = (hbprobe_swd_trace_info_t) {
    .timer_freq_hz = s_swd_trace_timer_freq_hz ? s_swd_trace_timer_freq_hz : CPU_CLOCK,
    .buffer_size = HBPROBE_SWD_TRACE_BUFFER_SIZE,
    .write_index = s_swd_trace_write_index,
    .overflow_count = s_swd_trace_overflow_count,
    .enabled = s_swd_trace_enabled,
    .armed_once = s_swd_trace_armed_once,
    .record_size = sizeof(swd_trace_t),
    .captured = s_swd_trace_captured,
  };
}

uint32_t hbprobe_swd_trace_read(uint32_t offset, uint8_t *data, uint32_t length)
{
  const uint32_t available = s_swd_trace_write_index * (uint32_t)sizeof(swd_trace_t);
  if (data == NULL || offset >= available) {
    return 0U;
  }
  uint32_t remaining = available - offset;
  if (length > remaining) {
    length = remaining;
  }
  memcpy(data, ((const uint8_t *)s_swd_trace_buffer) + offset, length);
  return length;
}

volatile uint32_t hbprobe_swd_delay_override[HBPROBE_SWD_DELAY_KIND_COUNT] = {
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
};

volatile uint32_t hbprobe_swd_delay_auto[HBPROBE_SWD_DELAY_KIND_COUNT] = {
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
  HBPROBE_SWD_DELAY_NO_OVERRIDE,
};

static volatile uint32_t s_swd_effective_line_delay;
static volatile uint32_t s_swd_effective_write_delay;
static volatile uint32_t s_swd_effective_read_delay;
static volatile uint32_t s_swd_effective_cycle_delay;

typedef struct {
  uint32_t clock_hz;
  uint32_t delay[HBPROBE_SWD_DELAY_KIND_COUNT];
} hbprobe_swd_delay_point_t;

static const hbprobe_swd_delay_point_t s_swd_gpio_delay_points[] = {
  { 100000U,  { 1632U, 1634U, 1625U, 1683U } },
  { 500000U,  { 197U,  200U,  199U,  245U  } },
  { 1000000U, { 14U,   10U,   6U,    56U   } },
  { 2000000U, { 11U,   5U,    6U,    11U   } },
  { 10000000U,{ 1U,    0U,    0U,    1U    } },
};

static uint32_t hbprobe_swd_delay_period_ps(uint32_t clock_hz) {
  if (clock_hz == 0U) {
    return 0U;
  }
  return (uint32_t)(1000000000000ULL / clock_hz);
}

static uint32_t hbprobe_swd_delay_interp(uint32_t clock_hz,
                                         const hbprobe_swd_delay_point_t *slow,
                                         const hbprobe_swd_delay_point_t *fast,
                                         uint32_t kind) {
  uint32_t p_slow = hbprobe_swd_delay_period_ps(slow->clock_hz);
  uint32_t p_fast = hbprobe_swd_delay_period_ps(fast->clock_hz);
  uint32_t p_req = hbprobe_swd_delay_period_ps(clock_hz);
  uint32_t d_slow = slow->delay[kind];
  uint32_t d_fast = fast->delay[kind];
  uint32_t span;
  uint32_t pos;

  if (p_slow <= p_fast) {
    return d_fast;
  }
  if (p_req >= p_slow) {
    return d_slow;
  }
  if (p_req <= p_fast) {
    return d_fast;
  }

  span = p_slow - p_fast;
  pos = p_req - p_fast;
  if (d_slow >= d_fast) {
    return d_fast + (uint32_t)(((uint64_t)(d_slow - d_fast) * pos + (span / 2U)) / span);
  }
  return d_fast - (uint32_t)(((uint64_t)(d_fast - d_slow) * pos + (span / 2U)) / span);
}

static void hbprobe_swd_delay_update_fast_clock(void) {
  s_swd_effective_line_delay =
    HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_LINE, DAP_Data.clock_delay);
  s_swd_effective_write_delay =
    HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_WRITE, DAP_Data.clock_delay);
  s_swd_effective_read_delay =
    HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_READ, DAP_Data.clock_delay);
  s_swd_effective_cycle_delay =
    HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_CYCLE, DAP_Data.clock_delay);

  DAP_Data.fast_clock = (uint8_t)((s_swd_effective_line_delay == 0U) &&
                                  (s_swd_effective_write_delay == 0U) &&
                                  (s_swd_effective_read_delay == 0U) &&
                                  (s_swd_effective_cycle_delay == 0U));
}

void hbprobe_swd_delay_auto_set(uint32_t clock_hz, uint32_t nominal_delay) {
  const uint32_t point_count = sizeof(s_swd_gpio_delay_points) / sizeof(s_swd_gpio_delay_points[0]);

  (void)nominal_delay;

  if (clock_hz < s_swd_gpio_delay_points[0].clock_hz) {
    for (uint32_t i = 0U; i < HBPROBE_SWD_DELAY_KIND_COUNT; i++) {
      hbprobe_swd_delay_auto[i] = HBPROBE_SWD_DELAY_NO_OVERRIDE;
    }
    hbprobe_swd_delay_update_fast_clock();
    return;
  }

  for (uint32_t i = 0U; i < HBPROBE_SWD_DELAY_KIND_COUNT; i++) {
    if (clock_hz >= s_swd_gpio_delay_points[point_count - 1U].clock_hz) {
      hbprobe_swd_delay_auto[i] = s_swd_gpio_delay_points[point_count - 1U].delay[i];
      continue;
    }
    for (uint32_t j = 0U; j < point_count - 1U; j++) {
      const hbprobe_swd_delay_point_t *slow = &s_swd_gpio_delay_points[j];
      const hbprobe_swd_delay_point_t *fast = &s_swd_gpio_delay_points[j + 1U];
      if ((clock_hz >= slow->clock_hz) && (clock_hz <= fast->clock_hz)) {
        hbprobe_swd_delay_auto[i] = hbprobe_swd_delay_interp(clock_hz, slow, fast, i);
        break;
      }
    }
  }
  hbprobe_swd_delay_update_fast_clock();
}

void hbprobe_swd_delay_override_set(uint32_t selector, uint32_t delay) {
  if (selector == 0U) {
    for (uint32_t i = 0U; i < HBPROBE_SWD_DELAY_KIND_COUNT; i++) {
      hbprobe_swd_delay_override[i] = HBPROBE_SWD_DELAY_NO_OVERRIDE;
    }
  } else if (selector == 5U) {
    for (uint32_t i = 0U; i < HBPROBE_SWD_DELAY_KIND_COUNT; i++) {
      hbprobe_swd_delay_override[i] = delay;
    }
  } else if (selector <= HBPROBE_SWD_DELAY_KIND_COUNT) {
    hbprobe_swd_delay_override[selector - 1U] = delay;
  }
  hbprobe_swd_delay_update_fast_clock();
}

void hbprobe_swd_delay_override_get(hbprobe_swd_delay_status_t *status) {
  if (status == NULL) {
    return;
  }

  *status = (hbprobe_swd_delay_status_t) {
    .magic = 0x53445744U,
    .nominal_delay = DAP_Data.clock_delay,
    .line_delay = hbprobe_swd_delay_override[HBPROBE_SWD_DELAY_KIND_LINE],
    .write_delay = hbprobe_swd_delay_override[HBPROBE_SWD_DELAY_KIND_WRITE],
    .read_delay = hbprobe_swd_delay_override[HBPROBE_SWD_DELAY_KIND_READ],
    .cycle_delay = hbprobe_swd_delay_override[HBPROBE_SWD_DELAY_KIND_CYCLE],
    .requested_hz = DAP_Data.nominal_clock,
    .auto_line_delay = hbprobe_swd_delay_auto[HBPROBE_SWD_DELAY_KIND_LINE],
    .auto_write_delay = hbprobe_swd_delay_auto[HBPROBE_SWD_DELAY_KIND_WRITE],
    .auto_read_delay = hbprobe_swd_delay_auto[HBPROBE_SWD_DELAY_KIND_READ],
    .auto_cycle_delay = hbprobe_swd_delay_auto[HBPROBE_SWD_DELAY_KIND_CYCLE],
    .effective_line_delay = s_swd_effective_line_delay,
    .effective_write_delay = s_swd_effective_write_delay,
    .effective_read_delay = s_swd_effective_read_delay,
    .effective_cycle_delay = s_swd_effective_cycle_delay,
    .fast_clock = DAP_Data.fast_clock,
  };
}

#if defined(__CC_ARM)
#pragma push
#pragma O3
#pragma Otime
#elif defined(__GNUC__) && !defined(__ARMCC_VERSION)
#pragma GCC push_options
#pragma GCC optimize("O3")
#endif

// SW Macros

#define PIN_SWCLK_SET PIN_SWCLK_TCK_SET
#define PIN_SWCLK_CLR PIN_SWCLK_TCK_CLR

#define PIN_DELAY_KIND(kind) do {                                             \
  if (DAP_Data.fast_clock == 0U) {                                             \
    PIN_DELAY_SWCLK(HBPROBE_SWD_DELAY((kind), DAP_Data.clock_delay));          \
  }                                                                            \
} while (0)

#define PIN_DELAY_LINE()  PIN_DELAY_KIND(HBPROBE_SWD_DELAY_KIND_LINE)
#define PIN_DELAY_WRITE() PIN_DELAY_KIND(HBPROBE_SWD_DELAY_KIND_WRITE)
#define PIN_DELAY_READ()  PIN_DELAY_KIND(HBPROBE_SWD_DELAY_KIND_READ)
#define PIN_DELAY_CYCLE() PIN_DELAY_KIND(HBPROBE_SWD_DELAY_KIND_CYCLE)

#define PIN_SWCLK_FAST_SET()         PIN_SWCLK_TCK_SET()
#define PIN_SWCLK_FAST_CLR()         PIN_SWCLK_TCK_CLR()
#define PIN_SWDIO_FAST_SET()         PIN_SWDIO_TMS_SET()
#define PIN_SWDIO_FAST_CLR()         PIN_SWDIO_TMS_CLR()
#define PIN_SWDIO_FAST_IN()          PIN_SWDIO_IN()
#define PIN_SWDIO_FAST_OUT(bit)      do {                                      \
  if ((bit) & 1U) {                                                            \
    PIN_SWDIO_FAST_SET();                                                      \
  } else {                                                                     \
    PIN_SWDIO_FAST_CLR();                                                      \
  }                                                                            \
} while (0)
#define PIN_SWDIO_FAST_OUT_TRACK(bit, level) do {                              \
  uint32_t _swdio_bit = (bit) & 1U;                                             \
  if (_swdio_bit != (level)) {                                                  \
    if (_swdio_bit) {                                                           \
      PIN_SWDIO_FAST_SET();                                                     \
    } else {                                                                    \
      PIN_SWDIO_FAST_CLR();                                                     \
    }                                                                           \
    (level) = _swdio_bit;                                                       \
  }                                                                             \
} while (0)

#define SW_CLOCK_CYCLE_FAST()        do {                                      \
  PIN_SWCLK_FAST_CLR();                                                        \
  PIN_SWCLK_FAST_SET();                                                        \
} while (0)

#define SW_WRITE_BIT_FAST(bit)       do {                                      \
  PIN_SWDIO_FAST_OUT(bit);                                                     \
  PIN_SWCLK_FAST_CLR();                                                        \
  PIN_SWCLK_FAST_SET();                                                        \
} while (0)

#define SW_WRITE_BIT_FAST_TRACK(bit, level) do {                               \
  PIN_SWDIO_FAST_OUT_TRACK((bit), (level));                                     \
  PIN_SWCLK_FAST_CLR();                                                        \
  PIN_SWCLK_FAST_SET();                                                        \
} while (0)

#define SW_READ_BIT_FAST(bit)        do {                                      \
  PIN_SWCLK_FAST_CLR();                                                        \
  bit = PIN_SWDIO_FAST_IN();                                                   \
  PIN_SWCLK_FAST_SET();                                                        \
} while (0)

#define SW_READ_ACK_FAST(ack_value)   do {                                     \
  uint32_t _ack_in0;                                                           \
  uint32_t _ack_in1;                                                           \
  uint32_t _ack_in2;                                                           \
  PIN_SWCLK_FAST_CLR();                                                        \
  _ack_in0 = PIN_SWDIO_FAST_IN();                                              \
  PIN_SWCLK_FAST_SET();                                                        \
  PIN_SWCLK_FAST_CLR();                                                        \
  _ack_in1 = PIN_SWDIO_FAST_IN();                                              \
  PIN_SWCLK_FAST_SET();                                                        \
  PIN_SWCLK_FAST_CLR();                                                        \
  _ack_in2 = PIN_SWDIO_FAST_IN();                                              \
  PIN_SWCLK_FAST_SET();                                                        \
  (ack_value) = ((_ack_in0 & 1U) << 0) |                                       \
                ((_ack_in1 & 1U) << 1) |                                       \
                ((_ack_in2 & 1U) << 2);                                        \
} while (0)

#define SW_READ_DATA_FAST_STEP(index) do {                                     \
  SW_READ_BIT_FAST(bit);                                                       \
  parity ^= bit;                                                               \
  val |= bit << (index);                                                       \
} while (0)

#define SW_WRITE_DATA_FAST_STEP(index) do {                                    \
  bit = (val >> (index)) & 1U;                                                  \
  SW_WRITE_BIT_FAST_TRACK(bit, swdio_level);                                    \
  parity ^= bit;                                                               \
} while (0)

#define DEDIC_SWCLK_FAST_SET()      hbprobe_dedicated_swclk_set()
#define DEDIC_SWCLK_FAST_CLR()      hbprobe_dedicated_swclk_clr()
#define DEDIC_SWDIO_FAST_SET()      hbprobe_dedicated_swdio_set()
#define DEDIC_SWDIO_FAST_CLR()      hbprobe_dedicated_swdio_clr()
#define DEDIC_SWDIO_FAST_IN()       hbprobe_dedicated_swdio_in()
#define DEDIC_SWDIO_OUT_ENABLE()    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWDIO_MASK)
#define DEDIC_SWDIO_OUT_DISABLE()   hbprobe_dedicated_output_disable(HBPROBE_DEDIC_SWDIO_MASK)
static void HBPROBE_SWD_HOT_ATTR __attribute__((noinline)) hbprobe_swd_dedicated_delay(uint32_t delay)
{
  while (delay-- != 0U) {
    __NOP();
  }
}
#define DEDIC_DELAY_VALUE(delay_value) do {                                     \
  uint32_t _swd_delay = (delay_value);                                          \
  if (_swd_delay == 1U) {                                                       \
    __NOP();                                                                    \
  } else if (_swd_delay != 0U) {                                                \
    hbprobe_swd_dedicated_delay(_swd_delay);                                    \
  }                                                                             \
} while (0)
#define DEDIC_DELAY_LINE()  DEDIC_DELAY_VALUE(s_swd_effective_line_delay)
#define DEDIC_DELAY_WRITE() DEDIC_DELAY_VALUE(s_swd_effective_write_delay)
#define DEDIC_DELAY_READ()  DEDIC_DELAY_VALUE(s_swd_effective_read_delay)
#define DEDIC_DELAY_CYCLE() DEDIC_DELAY_VALUE(s_swd_effective_cycle_delay)
#define DEDIC_SWDIO_FAST_OUT_TRACK(bit, level) do {                            \
  uint32_t _swdio_bit = (bit) & 1U;                                             \
  if (_swdio_bit != (level)) {                                                  \
    if (_swdio_bit) {                                                           \
      DEDIC_SWDIO_FAST_SET();                                                   \
    } else {                                                                    \
      DEDIC_SWDIO_FAST_CLR();                                                   \
    }                                                                           \
    (level) = _swdio_bit;                                                       \
  }                                                                             \
} while (0)
#define DEDIC_CLOCK_CYCLE_FAST() do {                                           \
  DEDIC_SWCLK_FAST_CLR();                                                       \
  DEDIC_DELAY_CYCLE();                                                          \
  DEDIC_SWCLK_FAST_SET();                                                       \
  DEDIC_DELAY_CYCLE();                                                          \
} while (0)
#define DEDIC_LINE_CLOCK_CYCLE_FAST() do {                                      \
  DEDIC_SWCLK_FAST_CLR();                                                       \
  DEDIC_DELAY_LINE();                                                           \
  DEDIC_SWCLK_FAST_SET();                                                       \
  DEDIC_DELAY_LINE();                                                           \
} while (0)
#define DEDIC_WRITE_BIT_FAST_TRACK(bit, level) do {                             \
  DEDIC_SWDIO_FAST_OUT_TRACK((bit), (level));                                   \
  DEDIC_SWCLK_FAST_CLR();                                                       \
  DEDIC_DELAY_WRITE();                                                          \
  DEDIC_SWCLK_FAST_SET();                                                       \
  DEDIC_DELAY_WRITE();                                                          \
} while (0)
#define DEDIC_READ_BIT_FAST(bit) do {                                           \
  uint32_t _swdio_raw;                                                          \
  DEDIC_SWCLK_FAST_CLR();                                                       \
  DEDIC_DELAY_READ();                                                           \
  _swdio_raw = hbprobe_dedicated_read_in();                                     \
  DEDIC_SWCLK_FAST_SET();                                                       \
  DEDIC_DELAY_READ();                                                           \
  bit = (_swdio_raw >> HBPROBE_DEDIC_SWDIO_CH) & 1U;                            \
} while (0)
#define DEDIC_READ_DATA_FAST_STEP(index) do {                                   \
  DEDIC_READ_BIT_FAST(bit);                                                     \
  parity ^= bit;                                                               \
  val |= bit << (index);                                                       \
} while (0)
#define DEDIC_WRITE_DATA_FAST_STEP(index) do {                                  \
  bit = (val >> (index)) & 1U;                                                  \
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);                                 \
  parity ^= bit;                                                               \
} while (0)

#define DEDIC_OUT_BASE_MASK                                                     \
  (HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK)
#define DEDIC_OUT_STATE(base, swdio_level)                                      \
  ((base) | (((swdio_level) & 1U) ? HBPROBE_DEDIC_SWDIO_MASK : 0U))
/*
 * Zero-delay SWD still needs a balanced low half-cycle. Without this padding,
 * the high half absorbs the next bit's shift/branch/decode work and SWCLK duty
 * becomes visibly high-heavy. Keep this fixed until LA phase data says
 * otherwise, then tune it before changing requested SWD frequency.
 */
#define HBPROBE_SWD_NODELAY_LOW_PAD_ASM                                         \
  "addi x0, x0, 0\n"                                                            \
  "addi x0, x0, 0\n"                                                            \
  "addi x0, x0, 0\n"                                                            \
  "addi x0, x0, 0\n"                                                            \
  "addi x0, x0, 0\n"
static inline void HBPROBE_SWD_HOT_ATTR __attribute__((always_inline))
hbprobe_swd_nodelay_low_pad(void)
{
  asm volatile (HBPROBE_SWD_NODELAY_LOW_PAD_ASM ::: "memory");
}
#define DEDIC_WRITE_BIT_NODELAY(bit, level, base) do {                          \
  uint32_t _swdio_bit = (bit) & 1U;                                             \
  uint32_t _out_low = DEDIC_OUT_STATE((base), _swdio_bit);                      \
  hbprobe_dedicated_write_all(_out_low);                                        \
  hbprobe_swd_nodelay_low_pad();                                                \
  hbprobe_dedicated_write_all(_out_low | HBPROBE_DEDIC_SWCLK_MASK);             \
  (level) = _swdio_bit;                                                         \
} while (0)
#define DEDIC_CLOCK_CYCLE_NODELAY(base, level) do {                             \
  uint32_t _out_low = DEDIC_OUT_STATE((base), (level));                         \
  hbprobe_dedicated_write_all(_out_low);                                        \
  hbprobe_swd_nodelay_low_pad();                                                \
  hbprobe_dedicated_write_all(_out_low | HBPROBE_DEDIC_SWCLK_MASK);             \
} while (0)
#define DEDIC_READ_BIT_NODELAY(bit, base, level) do {                           \
  uint32_t _out_low = DEDIC_OUT_STATE((base), (level));                         \
  uint32_t _swdio_raw;                                                          \
  hbprobe_dedicated_write_all(_out_low);                                        \
  _swdio_raw = hbprobe_dedicated_read_in();                                     \
  hbprobe_swd_nodelay_low_pad();                                                \
  hbprobe_dedicated_write_all(_out_low | HBPROBE_DEDIC_SWCLK_MASK);             \
  bit = (_swdio_raw >> HBPROBE_DEDIC_SWDIO_CH) & 1U;                            \
} while (0)
#define DEDIC_READ_DATA_NODELAY_STEP(index, base, level) do {                   \
  DEDIC_READ_BIT_NODELAY(bit, (base), (level));                                 \
  val |= bit << (index);                                                        \
} while (0)
#define DEDIC_WRITE_DATA_NODELAY_STEP(index, base) do {                         \
  DEDIC_WRITE_BIT_NODELAY(val >> (index), swdio_level, (base));                 \
} while (0)

static inline uint32_t HBPROBE_SWD_HOT_ATTR __attribute__((always_inline))
hbprobe_swd_parity_inline(uint32_t value)
{
  value ^= value >> 16U;
  value ^= value >> 8U;
  value ^= value >> 4U;
  return (0x6996U >> (value & 0x0FU)) & 1U;
}

static inline uint32_t HBPROBE_SWD_HOT_ATTR __attribute__((always_inline))
hbprobe_swd_write_lsb_bits_nodelay(uint32_t bits, uint32_t count, uint32_t out_base)
{
  const uint32_t original_bits = bits;
  const uint32_t original_count = count;
  uint32_t low;
  uint32_t high;
  uint32_t next;
  uint32_t next_low;

  asm volatile (
    "andi %[next], %[bits], 1\n"
    "slli %[low], %[next], 1\n"
    "or %[low], %[low], %[base]\n"
    "1:\n"
    "csrw 0x805, %[low]\n"
    "srli %[bits], %[bits], 1\n"
    "addi %[count], %[count], -1\n"
    "andi %[next], %[bits], 1\n"
    "slli %[next_low], %[next], 1\n"
    "or %[next_low], %[next_low], %[base]\n"
    "ori %[high], %[low], 1\n"
    HBPROBE_SWD_NODELAY_LOW_PAD_ASM
    "mv %[low], %[next_low]\n"
    "csrw 0x805, %[high]\n"
    "bnez %[count], 1b\n"
    : [bits] "+r" (bits),
      [count] "+r" (count),
      [low] "=&r" (low),
      [high] "=&r" (high),
      [next] "=&r" (next),
      [next_low] "=&r" (next_low)
    : [base] "r" (out_base)
    : "memory");

  return (original_bits >> (original_count - 1U)) & 1U;
}

static inline uint32_t HBPROBE_SWD_HOT_ATTR __attribute__((always_inline))
hbprobe_swd_read_lsb32_nodelay(uint32_t out_low, uint32_t out_high)
{
  uint32_t value;
  uint32_t raw;
  uint32_t count = 32U;

  asm volatile (
    "li %[value], 0\n"
    "1:\n"
    "csrw 0x805, %[low]\n"
    "csrr %[raw], 0x804\n"
    HBPROBE_SWD_NODELAY_LOW_PAD_ASM
    "csrw 0x805, %[high]\n"
    "andi %[raw], %[raw], 2\n"
    "slli %[raw], %[raw], 30\n"
    "srli %[value], %[value], 1\n"
    "or %[value], %[value], %[raw]\n"
    "addi %[count], %[count], -1\n"
    "bnez %[count], 1b\n"
    : [value] "=&r" (value),
      [raw] "=&r" (raw),
      [count] "+r" (count)
    : [low] "r" (out_low),
      [high] "r" (out_high)
    : "memory");

  return value;
}

#define SW_CLOCK_CYCLE()                \
  PIN_SWCLK_CLR();                      \
  PIN_DELAY_CYCLE();                    \
  PIN_SWCLK_SET();                      \
  PIN_DELAY_CYCLE()

#define SW_LINE_CLOCK_CYCLE()           \
  PIN_SWCLK_CLR();                      \
  PIN_DELAY_LINE();                     \
  PIN_SWCLK_SET();                      \
  PIN_DELAY_LINE()

#define SW_WRITE_BIT(bit)               \
  PIN_SWDIO_OUT(bit);                   \
  PIN_SWCLK_CLR();                      \
  PIN_DELAY_WRITE();                    \
  PIN_SWCLK_SET();                      \
  PIN_DELAY_WRITE()

#define SW_READ_BIT(bit)                \
  PIN_SWCLK_CLR();                      \
  PIN_DELAY_READ();                     \
  bit = PIN_SWDIO_IN();                 \
  PIN_SWCLK_SET();                      \
  PIN_DELAY_READ()


// Generate SWJ Sequence
//   count:  sequence bit count
//   data:   pointer to sequence bit data
//   return: none
#if ((DAP_SWD != 0) || (DAP_JTAG != 0))
__WEAK void HBPROBE_SWD_HOT_ATTR SWJ_Sequence (uint32_t count, const uint8_t *data) {
  uint32_t val;
  uint32_t n;
  uint32_t swdio_level;
  const bool dedicated_fast = hbprobe_dedicated_io_fast_enabled();

  if (!dedicated_fast && hbprobe_swd_spi_sequence_out(count, data)) {
    return;
  }

  taskENTER_CRITICAL(&s_swd_mux);
  val = 0U;
  n = 0U;
  if (dedicated_fast) {
    swdio_level = 1U;
    DEDIC_SWDIO_FAST_SET();
    while (count--) {
      if (n == 0U) {
        val = *data++;
        n = 8U;
      }
      DEDIC_SWDIO_FAST_OUT_TRACK(val, swdio_level);
      DEDIC_LINE_CLOCK_CYCLE_FAST();
      val >>= 1;
      n--;
    }
  } else if (DAP_Data.fast_clock != 0U) {
    swdio_level = 1U;
    PIN_SWDIO_FAST_SET();
    while (count--) {
      if (n == 0U) {
        val = *data++;
        n = 8U;
      }
      PIN_SWDIO_FAST_OUT_TRACK(val, swdio_level);
      SW_CLOCK_CYCLE_FAST();
      val >>= 1;
      n--;
    }
  } else {
    while (count--) {
      if (n == 0U) {
        val = *data++;
        n = 8U;
      }
      if (val & 1U) {
        PIN_SWDIO_TMS_SET();
      } else {
        PIN_SWDIO_TMS_CLR();
      }
      SW_LINE_CLOCK_CYCLE();
      val >>= 1;
      n--;
    }
  }
  taskEXIT_CRITICAL(&s_swd_mux);
}
#endif


// Generate SWD Sequence
//   info:   sequence information
//   swdo:   pointer to SWDIO generated data
//   swdi:   pointer to SWDIO captured data
//   return: none
#if (DAP_SWD != 0)
__WEAK void HBPROBE_SWD_HOT_ATTR SWD_Sequence (uint32_t info, const uint8_t *swdo, uint8_t *swdi) {
  uint32_t val;
  uint32_t bit;
  uint32_t n, k;
  uint32_t swdio_level;
  const bool dedicated_fast = hbprobe_dedicated_io_fast_enabled();

  n = info & SWD_SEQUENCE_CLK;
  if (n == 0U) {
    n = 64U;
  }

  taskENTER_CRITICAL(&s_swd_mux);
  if (info & SWD_SEQUENCE_DIN) {
    if (dedicated_fast) {
      while (n) {
        val = 0U;
        for (k = 8U; k && n; k--, n--) {
          DEDIC_READ_BIT_FAST(bit);
          val >>= 1;
          val  |= bit << 7;
        }
        val >>= k;
        *swdi++ = (uint8_t)val;
      }
    } else if (DAP_Data.fast_clock != 0U) {
      while (n) {
        val = 0U;
        for (k = 8U; k && n; k--, n--) {
          SW_READ_BIT_FAST(bit);
          val >>= 1;
          val  |= bit << 7;
        }
        val >>= k;
        *swdi++ = (uint8_t)val;
      }
    } else {
      while (n) {
        val = 0U;
        for (k = 8U; k && n; k--, n--) {
          SW_READ_BIT(bit);
          val >>= 1;
          val  |= bit << 7;
        }
        val >>= k;
        *swdi++ = (uint8_t)val;
      }
    }
  } else {
    taskEXIT_CRITICAL(&s_swd_mux);
    if (!dedicated_fast && hbprobe_swd_spi_sequence_out(n, swdo)) {
      return;
    }
    taskENTER_CRITICAL(&s_swd_mux);
    if (dedicated_fast) {
      swdio_level = 1U;
      DEDIC_SWDIO_FAST_SET();
      while (n) {
        val = *swdo++;
        for (k = 8U; k && n; k--, n--) {
          DEDIC_WRITE_BIT_FAST_TRACK(val, swdio_level);
          val >>= 1;
        }
      }
    } else if (DAP_Data.fast_clock != 0U) {
      swdio_level = 1U;
      PIN_SWDIO_FAST_SET();
      while (n) {
        val = *swdo++;
        for (k = 8U; k && n; k--, n--) {
          SW_WRITE_BIT_FAST_TRACK(val, swdio_level);
          val >>= 1;
        }
      }
    } else {
      while (n) {
        val = *swdo++;
        for (k = 8U; k && n; k--, n--) {
          SW_WRITE_BIT(val);
          val >>= 1;
        }
      }
    }
  }
  taskEXIT_CRITICAL(&s_swd_mux);
}
#endif


#if (DAP_SWD != 0)

#define HBPROBE_SWD_FALLBACK_ATTR

// SWD Transfer I/O
//   request: A[3:2] RnW APnDP
//   data:    DATA[31:0]
//   return:  ACK[2:0]
#define SWD_TransferFunction(speed)     /**/                                    \
static uint8_t HBPROBE_SWD_FALLBACK_ATTR SWD_Transfer##speed (uint32_t request, uint32_t *data) { \
  uint32_t ack;                                                                 \
  uint32_t bit;                                                                 \
  uint32_t val;                                                                 \
  uint32_t parity;                                                              \
  uint64_t bits_in;                                                             \
  const hbprobe_swd_io_mode_t io_mode = HBPROBE_SWD_IO_GPIO_ONLY;               \
  uint32_t fast_gpio = 0U;                                                       \
                                                                                 \
  uint32_t n;                                                                   \
                                                                                \
  if (io_mode == HBPROBE_SWD_IO_SPI_DATA32) {                                   \
    hbprobe_swd_gpio_restore(1U);                                                \
    if (request & DAP_TRANSFER_RnW) {                                            \
      (void)hbprobe_swd_spi_prepare_data32_in();                                 \
      hbprobe_swd_gpio_restore(1U);                                              \
    }                                                                            \
  }                                                                             \
                                                                                 \
  /* Packet Request */                                                          \
  if ((io_mode == HBPROBE_SWD_IO_GPIO_ONLY) ||                                  \
      (io_mode == HBPROBE_SWD_IO_DEDICATED) ||                                  \
      (io_mode == HBPROBE_SWD_IO_SPI_DATA32) ||                                 \
      !hbprobe_swd_spi_request_out(request)) {                                  \
    parity = 0U;                                                                \
    SW_WRITE_BIT(1U);                   /* Start Bit */                         \
    bit = request >> 0;                                                         \
    SW_WRITE_BIT(bit);                  /* APnDP Bit */                         \
    parity += bit;                                                              \
    bit = request >> 1;                                                         \
    SW_WRITE_BIT(bit);                  /* RnW Bit */                           \
    parity += bit;                                                              \
    bit = request >> 2;                                                         \
    SW_WRITE_BIT(bit);                  /* A2 Bit */                            \
    parity += bit;                                                              \
    bit = request >> 3;                                                         \
    SW_WRITE_BIT(bit);                  /* A3 Bit */                            \
    parity += bit;                                                              \
    SW_WRITE_BIT(parity);               /* Parity Bit */                        \
    SW_WRITE_BIT(0U);                   /* Stop Bit */                          \
    SW_WRITE_BIT(1U);                   /* Park Bit */                          \
  }                                                                             \
                                                                                \
  /* Turnaround */                                                              \
  HBPROBE_SWD_MARKER_CLR();                                                     \
  PIN_SWDIO_OUT_DISABLE();                                                      \
  if (fast_gpio) {                                                              \
    for (n = DAP_Data.swd_conf.turnaround; n; n--) {                            \
      SW_CLOCK_CYCLE_FAST();                                                    \
    }                                                                           \
  } else {                                                                      \
    for (n = DAP_Data.swd_conf.turnaround; n; n--) {                            \
      SW_CLOCK_CYCLE();                                                         \
    }                                                                           \
  }                                                                             \
                                                                                 \
  if ((request & DAP_TRANSFER_RnW) &&                                            \
      ((io_mode == HBPROBE_SWD_IO_SPI_RX32) || (io_mode == HBPROBE_SWD_IO_SPI_BYTE))) {\
    (void)hbprobe_swd_spi_prepare_data32_in();                                   \
  }                                                                             \
                                                                                \
  /* Acknowledge response */                                                    \
  if ((io_mode == HBPROBE_SWD_IO_SPI_SPLIT) && hbprobe_swd_spi_bits_in(3U, &bits_in)) {\
    ack = (uint32_t)bits_in & 0x07U;                                            \
  } else if (fast_gpio) {                                                       \
    SW_READ_ACK_FAST(ack);                                                      \
  } else {                                                                      \
    SW_READ_BIT(bit);                                                           \
    ack  = bit << 0;                                                            \
    SW_READ_BIT(bit);                                                           \
    ack |= bit << 1;                                                            \
    SW_READ_BIT(bit);                                                           \
    ack |= bit << 2;                                                            \
  }                                                                             \
                                                                                \
  if (ack == DAP_TRANSFER_OK) {         /* OK response */                       \
    /* Data transfer */                                                         \
    if (request & DAP_TRANSFER_RnW) {                                           \
      HBPROBE_SWD_MARKER_SET();                                                 \
      /* Read data */                                                           \
      if (((io_mode == HBPROBE_SWD_IO_SPI_RX32) || (io_mode == HBPROBE_SWD_IO_SPI_BYTE) || (io_mode == HBPROBE_SWD_IO_SPI_DATA32)) && hbprobe_swd_spi_data32_in_parity(&val, &bit)) {\
        if ((__builtin_parity(val) ^ bit) & 1U) {                               \
          ack = DAP_TRANSFER_ERROR;                                             \
        }                                                                       \
      } else if (((io_mode == HBPROBE_SWD_IO_SPI_RX32) || (io_mode == HBPROBE_SWD_IO_SPI_BYTE) || (io_mode == HBPROBE_SWD_IO_SPI_DATA32)) && hbprobe_swd_spi_data32_in(&val)) {\
        SW_READ_BIT(bit);               /* Read Parity */                       \
        if ((__builtin_parity(val) ^ bit) & 1U) {                               \
          ack = DAP_TRANSFER_ERROR;                                             \
        }                                                                       \
      } else if ((io_mode == HBPROBE_SWD_IO_SPI_SPLIT) && hbprobe_swd_spi_bits_in(33U, &bits_in)) {\
        val = (uint32_t)bits_in;                                                \
        bit = (uint32_t)(bits_in >> 32) & 1U;                                   \
        if ((__builtin_parity(val) ^ bit) & 1U) {                               \
          ack = DAP_TRANSFER_ERROR;                                             \
        }                                                                       \
      } else {                                                                  \
        val = 0U;                                                               \
        parity = 0U;                                                            \
        for (n = 32U; n; n--) {                                                 \
          SW_READ_BIT(bit);             /* Read RDATA[0:31] */                  \
          parity += bit;                                                        \
          val >>= 1;                                                            \
          val  |= bit << 31;                                                    \
        }                                                                       \
        SW_READ_BIT(bit);               /* Read Parity */                       \
        if ((parity ^ bit) & 1U) {                                              \
          ack = DAP_TRANSFER_ERROR;                                             \
        }                                                                       \
      }                                                                         \
      if (data) { *data = val; }                                                \
      /* Turnaround */                                                          \
      if (fast_gpio) {                                                          \
        for (n = DAP_Data.swd_conf.turnaround; n; n--) {                        \
          SW_CLOCK_CYCLE_FAST();                                                \
        }                                                                       \
      } else {                                                                  \
        for (n = DAP_Data.swd_conf.turnaround; n; n--) {                        \
          SW_CLOCK_CYCLE();                                                     \
        }                                                                       \
      }                                                                         \
      PIN_SWDIO_OUT_ENABLE();                                                   \
    } else {                                                                    \
      /* Turnaround */                                                          \
      if (fast_gpio) {                                                          \
        for (n = DAP_Data.swd_conf.turnaround; n; n--) {                        \
          SW_CLOCK_CYCLE_FAST();                                                \
        }                                                                       \
      } else {                                                                  \
        for (n = DAP_Data.swd_conf.turnaround; n; n--) {                        \
          SW_CLOCK_CYCLE();                                                     \
        }                                                                       \
      }                                                                         \
      PIN_SWDIO_OUT_ENABLE();                                                   \
      /* Write data */                                                          \
      val = *data;                                                              \
      if ((io_mode == HBPROBE_SWD_IO_SPI_BYTE) || (io_mode == HBPROBE_SWD_IO_SPI_DATA32)) {\
        if (hbprobe_swd_spi_data32_out(val)) {                                  \
          if (fast_gpio) {                                                      \
            SW_WRITE_BIT_FAST(__builtin_parity(val) & 1U);                      \
          } else {                                                              \
            SW_WRITE_BIT(__builtin_parity(val) & 1U);                           \
          }                                                                     \
        } else {                                                                \
          parity = 0U;                                                          \
          for (n = 32U; n; n--) {                                               \
            SW_WRITE_BIT(val);          /* Write WDATA[0:31] */                 \
            parity += val;                                                      \
            val >>= 1;                                                          \
          }                                                                     \
          SW_WRITE_BIT(parity);         /* Write Parity Bit */                  \
        }                                                                       \
      } else if ((io_mode == HBPROBE_SWD_IO_GPIO_ONLY) ||                       \
                 (io_mode == HBPROBE_SWD_IO_DEDICATED) ||                       \
                 !hbprobe_swd_spi_write_data_out(val)) {                        \
        parity = 0U;                                                            \
        for (n = 32U; n; n--) {                                                 \
          SW_WRITE_BIT(val);            /* Write WDATA[0:31] */                 \
          parity += val;                                                        \
          val >>= 1;                                                            \
        }                                                                       \
        SW_WRITE_BIT(parity);           /* Write Parity Bit */                  \
      }                                                                         \
    }                                                                           \
    /* Capture Timestamp */                                                     \
    if (request & DAP_TRANSFER_TIMESTAMP) {                                     \
      DAP_Data.timestamp = TIMESTAMP_GET();                                     \
    }                                                                           \
    /* Idle cycles */                                                           \
    n = DAP_Data.transfer.idle_cycles;                                          \
    if (n) {                                                                    \
      PIN_SWDIO_OUT(0U);                                                        \
      if (fast_gpio) {                                                          \
        for (; n; n--) {                                                        \
          SW_CLOCK_CYCLE_FAST();                                                \
        }                                                                       \
      } else {                                                                  \
        for (; n; n--) {                                                        \
          SW_CLOCK_CYCLE();                                                     \
        }                                                                       \
      }                                                                         \
    }                                                                           \
    PIN_SWDIO_OUT(1U);                                                          \
    return ((uint8_t)ack);                                                      \
  }                                                                             \
                                                                                \
  if ((ack == DAP_TRANSFER_WAIT) || (ack == DAP_TRANSFER_FAULT)) {              \
    /* WAIT or FAULT response */                                                \
    if (DAP_Data.swd_conf.data_phase && ((request & DAP_TRANSFER_RnW) != 0U)) { \
      for (n = 32U+1U; n; n--) {                                                \
        SW_CLOCK_CYCLE();               /* Dummy Read RDATA[0:31] + Parity */   \
      }                                                                         \
    }                                                                           \
    /* Turnaround */                                                            \
    for (n = DAP_Data.swd_conf.turnaround; n; n--) {                            \
      SW_CLOCK_CYCLE();                                                         \
    }                                                                           \
    PIN_SWDIO_OUT_ENABLE();                                                     \
    if (DAP_Data.swd_conf.data_phase && ((request & DAP_TRANSFER_RnW) == 0U)) { \
      PIN_SWDIO_OUT(0U);                                                        \
      for (n = 32U+1U; n; n--) {                                                \
        SW_CLOCK_CYCLE();               /* Dummy Write WDATA[0:31] + Parity */  \
      }                                                                         \
    }                                                                           \
    PIN_SWDIO_OUT(1U);                                                          \
    return ((uint8_t)ack);                                                      \
  }                                                                             \
                                                                                \
  /* Protocol error */                                                          \
  for (n = DAP_Data.swd_conf.turnaround + 32U + 1U; n; n--) {                   \
    SW_CLOCK_CYCLE();                   /* Back off data phase */               \
  }                                                                             \
  PIN_SWDIO_OUT_ENABLE();                                                       \
  PIN_SWDIO_OUT(1U);                                                            \
  return ((uint8_t)ack);                                                        \
}


SWD_TransferFunction(Slow)

static uint8_t HBPROBE_SWD_HOT_ATTR SWD_TransferFastNoDelay(uint32_t request, uint32_t *data) {
  uint32_t ack;
  uint32_t bit;
  uint32_t val;
  uint32_t parity;
  uint32_t n;
  uint32_t swdio_level = 1U;
  uint32_t out_base = hbprobe_dedicated_read_out() & ~DEDIC_OUT_BASE_MASK;
  const bool trace_active = false;
  const bool marker_active = hbprobe_swd_marker_profile_active();
  bool bench_active = s_swd_bench_phase_active != 0U;
  uint32_t bench_phase_start = bench_active ? hbprobe_swd_trace_tick() : 0U;

  hbprobe_swd_marker_transfer_begin(marker_active);

  /* Packet Request */
  parity = 0U;
  DEDIC_WRITE_BIT_NODELAY(1U, swdio_level, out_base);          /* Start Bit */
  bit = (request >> 0) & 1U;
  DEDIC_WRITE_BIT_NODELAY(bit, swdio_level, out_base);         /* APnDP Bit */
  parity += bit;
  bit = (request >> 1) & 1U;
  DEDIC_WRITE_BIT_NODELAY(bit, swdio_level, out_base);         /* RnW Bit */
  parity += bit;
  bit = (request >> 2) & 1U;
  DEDIC_WRITE_BIT_NODELAY(bit, swdio_level, out_base);         /* A2 Bit */
  parity += bit;
  bit = (request >> 3) & 1U;
  DEDIC_WRITE_BIT_NODELAY(bit, swdio_level, out_base);         /* A3 Bit */
  parity += bit;
  DEDIC_WRITE_BIT_NODELAY(parity, swdio_level, out_base);      /* Parity Bit */
  DEDIC_WRITE_BIT_NODELAY(0U, swdio_level, out_base);          /* Stop Bit */
  DEDIC_WRITE_BIT_NODELAY(1U, swdio_level, out_base);          /* Park Bit */
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_REQUEST_END, (uint16_t)(parity & 1U));
  }
  if (bench_active) {
    s_swd_bench_request_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    bench_phase_start = hbprobe_swd_trace_tick();
  }

  /* Turnaround */
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_TURNAROUND_START, (uint16_t)DAP_Data.swd_conf.turnaround);
  }
  hbprobe_swd_marker_phase_ack(marker_active);
  DEDIC_SWDIO_OUT_DISABLE();
  for (n = DAP_Data.swd_conf.turnaround; n; n--) {
    DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
  }

  /* Acknowledge response */
  DEDIC_READ_BIT_NODELAY(bit, out_base, swdio_level);
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_SAMPLE, (uint16_t)((0U << 8) | (bit & 1U)));
  }
  ack  = bit << 0;
  DEDIC_READ_BIT_NODELAY(bit, out_base, swdio_level);
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_SAMPLE, (uint16_t)((1U << 8) | (bit & 1U)));
  }
  ack |= bit << 1;
  DEDIC_READ_BIT_NODELAY(bit, out_base, swdio_level);
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_SAMPLE, (uint16_t)((2U << 8) | (bit & 1U)));
  }
  ack |= bit << 2;
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_VALUE, (uint16_t)ack);
  }
  if (bench_active) {
    s_swd_bench_ack_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    bench_phase_start = hbprobe_swd_trace_tick();
  }
  hbprobe_swd_marker_phase_data(marker_active);

  if (ack == DAP_TRANSFER_OK) {
    if (request & DAP_TRANSFER_RnW) {
      if (trace_active) {
        hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_DATA_START, 0U);
      }
      val = hbprobe_swd_read_lsb32_nodelay(DEDIC_OUT_STATE(out_base, swdio_level),
                                           DEDIC_OUT_STATE(out_base, swdio_level) |
                                             HBPROBE_DEDIC_SWCLK_MASK);
      if (trace_active) {
        hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_DATA_END, (uint16_t)(val & 0xFFFFU));
      }
      DEDIC_READ_BIT_NODELAY(bit, out_base, swdio_level);
      parity = hbprobe_swd_parity_inline(val);
      if (trace_active) {
        hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_PARITY_CHECK,
                              (uint16_t)((parity << 8) | (bit & 1U)));
      }
      if ((parity ^ bit) & 1U) {
        ack = DAP_TRANSFER_ERROR;
      }
      if (data) {
        *data = val;
      }
      for (n = DAP_Data.swd_conf.turnaround; n; n--) {
        DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
      }
      DEDIC_SWDIO_OUT_ENABLE();
    } else {
      for (n = DAP_Data.swd_conf.turnaround; n; n--) {
        DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
      }
      DEDIC_SWDIO_OUT_ENABLE();
      val = *data;
      parity = hbprobe_swd_parity_inline(val);
      swdio_level = hbprobe_swd_write_lsb_bits_nodelay(val, 32U, out_base);
      DEDIC_WRITE_BIT_NODELAY(parity, swdio_level, out_base);
    }

    if (bench_active) {
      s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    }
    hbprobe_swd_marker_phase_post(marker_active);

    if (request & DAP_TRANSFER_TIMESTAMP) {
      DAP_Data.timestamp = TIMESTAMP_GET();
    }

    n = DAP_Data.transfer.idle_cycles;
    if (n) {
      swdio_level = 0U;
      for (; n; n--) {
        DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
      }
    }
    swdio_level = 1U;
    hbprobe_dedicated_write_all(DEDIC_OUT_STATE(out_base, swdio_level) | HBPROBE_DEDIC_SWCLK_MASK);
    if (trace_active) {
      hbprobe_swd_trace_finish((uint8_t)ack);
    }
    hbprobe_swd_marker_transfer_end(marker_active);
    return (uint8_t)ack;
  }

  if ((ack == DAP_TRANSFER_WAIT) || (ack == DAP_TRANSFER_FAULT)) {
    if (DAP_Data.swd_conf.data_phase && ((request & DAP_TRANSFER_RnW) != 0U)) {
      for (n = 32U + 1U; n; n--) {
        DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
      }
    }
    for (n = DAP_Data.swd_conf.turnaround; n; n--) {
      DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
    }
    DEDIC_SWDIO_OUT_ENABLE();
    if (DAP_Data.swd_conf.data_phase && ((request & DAP_TRANSFER_RnW) == 0U)) {
      swdio_level = 0U;
      for (n = 32U + 1U; n; n--) {
        DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
      }
    }
    swdio_level = 1U;
    hbprobe_dedicated_write_all(DEDIC_OUT_STATE(out_base, swdio_level) | HBPROBE_DEDIC_SWCLK_MASK);
    if (bench_active) {
      s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    }
    hbprobe_swd_marker_phase_post(marker_active);
    if (trace_active) {
      hbprobe_swd_trace_finish((uint8_t)ack);
    }
    hbprobe_swd_marker_transfer_end(marker_active);
    return (uint8_t)ack;
  }

  for (n = DAP_Data.swd_conf.turnaround + 32U + 1U; n; n--) {
    DEDIC_CLOCK_CYCLE_NODELAY(out_base, swdio_level);
  }
  DEDIC_SWDIO_OUT_ENABLE();
  hbprobe_swd_marker_phase_post(marker_active);
  swdio_level = 1U;
  hbprobe_dedicated_write_all(DEDIC_OUT_STATE(out_base, swdio_level) | HBPROBE_DEDIC_SWCLK_MASK);
  if (bench_active) {
    s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
  }
  if (trace_active) {
    hbprobe_swd_trace_finish((uint8_t)ack);
  }
  hbprobe_swd_marker_transfer_end(marker_active);
  return (uint8_t)ack;
}

#if HBPROBE_ENABLE_DEPRECATED_SPI_ASSIST_TRANSFER
static uint8_t HBPROBE_SWD_HOT_ATTR __attribute__((noinline)) SWD_TransferDedicSpiData32(uint32_t request, uint32_t *data) {
  uint32_t ack;
  uint32_t bit;
  uint32_t val;
  uint32_t parity;
  uint32_t n;
  uint32_t swdio_level = 1U;
  uint64_t spi_bits_value = 0U;
  hbprobe_swd_io_mode_t mode = hbprobe_swd_io_mode_get();
  uint32_t spi_bit_count = 32U;
  bool bench_active = s_swd_bench_phase_active != 0U;
  uint32_t bench_phase_start = bench_active ? hbprobe_swd_trace_tick() : 0U;

  if ((request & DAP_TRANSFER_RnW) == 0U) {
    return SWD_TransferFastNoDelay(request, data);
  }
  if (mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA33) {
    spi_bit_count = 33U;
  } else if (mode == HBPROBE_SWD_IO_DEDICATED_SPI_DATA34) {
    spi_bit_count = 34U;
  }
  if (!hbprobe_swd_spi_prepare_data_in_bits(spi_bit_count)) {
    return SWD_TransferFastNoDelay(request, data);
  }

  HBPROBE_SWD_STAGE_SET();
  DEDIC_SWDIO_FAST_SET();
  if (bench_active) {
    bench_phase_start = hbprobe_swd_trace_tick();
  }

  parity = 0U;
  DEDIC_WRITE_BIT_FAST_TRACK(1U, swdio_level);                /* Start Bit */
  bit = (request >> 0) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);               /* APnDP Bit */
  parity += bit;
  bit = (request >> 1) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);               /* RnW Bit */
  parity += bit;
  bit = (request >> 2) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);               /* A2 Bit */
  parity += bit;
  bit = (request >> 3) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);               /* A3 Bit */
  parity += bit;
  DEDIC_WRITE_BIT_FAST_TRACK(parity, swdio_level);            /* Parity Bit */
  DEDIC_WRITE_BIT_FAST_TRACK(0U, swdio_level);                /* Stop Bit */
  DEDIC_WRITE_BIT_FAST_TRACK(1U, swdio_level);                /* Park Bit */
  if (bench_active) {
    s_swd_bench_request_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    bench_phase_start = hbprobe_swd_trace_tick();
  }

  /* Turnaround + ACK remain on dedicated GPIO. */
  HBPROBE_SWD_MARKER_SET();
  DEDIC_SWDIO_OUT_DISABLE();
  for (n = DAP_Data.swd_conf.turnaround; n; n--) {
    DEDIC_CLOCK_CYCLE_FAST();
  }

  DEDIC_READ_BIT_FAST(bit);
  ack  = bit << 0;
  DEDIC_READ_BIT_FAST(bit);
  ack |= bit << 1;
  DEDIC_READ_BIT_FAST(bit);
  ack |= bit << 2;
  HBPROBE_SWD_MARKER_CLR();
  if (bench_active) {
    s_swd_bench_ack_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    bench_phase_start = hbprobe_swd_trace_tick();
  }

  if (ack == DAP_TRANSFER_OK) {
    HBPROBE_SWD_MARKER_SET();
    if (!hbprobe_swd_spi_bits_in_dedicated(spi_bit_count, &spi_bits_value)) {
      HBPROBE_SWD_MARKER_CLR();
      ack = DAP_TRANSFER_ERROR;
      val = 0U;
    } else {
      HBPROBE_SWD_MARKER_CLR();
      val = (uint32_t)spi_bits_value;
    }
    if (spi_bit_count >= 33U) {
      bit = (uint32_t)((spi_bits_value >> 32) & 1U);
    } else {
      DEDIC_READ_BIT_FAST(bit);
    }
    parity = hbprobe_swd_parity_inline(val);
    if ((parity ^ bit) & 1U) {
      ack = DAP_TRANSFER_ERROR;
    }
    if (data) {
      *data = val;
    }
    n = DAP_Data.swd_conf.turnaround;
    if (spi_bit_count >= 34U && n != 0U) {
      n--;
    }
    for (; n; n--) {
      DEDIC_CLOCK_CYCLE_FAST();
    }
    DEDIC_SWDIO_OUT_ENABLE();

    if (bench_active) {
      s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    }

    if (request & DAP_TRANSFER_TIMESTAMP) {
      DAP_Data.timestamp = TIMESTAMP_GET();
    }

    n = DAP_Data.transfer.idle_cycles;
    if (n) {
      swdio_level = 0U;
      for (; n; n--) {
        DEDIC_CLOCK_CYCLE_FAST();
      }
    }
    swdio_level = 1U;
    DEDIC_SWDIO_FAST_SET();
    DEDIC_SWCLK_FAST_SET();
    HBPROBE_SWD_STAGE_CLR();
    return (uint8_t)ack;
  }

  if ((ack == DAP_TRANSFER_WAIT) || (ack == DAP_TRANSFER_FAULT)) {
    if (DAP_Data.swd_conf.data_phase) {
      for (n = 32U + 1U; n; n--) {
        DEDIC_CLOCK_CYCLE_FAST();
      }
    }
    for (n = DAP_Data.swd_conf.turnaround; n; n--) {
      DEDIC_CLOCK_CYCLE_FAST();
    }
    DEDIC_SWDIO_OUT_ENABLE();
    swdio_level = 1U;
    DEDIC_SWDIO_FAST_SET();
    DEDIC_SWCLK_FAST_SET();
    if (bench_active) {
      s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    }
    HBPROBE_SWD_STAGE_CLR();
    return (uint8_t)ack;
  }

  for (n = DAP_Data.swd_conf.turnaround + 32U + 1U; n; n--) {
    DEDIC_CLOCK_CYCLE_FAST();
  }
  DEDIC_SWDIO_OUT_ENABLE();
  swdio_level = 1U;
  DEDIC_SWDIO_FAST_SET();
  DEDIC_SWCLK_FAST_SET();
  if (bench_active) {
    s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
  }
  HBPROBE_SWD_STAGE_CLR();
  return (uint8_t)ack;
}
#endif

static uint8_t HBPROBE_SWD_HOT_ATTR SWD_TransferFastDelay(uint32_t request, uint32_t *data) {
  uint32_t ack;
  uint32_t bit;
  uint32_t val;
  uint32_t parity;
  uint32_t n;
  uint32_t swdio_level = 1U;
  bool trace_active = hbprobe_swd_trace_begin_if_armed(request);
  const bool marker_active = hbprobe_swd_marker_profile_active();
  bool bench_active = s_swd_bench_phase_active != 0U;
  uint32_t bench_phase_start = bench_active ? hbprobe_swd_trace_tick() : 0U;

  hbprobe_swd_marker_transfer_begin(marker_active);

  /* Packet Request */
  DEDIC_SWDIO_FAST_SET();
  parity = 0U;
  DEDIC_WRITE_BIT_FAST_TRACK(1U, swdio_level);          /* Start Bit */
  bit = (request >> 0) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);         /* APnDP Bit */
  parity += bit;
  bit = (request >> 1) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);         /* RnW Bit */
  parity += bit;
  bit = (request >> 2) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);         /* A2 Bit */
  parity += bit;
  bit = (request >> 3) & 1U;
  DEDIC_WRITE_BIT_FAST_TRACK(bit, swdio_level);         /* A3 Bit */
  parity += bit;
  DEDIC_WRITE_BIT_FAST_TRACK(parity, swdio_level);      /* Parity Bit */
  DEDIC_WRITE_BIT_FAST_TRACK(0U, swdio_level);          /* Stop Bit */
  DEDIC_WRITE_BIT_FAST_TRACK(1U, swdio_level);          /* Park Bit */
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_REQUEST_END, (uint16_t)(parity & 1U));
  }
  if (bench_active) {
    s_swd_bench_request_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    bench_phase_start = hbprobe_swd_trace_tick();
  }

  /* Turnaround */
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_TURNAROUND_START, (uint16_t)DAP_Data.swd_conf.turnaround);
  }
  hbprobe_swd_marker_phase_ack(marker_active);
  DEDIC_SWDIO_OUT_DISABLE();
  for (n = DAP_Data.swd_conf.turnaround; n; n--) {
    DEDIC_CLOCK_CYCLE_FAST();
  }

  /* Acknowledge response */
  DEDIC_READ_BIT_FAST(bit);
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_SAMPLE, (uint16_t)((0U << 8) | (bit & 1U)));
  }
  ack  = bit << 0;
  DEDIC_READ_BIT_FAST(bit);
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_SAMPLE, (uint16_t)((1U << 8) | (bit & 1U)));
  }
  ack |= bit << 1;
  DEDIC_READ_BIT_FAST(bit);
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_SAMPLE, (uint16_t)((2U << 8) | (bit & 1U)));
  }
  ack |= bit << 2;
  if (trace_active) {
    hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_ACK_VALUE, (uint16_t)ack);
  }
  if (bench_active) {
    s_swd_bench_ack_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    bench_phase_start = hbprobe_swd_trace_tick();
  }
  hbprobe_swd_marker_phase_data(marker_active);

  if (ack == DAP_TRANSFER_OK) {
    if (request & DAP_TRANSFER_RnW) {
      val = 0U;
      parity = 0U;
      if (trace_active) {
        hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_DATA_START, 0U);
      }
      DEDIC_READ_DATA_FAST_STEP(0U);
      DEDIC_READ_DATA_FAST_STEP(1U);
      DEDIC_READ_DATA_FAST_STEP(2U);
      DEDIC_READ_DATA_FAST_STEP(3U);
      DEDIC_READ_DATA_FAST_STEP(4U);
      DEDIC_READ_DATA_FAST_STEP(5U);
      DEDIC_READ_DATA_FAST_STEP(6U);
      DEDIC_READ_DATA_FAST_STEP(7U);
      DEDIC_READ_DATA_FAST_STEP(8U);
      DEDIC_READ_DATA_FAST_STEP(9U);
      DEDIC_READ_DATA_FAST_STEP(10U);
      DEDIC_READ_DATA_FAST_STEP(11U);
      DEDIC_READ_DATA_FAST_STEP(12U);
      DEDIC_READ_DATA_FAST_STEP(13U);
      DEDIC_READ_DATA_FAST_STEP(14U);
      DEDIC_READ_DATA_FAST_STEP(15U);
      DEDIC_READ_DATA_FAST_STEP(16U);
      DEDIC_READ_DATA_FAST_STEP(17U);
      DEDIC_READ_DATA_FAST_STEP(18U);
      DEDIC_READ_DATA_FAST_STEP(19U);
      DEDIC_READ_DATA_FAST_STEP(20U);
      DEDIC_READ_DATA_FAST_STEP(21U);
      DEDIC_READ_DATA_FAST_STEP(22U);
      DEDIC_READ_DATA_FAST_STEP(23U);
      DEDIC_READ_DATA_FAST_STEP(24U);
      DEDIC_READ_DATA_FAST_STEP(25U);
      DEDIC_READ_DATA_FAST_STEP(26U);
      DEDIC_READ_DATA_FAST_STEP(27U);
      DEDIC_READ_DATA_FAST_STEP(28U);
      DEDIC_READ_DATA_FAST_STEP(29U);
      DEDIC_READ_DATA_FAST_STEP(30U);
      DEDIC_READ_DATA_FAST_STEP(31U);
      if (trace_active) {
        hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_DATA_END, (uint16_t)(val & 0xFFFFU));
      }
      DEDIC_READ_BIT_FAST(bit);
      if (trace_active) {
        hbprobe_swd_trace_put(HBPROBE_SWD_TRACE_PARITY_CHECK,
                              (uint16_t)(((parity & 1U) << 8) | (bit & 1U)));
      }
      if ((parity ^ bit) & 1U) {
        ack = DAP_TRANSFER_ERROR;
      }
      if (data) {
        *data = val;
      }
      for (n = DAP_Data.swd_conf.turnaround; n; n--) {
        DEDIC_CLOCK_CYCLE_FAST();
      }
      DEDIC_SWDIO_OUT_ENABLE();
    } else {
      for (n = DAP_Data.swd_conf.turnaround; n; n--) {
        DEDIC_CLOCK_CYCLE_FAST();
      }
      DEDIC_SWDIO_OUT_ENABLE();
      val = *data;
      parity = 0U;
      DEDIC_WRITE_DATA_FAST_STEP(0U);
      DEDIC_WRITE_DATA_FAST_STEP(1U);
      DEDIC_WRITE_DATA_FAST_STEP(2U);
      DEDIC_WRITE_DATA_FAST_STEP(3U);
      DEDIC_WRITE_DATA_FAST_STEP(4U);
      DEDIC_WRITE_DATA_FAST_STEP(5U);
      DEDIC_WRITE_DATA_FAST_STEP(6U);
      DEDIC_WRITE_DATA_FAST_STEP(7U);
      DEDIC_WRITE_DATA_FAST_STEP(8U);
      DEDIC_WRITE_DATA_FAST_STEP(9U);
      DEDIC_WRITE_DATA_FAST_STEP(10U);
      DEDIC_WRITE_DATA_FAST_STEP(11U);
      DEDIC_WRITE_DATA_FAST_STEP(12U);
      DEDIC_WRITE_DATA_FAST_STEP(13U);
      DEDIC_WRITE_DATA_FAST_STEP(14U);
      DEDIC_WRITE_DATA_FAST_STEP(15U);
      DEDIC_WRITE_DATA_FAST_STEP(16U);
      DEDIC_WRITE_DATA_FAST_STEP(17U);
      DEDIC_WRITE_DATA_FAST_STEP(18U);
      DEDIC_WRITE_DATA_FAST_STEP(19U);
      DEDIC_WRITE_DATA_FAST_STEP(20U);
      DEDIC_WRITE_DATA_FAST_STEP(21U);
      DEDIC_WRITE_DATA_FAST_STEP(22U);
      DEDIC_WRITE_DATA_FAST_STEP(23U);
      DEDIC_WRITE_DATA_FAST_STEP(24U);
      DEDIC_WRITE_DATA_FAST_STEP(25U);
      DEDIC_WRITE_DATA_FAST_STEP(26U);
      DEDIC_WRITE_DATA_FAST_STEP(27U);
      DEDIC_WRITE_DATA_FAST_STEP(28U);
      DEDIC_WRITE_DATA_FAST_STEP(29U);
      DEDIC_WRITE_DATA_FAST_STEP(30U);
      DEDIC_WRITE_DATA_FAST_STEP(31U);
      DEDIC_WRITE_BIT_FAST_TRACK(parity, swdio_level);
    }

    if (bench_active) {
      s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    }
    hbprobe_swd_marker_phase_post(marker_active);

    if (request & DAP_TRANSFER_TIMESTAMP) {
      DAP_Data.timestamp = TIMESTAMP_GET();
    }

    n = DAP_Data.transfer.idle_cycles;
    if (n) {
      DEDIC_SWDIO_FAST_CLR();
      swdio_level = 0U;
      for (; n; n--) {
        DEDIC_CLOCK_CYCLE_FAST();
      }
    }
    DEDIC_SWDIO_FAST_SET();
    swdio_level = 1U;
    if (trace_active) {
      hbprobe_swd_trace_finish((uint8_t)ack);
    }
    hbprobe_swd_marker_transfer_end(marker_active);
    return (uint8_t)ack;
  }

  if ((ack == DAP_TRANSFER_WAIT) || (ack == DAP_TRANSFER_FAULT)) {
    if (DAP_Data.swd_conf.data_phase && ((request & DAP_TRANSFER_RnW) != 0U)) {
      for (n = 32U + 1U; n; n--) {
        DEDIC_CLOCK_CYCLE_FAST();
      }
    }
    for (n = DAP_Data.swd_conf.turnaround; n; n--) {
      DEDIC_CLOCK_CYCLE_FAST();
    }
    DEDIC_SWDIO_OUT_ENABLE();
    if (DAP_Data.swd_conf.data_phase && ((request & DAP_TRANSFER_RnW) == 0U)) {
      DEDIC_SWDIO_FAST_CLR();
      swdio_level = 0U;
      for (n = 32U + 1U; n; n--) {
        DEDIC_CLOCK_CYCLE_FAST();
      }
    }
    DEDIC_SWDIO_FAST_SET();
    swdio_level = 1U;
    if (bench_active) {
      s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
    }
    if (trace_active) {
      hbprobe_swd_trace_finish((uint8_t)ack);
    }
    hbprobe_swd_marker_phase_post(marker_active);
    hbprobe_swd_marker_transfer_end(marker_active);
    return (uint8_t)ack;
  }

  for (n = DAP_Data.swd_conf.turnaround + 32U + 1U; n; n--) {
    DEDIC_CLOCK_CYCLE_FAST();
  }
  DEDIC_SWDIO_OUT_ENABLE();
  DEDIC_SWDIO_FAST_SET();
  if (bench_active) {
    s_swd_bench_data_cycles = hbprobe_swd_trace_tick() - bench_phase_start;
  }
  if (trace_active) {
    hbprobe_swd_trace_finish((uint8_t)ack);
  }
  hbprobe_swd_marker_phase_post(marker_active);
  hbprobe_swd_marker_transfer_end(marker_active);
  return (uint8_t)ack;
}

static uint8_t HBPROBE_SWD_HOT_ATTR SWD_TransferFast(uint32_t request, uint32_t *data) {
  if ((DAP_Data.fast_clock == 0U) || (s_swd_trace_enabled != 0U)) {
    return SWD_TransferFastDelay(request, data);
  }
  return SWD_TransferFastNoDelay(request, data);
}

static inline void hbprobe_swd_bench_count_ack(hbprobe_swd_bench_result_t *result, uint8_t ack)
{
  switch (ack) {
    case DAP_TRANSFER_OK:
      result->ok_count++;
      break;
    case DAP_TRANSFER_WAIT:
      result->wait_count++;
      break;
    case DAP_TRANSFER_FAULT:
      result->fault_count++;
      break;
    case DAP_TRANSFER_ERROR:
      result->error_count++;
      break;
    default:
      result->protocol_count++;
      break;
  }
}

static uint32_t hbprobe_swd_trace_timer_freq(void)
{
  hbprobe_swd_trace_info_t info;
  hbprobe_swd_trace_get_info(&info);
  return info.timer_freq_hz;
}

void hbprobe_swd_bench_single_transfer(uint32_t request, uint32_t write_data,
                                       uint32_t iterations,
                                       hbprobe_swd_bench_result_t *result)
{
  if (result == NULL) {
    return;
  }

  uint32_t status = 0U;
  if (iterations == 0U) {
    iterations = 1U;
  }
  if (iterations > HBPROBE_SWD_BENCH_MAX_ITERATIONS) {
    iterations = HBPROBE_SWD_BENCH_MAX_ITERATIONS;
    status |= HBPROBE_SWD_BENCH_STATUS_CAPPED;
  }

  request &= (DAP_TRANSFER_APnDP | DAP_TRANSFER_RnW | DAP_TRANSFER_A2 | DAP_TRANSFER_A3);

  *result = (hbprobe_swd_bench_result_t) {
    .magic = HBPROBE_SWD_BENCH_MAGIC,
    .version = HBPROBE_SWD_BENCH_VERSION,
    .status = status,
    .request = request,
    .write_data = write_data,
    .iterations = iterations,
    .timer_freq_hz = hbprobe_swd_trace_timer_freq(),
    .io_mode = (uint32_t)hbprobe_swd_io_mode_get(),
    .dedicated_enabled = hbprobe_dedicated_io_enabled() ? 1U : 0U,
    .fast_clock = DAP_Data.fast_clock,
    .turnaround = DAP_Data.swd_conf.turnaround,
    .idle_cycles = DAP_Data.transfer.idle_cycles,
    .min_cycles = UINT32_MAX,
    .request_min_cycles = UINT32_MAX,
    .ack_min_cycles = UINT32_MAX,
    .data_min_cycles = UINT32_MAX,
    .overhead_min_cycles = UINT32_MAX,
  };

  if (hbprobe_swd_io_mode_get() != HBPROBE_SWD_IO_DEDICATED || !hbprobe_dedicated_io_enabled()) {
    result->status |= HBPROBE_SWD_BENCH_STATUS_NOT_DEDICATED;
    result->min_cycles = 0U;
    result->request_min_cycles = 0U;
    result->ack_min_cycles = 0U;
    result->data_min_cycles = 0U;
    result->overhead_min_cycles = 0U;
    return;
  }

  hbprobe_swd_trace_disable();

  volatile uint32_t overhead_sink = 0U;
  for (uint32_t i = 0U; i < iterations; i++) {
    uint32_t start = hbprobe_swd_trace_tick();
    overhead_sink ^= i;
    uint32_t cycles = hbprobe_swd_trace_tick() - start;
    result->overhead_total_cycles += cycles;
    if (cycles < result->overhead_min_cycles) {
      result->overhead_min_cycles = cycles;
    }
    if (cycles > result->overhead_max_cycles) {
      result->overhead_max_cycles = cycles;
    }
  }

  for (uint32_t i = 0U; i < iterations; i++) {
    uint32_t data = write_data;
    s_swd_bench_request_cycles = 0U;
    s_swd_bench_ack_cycles = 0U;
    s_swd_bench_data_cycles = 0U;
    s_swd_bench_phase_active = 1U;
    uint32_t start = hbprobe_swd_trace_tick();
    uint8_t ack = SWD_TransferFast(request, &data);
    uint32_t cycles = hbprobe_swd_trace_tick() - start;
    s_swd_bench_phase_active = 0U;
    uint32_t request_cycles = s_swd_bench_request_cycles;
    uint32_t ack_cycles = s_swd_bench_ack_cycles;
    uint32_t data_cycles = s_swd_bench_data_cycles;

    result->total_cycles += cycles;
    if (cycles < result->min_cycles) {
      result->min_cycles = cycles;
    }
    if (cycles > result->max_cycles) {
      result->max_cycles = cycles;
    }

    result->request_total_cycles += request_cycles;
    if (request_cycles < result->request_min_cycles) {
      result->request_min_cycles = request_cycles;
    }
    if (request_cycles > result->request_max_cycles) {
      result->request_max_cycles = request_cycles;
    }

    result->ack_total_cycles += ack_cycles;
    if (ack_cycles < result->ack_min_cycles) {
      result->ack_min_cycles = ack_cycles;
    }
    if (ack_cycles > result->ack_max_cycles) {
      result->ack_max_cycles = ack_cycles;
    }

    result->data_total_cycles += data_cycles;
    if (data_cycles < result->data_min_cycles) {
      result->data_min_cycles = data_cycles;
    }
    if (data_cycles > result->data_max_cycles) {
      result->data_max_cycles = data_cycles;
    }
    result->last_ack = ack;
    result->last_data = data;
    hbprobe_swd_bench_count_ack(result, ack);
  }

  (void)overhead_sink;
}

void hbprobe_swd_bench_generic_transfer(uint32_t request, uint32_t write_data,
                                        uint32_t iterations,
                                        hbprobe_swd_bench_result_t *result)
{
  if (result == NULL) {
    return;
  }

  uint32_t status = 0U;
  if (iterations == 0U) {
    iterations = 1U;
  }
  if (iterations > HBPROBE_SWD_BENCH_MAX_ITERATIONS) {
    iterations = HBPROBE_SWD_BENCH_MAX_ITERATIONS;
    status |= HBPROBE_SWD_BENCH_STATUS_CAPPED;
  }

  request &= (DAP_TRANSFER_APnDP | DAP_TRANSFER_RnW | DAP_TRANSFER_A2 | DAP_TRANSFER_A3);

  *result = (hbprobe_swd_bench_result_t) {
    .magic = HBPROBE_SWD_BENCH_MAGIC,
    .version = HBPROBE_SWD_BENCH_VERSION,
    .status = status,
    .request = request,
    .write_data = write_data,
    .iterations = iterations,
    .timer_freq_hz = hbprobe_swd_trace_timer_freq(),
    .io_mode = (uint32_t)hbprobe_swd_io_mode_get(),
    .dedicated_enabled = hbprobe_dedicated_io_enabled() ? 1U : 0U,
    .fast_clock = DAP_Data.fast_clock,
    .turnaround = DAP_Data.swd_conf.turnaround,
    .idle_cycles = DAP_Data.transfer.idle_cycles,
    .min_cycles = UINT32_MAX,
    .overhead_min_cycles = UINT32_MAX,
  };

  hbprobe_swd_trace_disable();

  volatile uint32_t overhead_sink = 0U;
  for (uint32_t i = 0U; i < iterations; i++) {
    uint32_t start = hbprobe_swd_trace_tick();
    overhead_sink ^= i;
    uint32_t cycles = hbprobe_swd_trace_tick() - start;
    result->overhead_total_cycles += cycles;
    if (cycles < result->overhead_min_cycles) {
      result->overhead_min_cycles = cycles;
    }
    if (cycles > result->overhead_max_cycles) {
      result->overhead_max_cycles = cycles;
    }
  }

  for (uint32_t i = 0U; i < iterations; i++) {
    uint32_t data = write_data;
    uint32_t start = hbprobe_swd_trace_tick();
    uint8_t ack = SWD_Transfer(request, &data);
    uint32_t cycles = hbprobe_swd_trace_tick() - start;

    result->total_cycles += cycles;
    if (cycles < result->min_cycles) {
      result->min_cycles = cycles;
    }
    if (cycles > result->max_cycles) {
      result->max_cycles = cycles;
    }
    result->last_ack = ack;
    result->last_data = data;
    hbprobe_swd_bench_count_ack(result, ack);
  }

  (void)overhead_sink;
}


// SWD Transfer I/O
//   request: A[3:2] RnW APnDP
//   data:    DATA[31:0]
//   return:  ACK[2:0]
__WEAK uint8_t HBPROBE_SWD_HOT_ATTR SWD_Transfer(uint32_t request, uint32_t *data) {
  if (hbprobe_dedicated_io_fast_enabled()) {
    return SWD_TransferFast(request, data);
  }

  return SWD_TransferSlow(request, data);
}


#endif  /* (DAP_SWD != 0) */


#if defined(__CC_ARM)
#pragma pop
#elif defined(__GNUC__) && !defined(__ARMCC_VERSION)
#pragma GCC pop_options
#endif
