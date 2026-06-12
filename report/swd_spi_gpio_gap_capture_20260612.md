# SWD SPI/GPIO gap capture and fast-path trim - 2026-06-12

## Scope

- Task: use Kingst LA5016 to capture SWD at 100MHz, CH9 falling-edge trigger, 1ms window, then decode protocol and measure edges.
- Channels:
  - CH8: SWDIO
  - CH9: SWCLK
  - CH10: SWO
  - CH11: NRST
- Stimulus: OpenOCD 64KB SRAM write/read benchmark at requested SWD 10MHz.
- Firmware mode: default `HBPROBE_SWD_IO_SPI_RX32`.

## Code changes

- Added `SW_READ_ACK_FAST()` in `code/hbprobe/main/cmsis_dap/SW_DP.c`.
  - It samples all 3 ACK bits with consecutive GPIO register operations and assembles ACK after the clocks.
  - This removes per-bit ACK accumulation from between the three GPIO clock pulses.
- Moved RX32 unpack later in `code/hbprobe/main/hbprobe_dap.c`.
  - `hbprobe_swd_spi_data32_in_parity()` now captures the parity bit immediately after reading the raw SPI FIFO word.
  - The 32-bit unpack loop runs after the parity clock, so it no longer stretches the RDATA32 -> parity gap.
- Added reusable analyzer:
  - `skill/analyze_swd_bursts.py`
  - It parses `.sr`, cuts SWCLK bursts by gap threshold, exports text/CSV, and decodes SWD request/ACK candidates.

## Build/flash

- Build command: `. G:\esp32-s3\esp-idf\export.ps1; idf.py build`
- Flash command: `. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash`
- Result: build OK, flash OK.

## Captures

Baseline before the fast-path trim:

- SR: `skill/captures/swd_ch9fall_ram_100m_1ms_20260612_20260612_171223.sr`
- DSView: `skill/captures/swd_ch9fall_ram_100m_1ms_20260612_20260612_171223.dsl`
- Decode text: `skill/captures/swd_ch9fall_ram_100m_1ms_20260612_20260612_171223.burst.txt`
- Decode CSV: `skill/captures/swd_ch9fall_ram_100m_1ms_20260612_20260612_171223.burst.csv`

After the fast-path trim:

- SR: `skill/captures/swd_ch9fall_fastack_100m_1ms_20260612_20260612_172038.sr`
- DSView: `skill/captures/swd_ch9fall_fastack_100m_1ms_20260612_20260612_172038.dsl`
- Decode text: `skill/captures/swd_ch9fall_fastack_100m_1ms_20260612_20260612_172038.burst.txt`
- Decode CSV: `skill/captures/swd_ch9fall_fastack_100m_1ms_20260612_20260612_172038.burst.csv`

## Protocol decode

The after-fix capture decodes valid SWD request/ACK sequences. Examples:

- `DP R A=0x0`, ACK OK, request gap `3.190 us`, ACK-to-data `1.880 us`, data-to-next `2.690 us`
- `DP W A=0x0`, ACK OK, request gap `3.120 us`, ACK-to-data `3.770 us`, data-to-next `6.220 us`
- `DP R A=0xC`, ACK OK, request gap `2.960 us`, ACK-to-data `1.870 us`, data-to-next `2.810 us`
- `DP R A=0x4`, ACK OK, request gap `3.060 us`, ACK-to-data `1.850 us`, data-to-next `2.710 us`

OpenOCD benchmark still passes:

- DPIDR: `0x6ba02477`
- 64KB SRAM write: `0.198 MB/s`
- 64KB SRAM read: `0.171 MB/s`
- Verify: OK

## Edge measurements

After-fix capture:

- SPI burst period median: `100 ns`, equivalent to `10 MHz`.
- SPI high/low median: `50 ns / 50 ns`.
- Gap count: `69`
- Gap median: `1.950 us`
- Gap p95: `96.360 us`
- Largest gaps in the 1ms window: `300.700 us`, `160.950 us`, `131.210 us`, `96.360 us`.

These large gaps are host/OpenOCD/CMSIS-DAP transaction-level idle gaps, not the 10MHz SPI burst itself.

## Before/after delta

The useful improvement is on read-data-to-parity:

- Before:
  - DPIDR read data -> parity: `4.450 us`
  - Later DP read data -> parity examples: `3.880 us`, `3.930 us`, `3.910 us`
- After:
  - DPIDR read data -> parity: `2.690 us`
  - Later DP read data -> parity examples: `2.810 us`, `2.710 us`, `2.720 us`

So moving unpack after parity removed about `1.1 us` to `1.8 us` from the read-data parity path.

ACK GPIO clocks remain around the same order:

- Consecutive ACK bit gaps are still typically `0.75 us` to `0.90 us`.
- The request -> turnaround gap remains about `3.0 us`.
- The turnaround -> ACK0 gap remains about `2.27 us` to `2.35 us` on read transfers because RX32 SPI configuration/pre-arm is still between turnaround and ACK.

## Root cause

The waveform proves the SWD request/data SPI bursts are not running at 1MHz. They are running at the requested 10MHz.

The 1MHz-looking parts are the GPIO-only single-bit phases and SPI/GPIO boundary gaps:

- turnaround clock
- ACK bits
- parity bit
- idle/turnaround clocks
- GPIO matrix re-route between SPI and GPIO
- SPI register update/start/wait overhead per tiny transaction

The current architecture still emits many very short SPI transactions per SWD transfer. That gives correct protocol timing, but it cannot deliver high throughput until the number of SPI/GPIO boundaries per SWD transfer is reduced.

## Next steps

1. Add marker capture for GPIO32 on the LA channel actually wired to P4 GPIO32, then distinguish:
   - SPI wait idle
   - GPIO matrix switch
   - RX pre-arm
   - data FIFO read
   - parity GPIO clock
2. Test whether RX32 configuration can be safely precomputed without `GPSPI3.cmd.update` on every read transaction.
3. Try a combined read fast path:
   - request by SPI
   - turnaround/ACK by unrolled GPIO
   - RX32 by SPI
   - parity immediately by GPIO
   - no intermediate helper calls on the hot path
4. After per-transfer gaps are reduced, return to multi-queue CMSIS-DAP handling. The current 100us-level gaps show OpenOCD/CMSIS-DAP transaction pacing is also a major throughput limiter.
