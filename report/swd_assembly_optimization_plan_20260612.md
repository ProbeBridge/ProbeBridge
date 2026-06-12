# SWD assembly analysis and next optimization plan - 2026-06-12

## Scope

This report analyzes the current `code/hbprobe/build/hbprobe.elf` disassembly after commit `d26c299`.

Focus paths:

- `SWD_Transfer`
- `SWD_TransferSlow` SPI branch
- `hbprobe_swd_spi_request_out`
- `hbprobe_swd_spi_direct_tx_words`
- `hbprobe_swd_spi_prepare_data32_in`
- `hbprobe_swd_spi_data32_in_parity`
- `hbprobe_swd_spi_unpack_rx_bits`

## Key assembly findings

### 1. SPI mode still enters the huge `SWD_TransferSlow` body

Symbols:

- `SWD_TransferSlow`: `0x4ff034bc`
- `SWD_Transfer`: `0x4ff1576e`

`SWD_Transfer` calls `hbprobe_swd_io_mode_get`, enters a FreeRTOS critical section, then calls `SWD_TransferSlow` for every SPI-mode transfer.

Important observations:

- `SWD_Transfer` saves many registers and allocates a 128-byte stack frame.
- It calls `hbprobe_swd_io_mode_get` from flash text (`0x40012282`) before entering the critical section.
- `SWD_TransferSlow` calls `hbprobe_swd_io_mode_get` again.
- `SWD_TransferSlow` is extremely large because it contains all GPIO delay/NOP paths, even though SPI mode jumps around most of them.

Implication:

- The mixed SPI/GPIO path is functionally correct, but it is not a compact hot path.
- A dedicated `SWD_TransferSpiRx32Fast()` should replace the current SPI-mode route.

### 2. ACK GPIO clocks are already unrolled, but peripheral access dominates

SPI branch in `SWD_TransferSlow` has ACK sampling compiled to this shape:

```asm
sw SWCLK_CLR
lw GPIO.in
sw SWCLK_SET
sw SWCLK_CLR
lw GPIO.in
sw SWCLK_SET
sw SWCLK_CLR
lw GPIO.in
...
sw SWCLK_SET
```

This confirms there is no explicit NOP delay in the fast ACK path.

Waveform still shows ACK bit spacing around `0.75 us` to `0.90 us`, so the remaining cost is mostly GPIO peripheral write/read latency plus surrounding SPI/GPIO transition overhead, not software delay loops.

### 3. 8-bit request uses a generic SPI transaction helper

`hbprobe_swd_spi_request_out` at `0x4ff02e5a`:

- increments a debug counter
- computes packet parity dynamically
- stores the request byte on stack
- calls `hbprobe_swd_spi_direct_tx_words(8, &word, 1, true)`

`hbprobe_swd_spi_direct_tx_words` at `0x4ff02892` is generic:

- stack frame and callee-save registers
- debug counters
- validity checks for mode, handle, args, bit count, word count
- `hbprobe_swd_spi_wait_idle()`
- GPIO matrix route to SPI TX
- `hbprobe_swd_spi_config_tx(bit_count)`
- clear DMA flags
- loop over `word_count`
- `hbprobe_swd_spi_apply_config()`
- set `GPSPI3.cmd.usr`
- `hbprobe_swd_spi_wait_idle()`
- restore/release GPIO

For an 8-clock request, this fixed overhead is larger than the actual 0.8us SPI waveform.

### 4. `apply_config` and `wait_idle` are tight but expensive per tiny transfer

`hbprobe_swd_spi_apply_config`:

- sets `GPSPI3.cmd.update`
- polls `cmd.update`
- reads `cmd.update` again for return value

`hbprobe_swd_spi_wait_idle`:

- polls `GPSPI3.cmd.usr`
- reads `cmd.usr` again for return value

Each call is short in instruction count, but each poll reads the SPI peripheral register. Doing this for every 8/32-bit mini transaction is expensive.

### 5. RX32 path still has unnecessary hot-path work

`hbprobe_swd_spi_data32_in_parity` at `0x4ff03158`:

- stack frame and callee-save registers
- debug counter increments
- pointer/mode checks
- optional `hbprobe_swd_spi_prepare_data32_in`
- GPIO matrix route to SPI RX
- marker clear
- set `GPSPI3.cmd.usr`
- wait idle
- read `GPSPI3.data_buf[0]`
- update last-read diagnostic globals
- marker set/clear
- GPIO route back to GPIO
- parity GPIO clock
- call `hbprobe_swd_spi_unpack_rx_bits`
- update diagnostic globals

We already moved `unpack_rx_bits()` after parity capture. That reduced RX32 -> parity gap, but total transfer time still pays the unpack and diagnostic writes before returning to `SWD_TransferSlow`.

### 6. `hbprobe_swd_spi_unpack_rx_bits` is a 32-iteration loop

`hbprobe_swd_spi_unpack_rx_bits` at `0x4ff02d7c` loops once per bit.

The function reverses bit order inside each byte:

```c
value = bitrev8(raw_byte0) |
        bitrev8(raw_byte1) << 8 |
        bitrev8(raw_byte2) << 16 |
        bitrev8(raw_byte3) << 24;
```

This can be replaced by one of:

- configure SPI RX bit order to match SWD bit order, if verified by waveform/DPIDR;
- inline byte-wise bit reversal using masks and shifts;
- 256-byte IRAM/DRAM lookup table for byte bit-reverse.

The bit-twiddle option should be fast and avoids a table fetch:

```c
x = ((x & 0xF0F0F0F0u) >> 4) | ((x & 0x0F0F0F0Fu) << 4);
x = ((x & 0xCCCCCCCCu) >> 2) | ((x & 0x33333333u) << 2);
x = ((x & 0xAAAAAAAAu) >> 1) | ((x & 0x55555555u) << 1);
```

### 7. `__builtin_parity()` becomes a function call

After `hbprobe_swd_spi_data32_in_parity`, `SWD_TransferSlow` calls `__paritysi2` at `0x4fc00824`.

This is not in the GPIO parity sampling gap anymore, but it is still per read transfer and delays the return to turnaround/idle and the next transfer.

Use an inline parity helper instead:

```c
static inline uint32_t parity32_inline(uint32_t x)
{
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    return (0x6996u >> (x & 0xFu)) & 1u;
}
```

## Optimization plan

### Phase 1: create a dedicated SPI RX32 SWD transfer path

Add `SWD_TransferSpiRx32Fast(request, data)` and route SPI RX32 mode directly to it from `SWD_Transfer`.

Assumptions in this path:

- SPI RX32 mode is enabled.
- `data` is valid for read transfers.
- SWDIO/SWCLK pins are already initialized.
- Error counters are optional and disabled in the hot build.

The function should inline:

- request packet generation
- TX8 SPI start/wait
- release SWDIO
- turnaround clock
- ACK GPIO sample
- RX32 SPI start/wait
- raw FIFO read
- immediate parity GPIO sample
- inline bit reorder
- inline parity check
- turnaround/idle

Avoid calls to:

- `hbprobe_swd_io_mode_get`
- `hbprobe_swd_spi_request_out`
- `hbprobe_swd_spi_direct_tx_words`
- `hbprobe_swd_spi_data32_in_parity`
- `hbprobe_swd_spi_unpack_rx_bits`
- `__paritysi2`

Expected gain:

- request -> turnaround gap should drop substantially because the 8-bit request no longer goes through the generic transaction helper.
- RX32 -> parity is already improved, but can drop further by removing marker toggles and diagnostic writes.

### Phase 2: specialize SPI register programming

Build two explicit register templates:

- TX8 request template
- RX32 data template

For each template, precompute:

- `GPSPI3.user.val`
- `GPSPI3.ctrl.val`
- `GPSPI3.misc.val`
- `GPSPI3.ms_dlen`

Then implement two hot helpers:

- `swd_spi_tx8_request_fast(uint32_t packet)`
- `swd_spi_rx32_fast(uint32_t *raw)`

Each helper should be leaf or near-leaf, no generic loop, no dynamic `word_count`.

Further test:

- Check whether `GPSPI3.cmd.update` is required when only `data_buf` changes.
- If update is required only after changing user/ctrl/misc/ms_dlen, keep a current-template state and skip redundant updates.
- If template alternation still dominates, test using separate GP-SPI controllers for TX and RX so TX8/RX32 configs stay resident and only GPIO matrix routing changes.

### Phase 3: remove hot-path diagnostics from the production fast path

Wrap these with a build flag:

- `s_swd_spi_*_calls`
- `s_swd_spi_last_*`
- marker toggles
- last error writes on success

Keep a debug build variant for diagnostics. The production fast path should not write multiple diagnostic globals per transfer.

### Phase 4: reduce critical-section cost

Current `SWD_Transfer` enters/exits a FreeRTOS critical section per SWD transfer.

Move mutual exclusion up one layer where possible:

- lock around a CMSIS-DAP transfer command or transfer block;
- keep individual SWD bit operations lock-free inside the already locked block.

Expected gain:

- This will mostly improve inter-transfer throughput and CMSIS-DAP TransferBlock speed.
- It will not fix the intra-transfer GPIO/SPI boundary gaps by itself.

### Phase 5: improve ACK/parity clock generation only after phase 1

The ACK GPIO sequence is already unrolled. Do not spend more time on NOP tuning here until the helper/function-call overhead is removed.

If GPIO single-bit speed remains too slow after phase 1:

- test a tiny SPI/RMT-generated ACK read only if it does not add invalid extra SWCLK cycles;
- do not use 36-clock or 40-clock RX for normal SWD reads, because ACK/parity are target-to-host protocol fields and extra clocks can disturb the following SWD phase.

## Recommended implementation order

1. Add inline `bitrev8_per_byte32()` and `parity32_inline()`.
2. Disable marker and diagnostic globals in the hot build.
3. Implement `SWD_TransferSpiRx32Fast()` as a single compact IRAM function.
4. Capture CH9 at 100MHz again and compare:
   - request -> turnaround
   - turnaround -> ACK0
   - ACK -> RDATA
   - RDATA -> parity
   - parity -> next request
5. Only after per-transfer gaps shrink, return to CMSIS-DAP multi-queue and RAM-loader throughput tests.

## Current expectation

With only assembly-level cleanup and no protocol change:

- 10MHz SPI bursts should stay correct.
- RX32 -> parity can likely drop below `2 us`.
- request -> turnaround can likely drop from about `3 us` toward `1 us`.
- ACK bit spacing may remain around `0.5 us` to `0.9 us` if GPIO peripheral read/write latency dominates.

To move beyond that, the design needs fewer SPI/GPIO boundaries per SWD transfer or a second hardware engine/controller to keep TX and RX templates resident.
