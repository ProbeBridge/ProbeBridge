#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

void hbprobe_dap_init(void);
void hbprobe_dap_lock(void);
void hbprobe_dap_unlock(void);
size_t hbprobe_dap_process_packet(const uint8_t *request, size_t request_len,
                                  uint8_t *response, size_t response_capacity);
bool hbprobe_boot_rom_request(void);
void hbprobe_swo_uart_init(void);
void hbprobe_swo_set_synthetic(bool enabled);
void hbprobe_swo_set_rx_backend(uint8_t backend);

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t enabled;
    uint32_t requested_hz;
    uint32_t actual_khz;
    int32_t init_err;
    int32_t last_err;
    uint32_t sequence_calls;
    uint32_t sequence_ok;
    uint32_t sequence_fail;
    uint32_t sequence_skip;
    uint32_t request_calls;
    uint32_t write_data_calls;
    uint32_t swj_sequence_calls;
    uint32_t swclk_out_sel;
    uint32_t swdio_out_sel;
    uint32_t read_bits_calls;
    uint32_t read_bits_ok;
    uint32_t read_bits_fail;
    uint32_t read_3_calls;
    uint32_t read_33_calls;
    uint32_t last_read_count;
    uint32_t last_read_raw_lo;
    uint32_t last_read_raw_hi;
    uint32_t last_read_value_lo;
    uint32_t last_read_value_hi;
    uint32_t read_actual_khz;
    uint32_t io_mode;
    uint32_t read_32_calls;
    uint32_t write_32_calls;
    uint32_t byte_data_fail;
    uint32_t last_read_transform;
    uint32_t dedicated_enabled;
    uint32_t dedicated_out_mask;
    uint32_t dedicated_in_mask;
    int32_t dedicated_init_err;
} hbprobe_swd_spi_status_t;

typedef enum {
    HBPROBE_SWD_IO_GPIO_ONLY = 0,
    HBPROBE_SWD_IO_SPI_SPLIT = 1,
    HBPROBE_SWD_IO_SPI_REQ = 2,
    HBPROBE_SWD_IO_SPI_RX32 = 3,
    HBPROBE_SWD_IO_SPI_BYTE = 4,
    HBPROBE_SWD_IO_DEDICATED = 5,
    HBPROBE_SWD_IO_SPI_DATA32 = 6,
    HBPROBE_SWD_IO_DEDICATED_SPI_DATA32 = 7,
    HBPROBE_SWD_IO_DEDICATED_SPI_DATA33 = 8,
    HBPROBE_SWD_IO_DEDICATED_SPI_DATA34 = 9,
} hbprobe_swd_io_mode_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t nominal_delay;
    uint32_t line_delay;
    uint32_t write_delay;
    uint32_t read_delay;
    uint32_t cycle_delay;
    uint32_t requested_hz;
    uint32_t auto_line_delay;
    uint32_t auto_write_delay;
    uint32_t auto_read_delay;
    uint32_t auto_cycle_delay;
    uint32_t effective_line_delay;
    uint32_t effective_write_delay;
    uint32_t effective_read_delay;
    uint32_t effective_cycle_delay;
    uint32_t fast_clock;
} hbprobe_swd_delay_status_t;

typedef struct __attribute__((packed)) {
    uint16_t tag;
    uint16_t arg;
    uint32_t t;
} swd_trace_t;

typedef struct __attribute__((packed)) {
    uint32_t timer_freq_hz;
    uint32_t buffer_size;
    uint32_t write_index;
    uint32_t overflow_count;
    uint32_t enabled;
    uint32_t armed_once;
    uint32_t record_size;
    uint32_t captured;
} hbprobe_swd_trace_info_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t version;
    uint32_t status;
    uint32_t request;
    uint32_t write_data;
    uint32_t iterations;
    uint32_t timer_freq_hz;
    uint32_t io_mode;
    uint32_t dedicated_enabled;
    uint32_t fast_clock;
    uint32_t turnaround;
    uint32_t idle_cycles;
    uint32_t ok_count;
    uint32_t wait_count;
    uint32_t fault_count;
    uint32_t error_count;
    uint32_t protocol_count;
    uint32_t last_ack;
    uint32_t last_data;
    uint32_t min_cycles;
    uint32_t max_cycles;
    uint64_t total_cycles;
    uint32_t request_min_cycles;
    uint32_t request_max_cycles;
    uint64_t request_total_cycles;
    uint32_t ack_min_cycles;
    uint32_t ack_max_cycles;
    uint64_t ack_total_cycles;
    uint32_t data_min_cycles;
    uint32_t data_max_cycles;
    uint64_t data_total_cycles;
    uint32_t overhead_min_cycles;
    uint32_t overhead_max_cycles;
    uint64_t overhead_total_cycles;
} hbprobe_swd_bench_result_t;

#define HBPROBE_SWD_MEM_BENCH_MAGIC 0x53444D42U
#define HBPROBE_SWD_MEM_BENCH_VERSION 1U
#define HBPROBE_SWD_MEM_BLOCK_MAX_WORDS 480U
#define HBPROBE_SWD_MEM_RAW_MAX_WORDS 998U

enum {
    HBPROBE_SWD_MEM_BENCH_MODE_WRITE = 0,
    HBPROBE_SWD_MEM_BENCH_MODE_READ_VERIFY = 1,
    HBPROBE_SWD_MEM_BENCH_MODE_WRITE_READ_VERIFY = 2,
};

enum {
    HBPROBE_SWD_MEM_BENCH_STATUS_OK = 0,
    HBPROBE_SWD_MEM_BENCH_STATUS_BAD_MODE = 1U << 0,
    HBPROBE_SWD_MEM_BENCH_STATUS_BAD_COUNT = 1U << 1,
    HBPROBE_SWD_MEM_BENCH_STATUS_POWERUP_FAIL = 1U << 2,
    HBPROBE_SWD_MEM_BENCH_STATUS_SETUP_FAIL = 1U << 3,
    HBPROBE_SWD_MEM_BENCH_STATUS_WRITE_FAIL = 1U << 4,
    HBPROBE_SWD_MEM_BENCH_STATUS_READ_FAIL = 1U << 5,
    HBPROBE_SWD_MEM_BENCH_STATUS_VERIFY_FAIL = 1U << 6,
};

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t version;
    uint32_t status;
    uint32_t mode;
    uint32_t address;
    uint32_t words;
    uint32_t pattern_seed;
    uint32_t timer_freq_hz;
    uint32_t io_mode;
    uint32_t dedicated_enabled;
    uint32_t fast_clock;
    uint32_t write_us;
    uint32_t read_us;
    uint32_t verify_errors;
    uint32_t first_mismatch_index;
    uint32_t expected;
    uint32_t actual;
    uint32_t ok_count;
    uint32_t wait_count;
    uint32_t fault_count;
    uint32_t error_count;
    uint32_t protocol_count;
    uint32_t last_ack;
    uint32_t last_data;
    uint32_t ctrl_stat;
} hbprobe_swd_mem_bench_result_t;

uint32_t hbprobe_swd_mem_block_execute(uint32_t mode, uint32_t address, uint32_t words,
                                       const uint8_t *write_payload, uint8_t *read_payload,
                                       hbprobe_swd_mem_bench_result_t *result,
                                       uint32_t max_words);
void hbprobe_swd_spi_accel_set(bool enabled, uint32_t clock_khz);
void hbprobe_swd_io_mode_set(hbprobe_swd_io_mode_t mode, uint32_t clock_khz);
void hbprobe_swd_io_clock_update(uint32_t clock_hz);
hbprobe_swd_io_mode_t hbprobe_swd_io_mode_get(void);
void hbprobe_swd_gpio_restore(uint32_t swdio_level);
void hbprobe_swd_spi_get_status(hbprobe_swd_spi_status_t *status);
void hbprobe_swd_delay_auto_set(uint32_t clock_hz, uint32_t nominal_delay);
void hbprobe_swd_delay_override_set(uint32_t selector, uint32_t delay);
void hbprobe_swd_delay_override_get(hbprobe_swd_delay_status_t *status);
bool hbprobe_swd_spi_sequence_out(uint32_t count, const uint8_t *data);
bool hbprobe_swd_spi_request_out(uint32_t request);
bool hbprobe_swd_spi_write_data_out(uint32_t data);
bool hbprobe_swd_spi_bits_in(uint32_t count, uint64_t *bits);
bool hbprobe_swd_spi_prepare_data32_in(void);
bool hbprobe_swd_spi_prepare_data_in_bits(uint32_t bit_count);
bool hbprobe_swd_spi_data32_in(uint32_t *data);
bool hbprobe_swd_spi_data32_in_parity(uint32_t *data, uint32_t *parity_bit);
bool hbprobe_swd_spi_data32_out(uint32_t data);
bool hbprobe_swd_spi_bits_in_dedicated(uint32_t bit_count, uint64_t *bits);
bool hbprobe_swd_spi_transfer_fast(uint32_t request, uint32_t *data, uint8_t *ack_out);
void hbprobe_swd_marker_profile_set(bool enabled);
void hbprobe_swd_trace_enable_idcode_once(void);
void hbprobe_swd_trace_disable(void);
void hbprobe_swd_trace_clear(void);
void hbprobe_swd_trace_get_info(hbprobe_swd_trace_info_t *info);
uint32_t hbprobe_swd_trace_read(uint32_t offset, uint8_t *data, uint32_t length);
void hbprobe_swd_bench_single_transfer(uint32_t request, uint32_t write_data,
                                       uint32_t iterations,
                                       hbprobe_swd_bench_result_t *result);
void hbprobe_swd_bench_generic_transfer(uint32_t request, uint32_t write_data,
                                        uint32_t iterations,
                                        hbprobe_swd_bench_result_t *result);
