# SWD SPI RX fast path instability investigation

Date: 2026-06-12

## Scope

This report investigates why the experimental ESP32-P4 GP-SPI assisted SWD RX path can read DPIDR correctly, but later AP/DP operations are unstable.

No firmware behavior was changed in this investigation. The conclusion is based on the current source tree and existing logic-analyzer/openocd evidence.

## Evidence

Current fast path code:

- `code/hbprobe/main/cmsis_dap/SW_DP.c`
  - `SWD_TransferFast()` uses SPI for request output, then GPIO turnaround, then SPI RX for ACK, then SPI RX for read data or SPI TX for write data.
  - The SWD wire transfer is therefore split into multiple independently scheduled SPI/GPIO segments.
- `code/hbprobe/main/hbprobe_dap.c`
  - `hbprobe_swd_spi_sequence_out()` calls `spi_device_polling_transmit()` and then restores both SWCLK/SWDIO to GPIO.
  - `hbprobe_swd_spi_bits_in()` calls a separate `spi_device_polling_transmit()` for 3-bit ACK and another for 33-bit read data, then restores GPIO matrix and forces SWCLK high.
  - SPI output device is configured as mode 3, half-duplex, 3-wire, LSBFIRST.
  - SPI input clock is clamped to 8 MHz, while output can be 80 MHz.

Official DAPLink reference:

- `G:/daplink_hs/daplink/source/daplink/cmsis-dap/SW_DP.c`
  - `SWD_TransferFast()` is a single continuous state machine:
    request -> turnaround -> ACK -> data phase -> turnaround -> idle.
  - It does not re-route pins or reinitialize a peripheral between ACK and data.

Existing benchmark:

- `skill/swd_spi_dualclk_80out_8in_adapter9500_4k_20260611.json`
  - OpenOCD can read `SWD DPIDR 0x6ba02477`.
  - 4 KB write/read verify is false; both operations stop after DPIDR-level bring-up.

Existing waveform decode:

```text
python skill/analyze_swd_timing.py skill/captures/swd_dualclk_80out8in_adapter9500_fail_500m_20260611.sr --limit 2000
```

Result:

```text
SWCLK burst: avg=79887.877 kHz median=83333.333 kHz
SWD packets: OK=2 invalid_011=1
SWD examples: 136: DP R A=0x0 ACK=OK; 182: DP W A=0x0 ACK=OK; 279: AP R A=0xc ACK=invalid_011
```

This proves that the first DP read path is not sufficient validation. The failure is already visible at the first AP read ACK after DPIDR/DP setup.

## Root cause

Primary root cause: the SPI fast path is not wire-equivalent to the official DAPLink SWD transfer state machine.

The current implementation splits one SWD transfer into several SPI/GPIO transactions:

1. request output
2. GPIO turnaround
3. 3-bit ACK input
4. 33-bit data input or 33-bit data output
5. GPIO turnaround/idle

Each SPI helper restores GPIO matrix ownership and forces SWCLK/SWDIO state after its small segment. This adds segment boundaries at places where the official SWD transfer has no such boundary, especially between ACK and read data, and around write-data turnaround.

The DPIDR read can still pass because it is a simple DP read and the current bit alignment fixes are good enough for that isolated transfer. The later AP/DP sequence is more sensitive:

- AP reads are posted by CMSIS-DAP/OpenOCD; the following transfers must still consume and align all wire-level ACK/data/parity phases exactly.
- AP accesses introduce SELECT/TAR/DRW/RDBUFF chains, so a single extra edge, wrong idle phase, or shifted ACK decode quickly appears as invalid ACK.
- The existing failing waveform shows `AP R A=0xc ACK=invalid_011`, which is consistent with a line-level phase/turnaround problem rather than a flash-loader problem.

Secondary risks:

- SPI RX mode/edge is not yet proven against SWD timing. Current mode 3 works for DPIDR after software bit reversal/alignment, but that does not prove the sampling edge is robust.
- 3-wire SPI direction control on the SWDIO GPIO is mixed with manual GPIO matrix output enable changes. The driver may still reconfigure the MOSI/SIO line around transactions.
- `spi_device_polling_transmit()` is used inside the SWD hot path. It is too heavy for production and can add unpredictable latency/jitter at sub-transfer boundaries.

## Repair plan

### Step 1: freeze current SPI RX path as diagnostic only

Do not treat the existing request/ACK/data split implementation as a production fast path. Keep it behind the vendor command for experiments, but do not use it for normal OpenOCD/Keil traffic until it passes full AP/DP sequence tests.

### Step 2: implement one transfer-level accelerator

Replace the piecemeal helpers with a single `hbprobe_swd_spi_transfer()` routine that owns the entire SWD wire transfer:

- Request phase: emit all 8 request bits with SPI or deterministic GPIO.
- Turnaround: generate exactly `DAP_Data.swd_conf.turnaround` clock cycles with SWDIO Hi-Z.
- Read transfer: read ACK + 32 data bits + parity in one continuous RX run after turnaround, i.e. 36 bits total, then do the final turnaround and idle.
- Write transfer: read ACK, do exactly one turnaround, then output 32 data bits + parity in one continuous TX run.
- Do not restore GPIO matrix between ACK and data.
- Restore GPIO only at legal SWD transfer boundaries.

This should be implemented as a transfer-level replacement for the official DAPLink `SWD_TransferFast()` semantics, not as independent request/read/write helper substitutions.

### Step 3: prove RX phase and bit packing with a fixed validation matrix

Before raising speed, validate at 1 MHz and compare against the GPIO path:

- DP IDCODE read
- DP ABORT write
- DP SELECT write
- DP CTRL/STAT read/write
- AP IDR read
- AP TAR write
- AP DRW read/write
- DP RDBUFF read

For each case, store LA capture and decode with `skill/analyze_swd_timing.py`. DPIDR-only success is not accepted as a pass condition.

### Step 4: remove driver calls from the hot path

Once the wire-level sequence is correct, replace `spi_device_polling_transmit()` in SWD fast path with preconfigured GP-SPI LL/register transactions located in internal RAM:

- no heap access
- no FreeRTOS queue/lock path
- no callback path
- no flash/PSRAM dependency
- GPIO turnaround helpers in IRAM

The ESP-IDF SPI master driver can remain for initialization, but the SWD transfer hot path should use stable, precomputed register programming.

### Step 5: speed ramp with waveform gates

Ramp only after each speed passes AP/DP sequence validation:

1. GPIO baseline
2. SPI transfer-level accelerator at 1 MHz
3. 2 MHz, 4 MHz, 8 MHz
4. 9.5 MHz OpenOCD adapter target
5. higher output clocks only after ACK/data RX is stable

For each step keep:

- OpenOCD log
- `analyze_swd_timing.py` output
- `.sr` and converted `.dsl` capture
- measured ACK/data phase correctness

## Expected fix

The most likely stable design is not "SPI for every small bitfield", but "one SWD transfer compiled into a small sequence of deterministic SPI/GPIO phases".

The first concrete code fix should combine ACK and read-data RX into one 36-clock RX segment and stop restoring GPIO matrix between ACK and data. That directly targets the failure observed at the first AP read.

If that still fails, the next fix is to abandon ESP-IDF `spi_device_polling_transmit()` in the SWD transfer hot path and use GP-SPI LL/register control so the clock phase, direction switch, and GPIO matrix state are explicitly controlled.
