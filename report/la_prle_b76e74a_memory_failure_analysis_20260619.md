# LA PRLE b76e74a vs Current Memory Failure Analysis - 2026-06-19

## Scope

Request: compare historical commit `b76e74a` with the current code and current
map file, and identify why the current PRLE 4/5-slot Gray16 self-test fails
with an allocation error.

Current HEAD when inspected: `9e72bbd docs: diagnose prle gray16 deep slot start`

Current map inspected:

```text
code/hbprobe/build/hbprobe.map
code/hbprobe/build/hbprobe.elf
```

## Short Answer

The current failure is not caused by pin changes, BitScrambler mapping, or the
static PRLE buffers being linked into internal RAM.

The immediate cause is runtime internal-DMA heap pressure:

1. The current Gray16 self-test source allocates a 128 KiB internal DMA payload.
2. PRLE `direct-internal-block` then allocates a 4/5-slot internal DMA receive
   payload.
3. Current code needs four full-frame output stages, each 32832 bytes, while
   `b76e74a` used only two full-frame output stages.
4. The current peak contiguous internal-DMA allocation demand exceeds the
   available internal DMA heap/contiguous block when Gray16 TX is active.

Firmware returns `ESP_ERR_NO_MEM` (`257`). The host currently reports this as a
USB EP0 pipe error because the vendor start command stalls on error.

## Current Map Evidence

Current static section sizes:

```text
.iram0.text   124662
.dram0.data    18622
.dram0.bss     29184
.dram1.bss     85776
.ext_ram.bss  291840
```

Current large PRLE static buffers are correctly in PSRAM/external RAM:

```text
48000000 00010000 b s_prle_static_output_stages
48010000 00008000 b s_prle_static_frame
48018000 0002f400 b s_prle_static_direct_payload
```

Therefore the older local `sdkconfig` issue, where `EXT_RAM_BSS_ATTR` buffers
were accidentally placed in internal DRAM, is not the current failure.

Current notable internal RAM static users from `nm`:

```text
4ff47ca4 00008000 b s_raw_mem_direct_segments      32768 B
4ff25180 00004040 b s_dap_cmd_queue                16448 B
4ff4ff40 00002000 b s_hw_pattern_counter_payload    8192 B
4ff40000 00001000 b s_cdc_rx_buf                    4096 B
4ff291c0 00001000 b s_cdc_tx_buf                    4096 B
4ff41400 00001000 b s_rx_bridge1_buf                4096 B
4ff42400 00001000 b s_rx_bridge_buf                 4096 B
4ff43400 00001000 b s_raw_dap_resp_buf              4096 B
4ff44400 00001000 b s_rx_dap_buf                    4096 B
```

Idle runtime status after cleanup still reports a healthy heap:

```text
internal_free_bytes ~= 364424
internal_largest_free_block ~= 303104
```

The problem appears only when the runtime test simultaneously allocates Gray16
TX payload, PRLE direct payload, and PRLE output stages.

## b76e74a vs Current Code

### Direct receive block size

`b76e74a`:

```c
HBPROBE_LA_PRLE_ZC_BLOCK_BYTES = 32320
```

Current:

```c
HBPROBE_LA_PRLE_ZC_BLOCK_BYTES = 32256
```

This change was made for PARLIO node alignment. It is not the failure cause; it
slightly reduces each receive block.

### PRLE output stage count

`b76e74a`:

```c
HBPROBE_LA_PRLE_PSRAM_BLOCK_ACTIVE_STAGE_COUNT =
    (HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE ? 6U : 2U)
```

Current:

```c
HBPROBE_LA_PRLE_PSRAM_BLOCK_ACTIVE_STAGE_COUNT =
    (HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE ? 6U : 4U)
```

This is the important regression for internal-DMA peak memory. With full-frame
stage mode:

```text
HBPROBE_LA_PRLE_ZC_STAGE_BYTES = 64 + 32768 = 32832 B
```

So:

```text
b76e74a output stages: 2 * 32832 =  65664 B
current output stages: 4 * 32832 = 131328 B
delta:                              +65664 B
```

That extra 64 KiB is enough to push Gray16 4/5-slot self-test over the edge.

### PRLE runtime allocations

Current `hbprobe_la_prle_bench_alloc_buffers()` allocates direct receive payload
from internal DMA heap:

```c
heap_caps_aligned_calloc(...,
    MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT)
```

Current `hbprobe_la_prle_configure_psram_segments()` allocates each output
stage from internal DMA heap:

```c
heap_caps_aligned_alloc(...,
    MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT)
```

Current `hbprobe_la_hw_pattern_prepare_counter_bits()` allocates Gray16/counter
payload from internal DMA heap:

```c
bytes = (1 << 16) * 2 = 131072
caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT
```

The code comment says this is intentional because large PARLIO TX loop payloads
from PSRAM were observed to repeat only the first few samples on ESP32-P4.

## Peak Internal-DMA Demand

Pattern-active Gray16 self-test:

```text
Gray16 TX payload:                  131072 B
4-slot direct receive payload:      129024 B
5-slot direct receive payload:      161280 B
current 4 output stages:            131328 B
b76e74a 2 output stages:             65664 B
```

Approximate peak demand before smaller descriptors/queues/tasks:

```text
current, Gray16 + 4-slot: 131072 + 129024 + 131328 = 391424 B
current, Gray16 + 5-slot: 131072 + 161280 + 131328 = 423680 B

b76e74a, Gray16 + 4-slot-equivalent: 131072 + 129024 + 65664 = 325760 B
b76e74a, Gray16 + 5-slot-equivalent: 131072 + 161280 + 65664 = 358016 B
```

The current idle largest block is about 303 KiB. Fragmentation and already
allocated objects reduce this further. Therefore the current pattern-active
4/5-slot configuration cannot fit reliably.

## Why b76e74a Reproduced Earlier

The historical `b76e74a` report used a different benchmark shape:

```text
la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000
la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external --rx-clk-gpio 16 \
  --sample-rate-hz 40000000 \
  --payload-bytes 193920 \
  --psram-buffer-bytes 8388608 \
  --fake-usb-stream \
  --stream-ep-count 2 \
  --no-active-status-poll
```

Key differences from the current failing Gray16 test:

- `counter8clk`, not 16-bit Gray16 continuity source.
- fake USB stream, not real 2-EP USB streaming/readback validation.
- 8 MiB PSRAM ring, not the current 30 MiB product ring.
- `b76e74a` had only two full-frame output stages.
- The accepted result was backend throughput/overflow validation, not decoded
  Gray16 continuity validation.

The report `local_product_profile_repro_20260618.md` also records a separate,
already-fixed issue: stale local `sdkconfig` once placed large `EXT_RAM_BSS_ATTR`
PRLE static buffers in internal DRAM. The current map proves that is no longer
true.

## Failure Point From Current Test

Current 4/5-slot Gray16 active test status:

```text
last_error = 257 (ESP_ERR_NO_MEM)
partial_callback_count = 0
psram_block_count = 0
```

This means failure occurs before PARLIO callbacks and before PSRAM block setup
completes. It is a start/setup allocation failure, not runtime capture overflow.

When the Gray16 TX source is stopped, the same 4/5-slot PRLE setup starts:

```text
No-pattern 4-slot: last_error=0, psram_block=16448 x 1912
No-pattern 5-slot: last_error=0, psram_block=16448 x 1912
```

That confirms the direct block size itself is valid. The conflict is the
combined internal-DMA allocation set.

## Root Cause

The current memory allocation failure is caused by a combination of:

1. Current code increasing full-frame output staging from 2 to 4 stages.
2. Gray16 self-test requiring a 131072-byte internal DMA TX loop payload.
3. PRLE 4/5-slot direct receive payload also requiring a large contiguous
   internal DMA allocation.
4. Internal heap fragmentation/contiguous block limit after static IRAM/DRAM
   and runtime allocations.

The extra two full-frame output stages compared with `b76e74a` add about 64 KiB
of internal-DMA demand and are the decisive code-level difference.

## Recommended Fix Direction

1. Restore PRLE full-frame active output stage count to 2 for this path, or make
   it configurable per benchmark/product mode.
2. Add PRLE start diagnostics in the host: on EP0 pipe error, immediately read
   PRLE status and print `last_error`, `direct_payload_bytes`,
   `direct_block_count`, `internal_free_bytes`, and `internal_largest_free_block`.
3. For self-test only, avoid simultaneous large internal-DMA allocations:
   - use smaller Gray16/counter loop payload where acceptable,
   - or use an external waveform source for deep-slot PRLE validation,
   - or redesign PARLIO TX pattern source so it does not need 128 KiB internal
     DMA while PRLE is starting.
4. Keep verifying map after build:
   - PRLE static buffers must remain in `0x480...` external RAM.
   - internal largest free block must be checked before starting deep-slot PRLE.

## Build

No code was changed for this analysis. Build was not run. The current map was
the existing `code/hbprobe/build/hbprobe.map` generated at current local build.
