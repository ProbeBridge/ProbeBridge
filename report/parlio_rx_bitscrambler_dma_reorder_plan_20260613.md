# PARLIO RX BitScrambler DMA Reorder Plan - 2026-06-13

## Goal

Replace the current CPU software bit reordering in the HBProbe LA stream with ESP32-P4 BitScrambler hardware on the PARLIO RX DMA path.

Target data path:

```text
PARLIO RX pins
  -> PARLIO RX FIFO
  -> RX BitScrambler attached to PARLIO DMA path
  -> GDMA RX descriptor
  -> memory buffer already reordered for channel-major/RLE
  -> per-channel RLE compressor
  -> PSRAM compressed ring
  -> cache sync task
  -> USB LA IN
```

## TRM Evidence

From ESP32-P4 TRM:

- Chapter 58 PARLIO says PARLIO transfers external parallel-bus data to internal memory through GDMA, and the RX unit stores received data to internal memory via GDMA.
- Chapter 58 states PARLIO supports 1/2/4/8/16-bit data bus width and maximum IO clock frequency of 40 MHz.
- Chapter 58.5.5 says PARLIO RX generates GDMA SUC EOF either by configured bit length or external enable signal.
- Chapter 58 register `PARL_IO_RX_DATA_CFG_REG` has `PARL_IO_RX_BUS_WID_SEL`, `PARL_IO_RX_DATA_ORDER_INV`, and `PARL_IO_RX_BITLEN`; this only supports byte bit-order inversion, not channel-major reordering.
- Chapter 59 says ESP32-P4 includes two BitScramblers: one TX path and one RX path.
- Chapter 59 says BitScrambler can attach to DMA-capable peripheral paths and modify data flowing down that DMA channel.
- Chapter 59 feature list says BitScrambler processes up to 32 bits per DMA clock period.
- Chapter 59.5 programming procedure says the RX path is configured by swapping TX prefixes for RX prefixes, including peripheral attach, enable, program load, reset/start, DMA transaction, halt, and FIFO reset.

Conclusion: the hardware-supported path is `PARLIO RX -> RX BitScrambler -> GDMA RX -> memory`; this is not a PARLIO register-only feature.

## IDF Evidence

Relevant IDF code:

- `driver/bitscrambler.h` exposes `bitscrambler_config_t` with `dir` and `attach_to`, and supports single-direction BitScrambler handles.
- `bitscrambler.c` `bitscrambler_enable()` calls `bitscrambler_ll_select_peripheral(handle->hw, handle->cfg.dir, handle->cfg.attach_to)` and then enables the selected direction.
- `bitscrambler_peri_select.h` defines `SOC_BITSCRAMBLER_ATTACH_PARL_IO = 3`.
- `parlio_rx.c` allocates a GDMA RX channel and connects it to `GDMA_TRIG_PERIPH_PARLIO, 0`.
- `driver/parlio_bitscrambler.h` only decorates PARLIO TX units, so HBProbe LA should use `driver/bitscrambler.h` directly for RX.

## Implementation Strategy

### 1. Add BitScrambler source file

Add a bsasm source such as:

```text
code/hbprobe/main/la_rx_chmajor_16x32.bsasm
```

Add to `main/CMakeLists.txt`:

```cmake
target_bitscrambler_add_src("la_rx_chmajor_16x32.bsasm")
```

Declare in C:

```c
#include "driver/bitscrambler.h"
#include "hal/bitscrambler_peri_select.h"

BITSCRAMBLER_PROGRAM(s_la_rx_chmajor_16x32_program, "la_rx_chmajor_16x32");
```

Add `esp_driver_bitscrambler` to component requirements.

### 2. Attach RX BitScrambler to PARLIO

In `hbprobe_la_start()` after PARLIO RX unit creation and before starting `parlio_rx_unit_receive()`:

```c
bitscrambler_config_t bs_cfg = {
    .dir = BITSCRAMBLER_DIR_RX,
    .attach_to = SOC_BITSCRAMBLER_ATTACH_PARL_IO,
};
ESP_ERROR_CHECK(bitscrambler_new(&bs_cfg, &s_la_bs));
ESP_ERROR_CHECK(bitscrambler_enable(s_la_bs));
ESP_ERROR_CHECK(bitscrambler_load_program(s_la_bs, s_la_rx_chmajor_16x32_program));
ESP_ERROR_CHECK(bitscrambler_reset(s_la_bs));
ESP_ERROR_CHECK(bitscrambler_start(s_la_bs));
```

Stop path:

```c
bitscrambler_reset(s_la_bs);
bitscrambler_disable(s_la_bs);
bitscrambler_free(s_la_bs);
```

Order matters:

1. Configure PARLIO RX and GDMA descriptors.
2. Enable/load/reset/start RX BitScrambler.
3. Start PARLIO RX receive transaction.

This follows TRM Chapter 59.5, adapted from TX to RX.

### 3. Use a fixed transform block

Do not try to make one BitScrambler program transform an arbitrary-length stream into fully channel-major layout. BitScrambler has only 8 instructions and 64-bit input window, so the reliable hardware transform should operate on small fixed groups.

Recommended first transform:

```text
Input:  32 samples x 16 channels = 512 bits = 64 bytes
Output: 16 channels x 32 bits    = 512 bits = 64 bytes
```

Input is PARLIO sample-major:

```text
sample0[15:0], sample1[15:0], ... sample31[15:0]
```

Output is channel-block-major:

```text
ch0 bits for sample0..31  -> uint32_t
ch1 bits for sample0..31  -> uint32_t
...
ch15 bits for sample0..31 -> uint32_t
```

This is enough to remove the expensive CPU transpose. The RLE compressor can then scan 32-bit words per channel instead of extracting every channel bit from every 16-bit sample.

### 4. BitScrambler program shape

Because the BitScrambler input register exposes 64 bits and can emit 32 bits per cycle, the transform can be structured as:

```text
cfg prefetch true
cfg eof_on upstream
cfg trailing_bytes 8

loop:
  # Use set lines to map one channel's bit across 32 samples into output bits 0..31.
  # Then write 32 and advance/read enough input for the next stage.
```

However, a full 32-sample transpose likely exceeds 8 instruction slots if done as one monolithic mapping. Practical alternatives:

1. **Preferred V1: 8-sample block transform**
   - Input: 8 samples x 16ch = 16 bytes.
   - Output: 16 channels x 8 bits = 16 bytes.
   - Simpler bsasm, likely fits in 8 instructions.
   - RLE compressor accumulates four 8-bit groups into 32-bit runs if needed.

2. **V2: 16-sample block transform**
   - Input/output: 32 bytes.
   - Better compressor locality.
   - Must confirm bsasm instruction count.

3. **V3: 32-sample block transform**
   - Best RLE input format.
   - Only use if instruction count and mux constraints fit.

The first implementation should start with 8-sample blocks, because it is much easier to validate with loopback and still removes the per-bit CPU transpose.

### 5. Integrate with current LA compressor

Change raw block semantics:

Current:

```text
raw buffer = PARLIO sample-major u16 samples
CPU extracts channel bits
```

New:

```text
raw buffer = BitScrambler channel-block-major groups
RLE reads channel groups directly
```

For 8-sample transform:

```text
group 0:
  byte ch0 samples 0..7
  byte ch1 samples 0..7
  ...
  byte ch15 samples 0..7
group 1:
  byte ch0 samples 8..15
  ...
```

RLE state should be persistent across groups inside a frame:

```c
for each group:
    for ch in enabled_channels:
        uint8_t bits = group[ch];
        consume 8 bits into channel RLE state
```

This avoids rebuilding a full channel-major bitmap in RAM. The BitScrambler output becomes a streamable input to RLE.

### 6. Validation path

Use three stages:

1. **BitScrambler loopback unit test**
   - Feed synthetic sample-major patterns.
   - Run `bitscrambler_loopback_create(... SOC_BITSCRAMBLER_ATTACH_PARL_IO ...)`.
   - Verify output channel-block-major bytes exactly.

2. **PARLIO synthetic internal signal test**
   - Feed known GPIO pattern into PARLIO.
   - Capture through RX BitScrambler.
   - Verify sequence and channel grouping.

3. **USB LA stream test**
   - Use `hbprobe_bulk.py la-capture`.
   - Check frame sequence, compression ratio, and overflow counters.

### 7. Risks

- The global RX BitScrambler is exclusive. No other RX peripheral path can use it while LA is active.
- PARLIO RX driver has no public hook for BitScrambler, so `hbprobe_la` must own lifecycle order carefully.
- If `parlio_rx_unit_receive()` internally resets/starts GDMA in a way that races with BitScrambler start, start order may need to be adjusted: prepare PARLIO transaction first, start BitScrambler, then allow PARLIO RX clock/start.
- The bsasm instruction budget is tight. Start with 8-sample transform, not 32-sample transform.
- EOF mode must match PARLIO RX EOF. Use upstream EOF and trailing bytes initially, then tune after loopback tests.

## Recommendation

Implement V1 as an 8-sample x 16-channel hardware transpose:

```text
16 bytes sample-major in -> 16 bytes channel-block-major out
```

This gives most of the CPU reduction while keeping the BitScrambler program small enough to be realistic. After the loopback test passes, integrate it into `hbprobe_la` and remove the software per-bit transpose from the hot path.
