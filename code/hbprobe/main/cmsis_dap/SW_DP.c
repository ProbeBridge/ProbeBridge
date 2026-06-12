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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static portMUX_TYPE s_swd_mux = portMUX_INITIALIZER_UNLOCKED;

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

typedef struct {
  uint32_t clock_hz;
  uint32_t delay[HBPROBE_SWD_DELAY_KIND_COUNT];
} hbprobe_swd_delay_point_t;

static const hbprobe_swd_delay_point_t s_swd_gpio_delay_points[] = {
  { 100000U,  { 1632U, 1634U, 1625U, 1683U } },
  { 500000U,  { 197U,  200U,  199U,  245U  } },
  { 1000000U, { 14U,   10U,   6U,    56U   } },
  { 2000000U, { 11U,   5U,    6U,    11U   } },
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

void hbprobe_swd_delay_auto_set(uint32_t clock_hz, uint32_t nominal_delay) {
  const uint32_t point_count = sizeof(s_swd_gpio_delay_points) / sizeof(s_swd_gpio_delay_points[0]);

  (void)nominal_delay;

  if (clock_hz < s_swd_gpio_delay_points[0].clock_hz) {
    for (uint32_t i = 0U; i < HBPROBE_SWD_DELAY_KIND_COUNT; i++) {
      hbprobe_swd_delay_auto[i] = HBPROBE_SWD_DELAY_NO_OVERRIDE;
    }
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
    .effective_line_delay = HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_LINE, DAP_Data.clock_delay),
    .effective_write_delay = HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_WRITE, DAP_Data.clock_delay),
    .effective_read_delay = HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_READ, DAP_Data.clock_delay),
    .effective_cycle_delay = HBPROBE_SWD_DELAY(HBPROBE_SWD_DELAY_KIND_CYCLE, DAP_Data.clock_delay),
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
__WEAK void IRAM_ATTR SWJ_Sequence (uint32_t count, const uint8_t *data) {
  uint32_t val;
  uint32_t n;

  if (hbprobe_swd_spi_sequence_out(count, data)) {
    return;
  }

  taskENTER_CRITICAL(&s_swd_mux);
  val = 0U;
  n = 0U;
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
  taskEXIT_CRITICAL(&s_swd_mux);
}
#endif


// Generate SWD Sequence
//   info:   sequence information
//   swdo:   pointer to SWDIO generated data
//   swdi:   pointer to SWDIO captured data
//   return: none
#if (DAP_SWD != 0)
__WEAK void IRAM_ATTR SWD_Sequence (uint32_t info, const uint8_t *swdo, uint8_t *swdi) {
  uint32_t val;
  uint32_t bit;
  uint32_t n, k;

  n = info & SWD_SEQUENCE_CLK;
  if (n == 0U) {
    n = 64U;
  }

  taskENTER_CRITICAL(&s_swd_mux);
  if (info & SWD_SEQUENCE_DIN) {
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
  } else {
    taskEXIT_CRITICAL(&s_swd_mux);
    if (hbprobe_swd_spi_sequence_out(n, swdo)) {
      return;
    }
    taskENTER_CRITICAL(&s_swd_mux);
    while (n) {
      val = *swdo++;
      for (k = 8U; k && n; k--, n--) {
        SW_WRITE_BIT(val);
        val >>= 1;
      }
    }
  }
  taskEXIT_CRITICAL(&s_swd_mux);
}
#endif


#if (DAP_SWD != 0)


// SWD Transfer I/O
//   request: A[3:2] RnW APnDP
//   data:    DATA[31:0]
//   return:  ACK[2:0]
#define SWD_TransferFunction(speed)     /**/                                    \
static uint8_t IRAM_ATTR SWD_Transfer##speed (uint32_t request, uint32_t *data) { \
  uint32_t ack;                                                                 \
  uint32_t bit;                                                                 \
  uint32_t val;                                                                 \
  uint32_t parity;                                                              \
  uint64_t bits_in;                                                             \
  hbprobe_swd_io_mode_t io_mode = hbprobe_swd_io_mode_get();                    \
                                                                                 \
  uint32_t n;                                                                   \
                                                                                 \
  /* Packet Request */                                                          \
  if ((io_mode == HBPROBE_SWD_IO_GPIO_ONLY) || !hbprobe_swd_spi_request_out(request)) {\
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
  PIN_SWDIO_OUT_DISABLE();                                                      \
  for (n = DAP_Data.swd_conf.turnaround; n; n--) {                              \
    SW_CLOCK_CYCLE();                                                           \
  }                                                                             \
                                                                                 \
  /* Acknowledge response */                                                    \
  if ((io_mode == HBPROBE_SWD_IO_SPI_SPLIT) && hbprobe_swd_spi_bits_in(3U, &bits_in)) {\
    ack = (uint32_t)bits_in & 0x07U;                                            \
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
      /* Read data */                                                           \
      if (((io_mode == HBPROBE_SWD_IO_SPI_RX32) || (io_mode == HBPROBE_SWD_IO_SPI_BYTE)) && hbprobe_swd_spi_data32_in(&val)) {\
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
      for (n = DAP_Data.swd_conf.turnaround; n; n--) {                          \
        SW_CLOCK_CYCLE();                                                       \
      }                                                                         \
      PIN_SWDIO_OUT_ENABLE();                                                   \
    } else {                                                                    \
      /* Turnaround */                                                          \
      for (n = DAP_Data.swd_conf.turnaround; n; n--) {                          \
        SW_CLOCK_CYCLE();                                                       \
      }                                                                         \
      PIN_SWDIO_OUT_ENABLE();                                                   \
      /* Write data */                                                          \
      val = *data;                                                              \
      if (io_mode == HBPROBE_SWD_IO_SPI_BYTE) {                                \
        if (hbprobe_swd_spi_data32_out(val)) {                                  \
          SW_WRITE_BIT(__builtin_parity(val) & 1U);                             \
        } else {                                                                \
          parity = 0U;                                                          \
          for (n = 32U; n; n--) {                                               \
            SW_WRITE_BIT(val);          /* Write WDATA[0:31] */                 \
            parity += val;                                                      \
            val >>= 1;                                                          \
          }                                                                     \
          SW_WRITE_BIT(parity);         /* Write Parity Bit */                  \
        }                                                                       \
      } else if ((io_mode == HBPROBE_SWD_IO_GPIO_ONLY) || !hbprobe_swd_spi_write_data_out(val)) {\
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
      for (; n; n--) {                                                          \
        SW_CLOCK_CYCLE();                                                       \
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


// SWD Transfer I/O
//   request: A[3:2] RnW APnDP
//   data:    DATA[31:0]
//   return:  ACK[2:0]
__WEAK uint8_t IRAM_ATTR SWD_Transfer(uint32_t request, uint32_t *data) {
  uint8_t ack;

  taskENTER_CRITICAL(&s_swd_mux);
  ack = SWD_TransferSlow(request, data);
  taskEXIT_CRITICAL(&s_swd_mux);
  return ack;
}


#endif  /* (DAP_SWD != 0) */


#if defined(__CC_ARM)
#pragma pop
#elif defined(__GNUC__) && !defined(__ARMCC_VERSION)
#pragma GCC pop_options
#endif
