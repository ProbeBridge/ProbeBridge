#include "hbprobe_jtag_io.h"

#include "DAP_config.h"
#include "DAP.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static portMUX_TYPE s_jtag_io_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_jtag_io_clock_delay;

#define HBPROBE_JTAG_IO_CRITICAL_CHUNK_BITS 1024U

void hbprobe_jtag_io_set_clock_hz(uint32_t clock_hz)
{
    uint32_t delay = 0;

    if (clock_hz != 0U) {
        const uint64_t half_cycles =
            (((uint64_t)CPU_CLOCK) + ((uint64_t)clock_hz * 2U) - 1U) /
            ((uint64_t)clock_hz * 2U);
        if (half_cycles > HBPROBE_SWCLK_HALF_OVERHEAD_CYCLES) {
            delay = (uint32_t)(half_cycles - HBPROBE_SWCLK_HALF_OVERHEAD_CYCLES);
        }
    }

    DAP_Data.nominal_clock = clock_hz;
    DAP_Data.fast_clock = 0U;
    DAP_Data.clock_delay = delay;
    s_jtag_io_clock_delay = delay;
}

static inline void IRAM_ATTR hbprobe_jtag_delay(void)
{
    PIN_DELAY_SLOW(s_jtag_io_clock_delay);
}

static inline void IRAM_ATTR hbprobe_jtag_cycle_tck(void)
{
    PIN_SWCLK_TCK_CLR();
    hbprobe_jtag_delay();
    PIN_SWCLK_TCK_SET();
    hbprobe_jtag_delay();
}

static inline uint32_t IRAM_ATTR hbprobe_jtag_tdi_bit(const uint8_t *tdi, uint32_t bit_index)
{
    if (tdi == NULL) {
        return 0U;
    }
    return (tdi[bit_index >> 3] >> (bit_index & 7U)) & 1U;
}

static inline void IRAM_ATTR hbprobe_jtag_tdo_bit(uint8_t *tdo, uint32_t bit_index, uint32_t bit)
{
    if (tdo == NULL) {
        return;
    }

    const uint8_t mask = (uint8_t)(1U << (bit_index & 7U));
    if (bit != 0U) {
        tdo[bit_index >> 3] |= mask;
    } else {
        tdo[bit_index >> 3] &= (uint8_t)~mask;
    }
}

static inline void IRAM_ATTR hbprobe_jtag_shift_bit(uint32_t tdi, uint32_t tms, uint8_t *tdo,
                                                    uint32_t bit_index)
{
    PIN_TDI_OUT(tdi);
    if (tms != 0U) {
        PIN_SWDIO_TMS_SET();
    } else {
        PIN_SWDIO_TMS_CLR();
    }

    PIN_SWCLK_TCK_CLR();
    hbprobe_jtag_delay();
    PIN_SWCLK_TCK_SET();
    hbprobe_jtag_tdo_bit(tdo, bit_index, PIN_TDO_IN());
    hbprobe_jtag_delay();
}

void IRAM_ATTR hbprobe_jtag_io_tap_reset(void)
{
    taskENTER_CRITICAL(&s_jtag_io_mux);
    PIN_TDI_OUT(1U);
    PIN_SWDIO_TMS_SET();
    for (uint32_t i = 0; i < 6U; i++) {
        hbprobe_jtag_cycle_tck();
    }
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();
    taskEXIT_CRITICAL(&s_jtag_io_mux);
}

void IRAM_ATTR hbprobe_jtag_io_run_idle(uint32_t cycles)
{
    taskENTER_CRITICAL(&s_jtag_io_mux);
    PIN_SWDIO_TMS_CLR();
    PIN_TDI_OUT(1U);
    while (cycles-- != 0U) {
        hbprobe_jtag_cycle_tck();
    }
    taskEXIT_CRITICAL(&s_jtag_io_mux);
}

void IRAM_ATTR hbprobe_jtag_io_shift_ir(uint32_t ir, uint32_t bit_count)
{
    if (bit_count == 0U || bit_count > 32U) {
        return;
    }

    taskENTER_CRITICAL(&s_jtag_io_mux);
    PIN_SWDIO_TMS_SET();
    hbprobe_jtag_cycle_tck();  /* Select-DR-Scan */
    hbprobe_jtag_cycle_tck();  /* Select-IR-Scan */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Capture-IR */
    hbprobe_jtag_cycle_tck();  /* Shift-IR */

    for (uint32_t bit = 0; bit < bit_count; bit++) {
        const uint32_t is_last = (bit + 1U == bit_count) ? 1U : 0U;
        hbprobe_jtag_shift_bit((ir >> bit) & 1U, is_last, NULL, bit);
    }

    hbprobe_jtag_cycle_tck();  /* Update-IR */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Idle */
    PIN_TDI_OUT(1U);
    taskEXIT_CRITICAL(&s_jtag_io_mux);
}

void IRAM_ATTR hbprobe_jtag_io_shift_dr(const uint8_t *tdi, uint8_t *tdo, uint32_t bit_count)
{
    if (bit_count == 0U) {
        return;
    }

    taskENTER_CRITICAL(&s_jtag_io_mux);
    PIN_SWDIO_TMS_SET();
    hbprobe_jtag_cycle_tck();  /* Select-DR-Scan */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Capture-DR */
    hbprobe_jtag_cycle_tck();  /* Shift-DR */

    for (uint32_t bit = 0; bit < bit_count; bit++) {
        const uint32_t is_last = (bit + 1U == bit_count) ? 1U : 0U;
        hbprobe_jtag_shift_bit(hbprobe_jtag_tdi_bit(tdi, bit), is_last, tdo, bit);
        if (!is_last && ((bit + 1U) % HBPROBE_JTAG_IO_CRITICAL_CHUNK_BITS) == 0U) {
            taskEXIT_CRITICAL(&s_jtag_io_mux);
            taskENTER_CRITICAL(&s_jtag_io_mux);
        }
    }

    hbprobe_jtag_cycle_tck();  /* Update-DR */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Idle */
    PIN_TDI_OUT(1U);
    taskEXIT_CRITICAL(&s_jtag_io_mux);
}

static inline uint32_t IRAM_ATTR hbprobe_jtag_shift_dr_u32_locked(uint32_t tdi)
{
    uint32_t tdo = 0U;

    PIN_SWDIO_TMS_SET();
    hbprobe_jtag_cycle_tck();  /* Select-DR-Scan */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Capture-DR */
    hbprobe_jtag_cycle_tck();  /* Shift-DR */

    for (uint32_t bit = 0; bit < 32U; bit++) {
        PIN_TDI_OUT((tdi >> bit) & 1U);
        if (bit == 31U) {
            PIN_SWDIO_TMS_SET();
        } else {
            PIN_SWDIO_TMS_CLR();
        }

        PIN_SWCLK_TCK_CLR();
        hbprobe_jtag_delay();
        PIN_SWCLK_TCK_SET();
        if (PIN_TDO_IN() != 0U) {
            tdo |= 1UL << bit;
        }
        hbprobe_jtag_delay();
    }

    hbprobe_jtag_cycle_tck();  /* Update-DR */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Idle */
    PIN_TDI_OUT(1U);
    return tdo;
}

static inline uint32_t IRAM_ATTR hbprobe_jtag_shift_dr_zero52_low32_locked(void)
{
    uint32_t tdo = 0U;

    PIN_SWDIO_TMS_SET();
    hbprobe_jtag_cycle_tck();  /* Select-DR-Scan */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Capture-DR */
    hbprobe_jtag_cycle_tck();  /* Shift-DR */

    PIN_TDI_OUT(0U);
    for (uint32_t bit = 0; bit < 52U; bit++) {
        if (bit == 51U) {
            PIN_SWDIO_TMS_SET();
        } else {
            PIN_SWDIO_TMS_CLR();
        }

        PIN_SWCLK_TCK_CLR();
        hbprobe_jtag_delay();
        PIN_SWCLK_TCK_SET();
        if (bit < 32U && PIN_TDO_IN() != 0U) {
            tdo |= 1UL << bit;
        }
        hbprobe_jtag_delay();
    }

    hbprobe_jtag_cycle_tck();  /* Update-DR */
    PIN_SWDIO_TMS_CLR();
    hbprobe_jtag_cycle_tck();  /* Idle */
    PIN_TDI_OUT(1U);
    return tdo;
}

uint32_t IRAM_ATTR hbprobe_jtag_io_shift_dr_u32(uint32_t tdi)
{
    return hbprobe_jtag_shift_dr_u32_locked(tdi);
}

void IRAM_ATTR hbprobe_jtag_io_shift_dr_u32_series(const uint32_t *tdi, uint32_t *tdo,
                                                   uint32_t count)
{
    if (count == 0U) {
        return;
    }

    for (uint32_t i = 0; i < count; i++) {
        const uint32_t out = hbprobe_jtag_shift_dr_u32_locked(tdi != NULL ? tdi[i] : 0U);
        if (tdo != NULL) {
            tdo[i] = out;
        }
    }
}

void IRAM_ATTR hbprobe_jtag_io_shift_dr_zero52_low32_series(uint32_t *tdo, uint32_t count)
{
    if (count == 0U) {
        return;
    }

    for (uint32_t i = 0; i < count; i++) {
        const uint32_t out = hbprobe_jtag_shift_dr_zero52_low32_locked();
        if (tdo != NULL) {
            tdo[i] = out;
        }
    }
}

uint64_t IRAM_ATTR hbprobe_jtag_io_shift_dr_zero_u64(uint32_t bit_count)
{
    if (bit_count == 0U || bit_count > 64U) {
        return 0U;
    }

    uint8_t tdo[8] = {0};
    hbprobe_jtag_io_shift_dr(NULL, tdo, bit_count);

    uint64_t value = 0U;
    for (uint32_t i = 0; i < sizeof(tdo); i++) {
        value |= ((uint64_t)tdo[i]) << (i * 8U);
    }
    return value;
}
