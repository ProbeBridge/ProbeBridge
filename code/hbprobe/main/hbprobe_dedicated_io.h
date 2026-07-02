#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_attr.h"
#include "esp_err.h"
#include "hal/dedic_gpio_cpu_ll.h"
#include "riscv/csr.h"

#define HBPROBE_DEDIC_SWCLK_CH 0U
#define HBPROBE_DEDIC_SWDIO_CH 1U
#define HBPROBE_DEDIC_NRESET_CH 2U
#define HBPROBE_DEDIC_DIR_CH 3U
#define HBPROBE_DEDIC_JTAG_TDI_CH 2U
#define HBPROBE_DEDIC_JTAG_TDO_CH 3U

#define HBPROBE_DEDIC_SWCLK_MASK (1U << HBPROBE_DEDIC_SWCLK_CH)
#define HBPROBE_DEDIC_SWDIO_MASK (1U << HBPROBE_DEDIC_SWDIO_CH)
#define HBPROBE_DEDIC_NRESET_MASK (1U << HBPROBE_DEDIC_NRESET_CH)
#define HBPROBE_DEDIC_DIR_MASK (1U << HBPROBE_DEDIC_DIR_CH)
#define HBPROBE_DEDIC_JTAG_TDI_MASK (1U << HBPROBE_DEDIC_JTAG_TDI_CH)
#define HBPROBE_DEDIC_JTAG_TDO_MASK (1U << HBPROBE_DEDIC_JTAG_TDO_CH)

esp_err_t hbprobe_dedicated_io_init(void);
esp_err_t hbprobe_dedicated_io_init_jtag(void);
void hbprobe_dedicated_io_release(void);
bool hbprobe_dedicated_io_ready(void);
void hbprobe_dedicated_io_set_enabled(bool enabled);
bool hbprobe_dedicated_io_enabled(void);
int hbprobe_dedicated_io_core_id(void);
uint32_t hbprobe_dedicated_io_out_mask(void);
uint32_t hbprobe_dedicated_io_in_mask(void);
esp_err_t hbprobe_dedicated_io_init_error(void);

extern volatile uint32_t g_hbprobe_dedicated_io_enabled;

static inline bool IRAM_ATTR hbprobe_dedicated_io_fast_enabled(void)
{
    return g_hbprobe_dedicated_io_enabled != 0U;
}

static inline uint32_t IRAM_ATTR hbprobe_dedicated_read_in(void)
{
    uint32_t value;
    asm volatile ("csrr %0, 0x804" : "=r"(value) :: "memory");
    return value;
}

static inline uint32_t IRAM_ATTR hbprobe_dedicated_read_out(void)
{
    uint32_t value;
    asm volatile ("csrr %0, 0x805" : "=r"(value) :: "memory");
    return value;
}

static inline void IRAM_ATTR hbprobe_dedicated_write_all(uint32_t value)
{
    asm volatile ("csrw 0x805, %0" :: "rK"(value) : "memory");
}

static inline void IRAM_ATTR hbprobe_dedicated_write_mask(uint32_t mask, uint32_t value)
{
    dedic_gpio_cpu_ll_write_mask(mask, value);
}

static inline void IRAM_ATTR hbprobe_dedicated_output_enable(uint32_t mask)
{
    dedic_gpio_cpu_ll_enable_output(mask);
}

static inline void IRAM_ATTR hbprobe_dedicated_output_disable(uint32_t mask)
{
    RV_SET_CSR(CSR_GPIO_OEN_USER, mask);
}

static inline void IRAM_ATTR hbprobe_dedicated_swclk_set(void)
{
    RV_SET_CSR(CSR_GPIO_OUT_USER, HBPROBE_DEDIC_SWCLK_MASK);
}

static inline void IRAM_ATTR hbprobe_dedicated_swclk_clr(void)
{
    RV_CLEAR_CSR(CSR_GPIO_OUT_USER, HBPROBE_DEDIC_SWCLK_MASK);
}

static inline void IRAM_ATTR hbprobe_dedicated_swdio_set(void)
{
    RV_SET_CSR(CSR_GPIO_OUT_USER, HBPROBE_DEDIC_SWDIO_MASK);
}

static inline void IRAM_ATTR hbprobe_dedicated_swdio_clr(void)
{
    RV_CLEAR_CSR(CSR_GPIO_OUT_USER, HBPROBE_DEDIC_SWDIO_MASK);
}

static inline uint32_t IRAM_ATTR hbprobe_dedicated_swdio_in(void)
{
    return (hbprobe_dedicated_read_in() & HBPROBE_DEDIC_SWDIO_MASK) ? 1U : 0U;
}

static inline void IRAM_ATTR hbprobe_dedicated_jtag_tdi_set(void)
{
    RV_SET_CSR(CSR_GPIO_OUT_USER, HBPROBE_DEDIC_JTAG_TDI_MASK);
}

static inline void IRAM_ATTR hbprobe_dedicated_jtag_tdi_clr(void)
{
    RV_CLEAR_CSR(CSR_GPIO_OUT_USER, HBPROBE_DEDIC_JTAG_TDI_MASK);
}

static inline uint32_t IRAM_ATTR hbprobe_dedicated_jtag_tdi_in(void)
{
    return (hbprobe_dedicated_read_in() & HBPROBE_DEDIC_JTAG_TDI_MASK) ? 1U : 0U;
}

static inline uint32_t IRAM_ATTR hbprobe_dedicated_jtag_tdo_in(void)
{
    return (hbprobe_dedicated_read_in() & HBPROBE_DEDIC_JTAG_TDO_MASK) ? 1U : 0U;
}
