#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Low-level JTAG bit-bang primitives for product-side FPGA programming.
 *
 * The caller must first select/setup the JTAG port, normally through
 * hbprobe_dap_jtag_connect_setup(). For multi-command transactions, the caller
 * must also hold hbprobe_dap_lock() so USB CMSIS-DAP requests cannot interleave
 * between IR/DR shifts.
 *
 * Bit order is JTAG LSB-first. Buffer bit 0 is byte[0] bit 0.
 * tdi and tdo buffers must not overlap.
 */
void hbprobe_jtag_io_tap_reset(void);
void hbprobe_jtag_io_run_idle(uint32_t cycles);
void hbprobe_jtag_io_set_clock_hz(uint32_t clock_hz);
void hbprobe_jtag_io_shift_ir(uint32_t ir, uint32_t bit_count);
void hbprobe_jtag_io_shift_dr(const uint8_t *tdi, uint8_t *tdo, uint32_t bit_count);
uint64_t hbprobe_jtag_io_shift_dr_zero_u64(uint32_t bit_count);
uint32_t hbprobe_jtag_io_shift_dr_u32(uint32_t tdi);
void hbprobe_jtag_io_shift_dr_u32_series(const uint32_t *tdi, uint32_t *tdo,
                                         uint32_t count);
void hbprobe_jtag_io_shift_dr_zero52_low32_series(uint32_t *tdo, uint32_t count);

#ifdef __cplusplus
}
#endif
