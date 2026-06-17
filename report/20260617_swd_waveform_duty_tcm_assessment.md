# SWD waveform duty and TCM/SPM assessment - 2026-06-17

## Context

The current dedicated-IO SWD waveform is not clean enough for the next performance target:

- request / ACK / WDATA33 / RDATA33 SCLK frequency should be stable.
- SCLK duty should be close to 50%.
- Question: would moving `SWD_Transfer` to TCM RAM make it faster?

## Current placement

`SWD_Transfer` is already linked into internal instruction RAM:

- symbol address observed in the current build: `0x4ff0a48c`
- this is the ESP32-P4 internal SRAM/IRAM region, not PSRAM and not QSPI flash/cache
- current hot attribute in `SW_DP.c`: `IRAM_ATTR`

ESP32-P4 also exposes a small SPM/TCM-style region in this build:

- linker memory region: `spm_idram_seg`
- base: `0x30100000`
- size: `0x2000` bytes

Therefore moving the whole `SWD_Transfer` body to SPM/TCM is probably not the first fix. The function and helper paths are too large for a low-risk full move, and the observed waveform issue is not explained only by instruction fetch latency.

## Why TCM/SPM is not the primary fix

The poor duty and unstable phase timing are more consistent with asymmetric bit primitives:

- write path can do SWDIO update plus SWCLK low/high writes
- read path must drive SWCLK low, sample SWDIO, then drive SWCLK high
- ACK/RDATA paths include input read and decode work between SPI/dedicated-IO operations
- inter-phase gaps can leave SWCLK high, so whole-window duty measurements can report a very high duty even if the burst itself is closer

TCM/SPM may reduce instruction fetch stalls if present, but it will not automatically make the low half and high half of each SWCLK cycle symmetric.

## Required timing model

The SWD bit primitives should be treated separately:

- `SWJ_Sequence` / line reset: clock-only path
- request: output path, 8 bits
- turnaround: clock-only or direction-change path
- ACK: input path, 3 bits
- RDATA33: input path, 32 data bits plus parity
- WDATA33: output path, 32 data bits plus parity
- idle: clock-only path

Do not tune line reset and assume it applies to ACK/RDATA/WDATA. The critical reference should be SWD transfer ACK and data phases.

## Proposed fix direction

1. Add a phase-aware analyzer that reports min/median/max period, high time, low time, duty, and bit count for each SWD phase. The generic burst-level duty number is not enough.
2. Add a vendor benchmark that emits controlled phase-only patterns:
   - request8 only
   - ACK/read-style input clocks
   - WDATA33 only
   - RDATA33 only
   - turnaround/idle clocks
3. Redesign the dedicated-IO bit primitives with explicit symmetric low/high dwell:
   - prepare SWDIO before the timed clock edge where possible
   - use the same SWCLK low/high write primitive across request, write, read, and idle
   - compensate the read-side `csrr` cost with high-side NOPs if needed
   - use per-phase delay parameters instead of one global delay
4. Only after the symmetric IRAM version is measured, test SPM/TCM for tiny inner loops:
   - move only the unrolled read/write/clock inner loops to `SPM_IRAM_ATTR`
   - compare cycle counter and 500 MHz LA waveform against the IRAM version
   - keep SPM/TCM only if it gives measurable improvement

## Current conclusion

Current evidence supports this wording:

> `SWD_Transfer` is already in internal IRAM. TCM/SPM may improve a small hot loop if instruction fetch is proven to be the bottleneck, but it is not expected to fix the current waveform duty problem. The immediate fix should be symmetric dedicated-IO SWCLK primitives plus per-phase measurement.

## Next gated task

Implement the phase-aware analyzer and controlled vendor timing patterns first. Then tune dedicated-IO SWD low/high dwell per phase and capture at 500 MHz with CH8/CH9 plus marker channels.
