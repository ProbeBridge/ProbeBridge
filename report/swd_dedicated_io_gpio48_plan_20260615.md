# SWD Dedicated IO GPIO48 Check and Optimization Plan - 2026-06-15

## Context

The dedicated IO raw benchmark originally failed to show SWCLK until `benchmark_h750_ram_openocd.py` had run once. After that, CH9 showed the expected high-speed clock.

The cause matches the ESP-IDF dedicated GPIO rule: a dedicated GPIO bundle is bound to the CPU core that creates it, and dedicated GPIO CSR operations must run on that same core. The firmware had initialized the default SWD dedicated bundle during `app_main`, while TinyUSB/DAP control traffic later ran on core 1. That can make CSR benchmark counters look valid while the physical pin is not driven.

## TRM Verification

Source: `downloads/ESP32-P4/official_materials/reference_manual/esp32-p4_technical_reference_manual_en.pdf`.

Relevant sections:

- Chapter 1, Section 1.13.2 `Dedicated IO`, PDF pages 167-169.
- Chapter 9 `GPIO Matrix and IO MUX`, PDF pages 534-538, 543-545, 551-552, and 596.

TRM facts:

- Dedicated IO is implemented as processor-specific CPU CSRs directly connected to the GPIO matrix or IO pads.
- The three CSRs are:
  - `cpu_gpio_oen` at `0x803`
  - `cpu_gpio_in` at `0x804`
  - `cpu_gpio_out` at `0x805`
- The feature list states no latency for driving outputs and two CPU-cycle latency for sensing input values.
- Dedicated IO exposes 8 CPU input/output ports. These map through the GPIO matrix to top-level pads.
- Chapter 9 confirms HP GPIO matrix can route HP peripheral output signals to any GPIO0-GPIO54 pin, and GPIO48-GPIO54 are HP pins controlled by the HP GPIO matrix/IO MUX path.
- `GPIO_FUNCn_OUT_SEL_CFG_REG` selects the routed signal, and `GPIO_FUNCn_OE_SEL` can force output enable from `GPIO_ENABLE/ENABLE1`.

Interpretation:

- Moving the same CPU CSR loop from GPIO7 to GPIO48 changes the pad and matrix destination, not the number of CPU instructions or the CSR read/write dependency chain.
- The 90 MHz estimate assumed a complete SWD read bit could be reduced to roughly four CPU cycles. The TRM does not support that assumption. A read bit has the dedicated input's two-cycle sensing latency plus CSR output writes, CSR input read, data packing, parity, and loop control.
- Therefore the observed GPIO48 result around 29.7 MHz for a clock-only set/clear loop and around 19.3 MHz for read-style loops is consistent with a CPU/CSR instruction-throughput limit, not an LP-vs-HP pad limit.

## Firmware Fixes

- Track the owner CPU core of the SWD dedicated GPIO bundle.
- Refuse to use a ready dedicated bundle from the wrong core.
- Release a bundle on its owner core by using `esp_ipc_call_blocking()` when needed.
- Do not create the default SWD dedicated bundle during `hbprobe_dap_init()` from `app_main`.
- Let the first actual SWD/DAP or vendor benchmark operation initialize the bundle on the executing core.
- Extend `HBPROBE_REQ_DEDIC_IO_BENCH` result data with:
  - current core
  - dedicated owner core
  - GPIO output select values
  - output enable state
  - tested GPIO number
- Add `gpio48-toggle-setclr` mode. This temporarily releases the SWD bundle, creates a one-pin dedicated GPIO bundle on GPIO48, runs the same CSR clock loop, deletes the temporary bundle, then restores default SWD dedicated mode.

## GPIO7 / GPIO48 Results

Build and flash passed on COM23.

Direct EP0 benchmark after reset, without first running OpenOCD:

```text
toggle-setclr        status=0x00000000 bits=131072 cycles=1597486 cycles/bit=12.187 swclk=29.537MHz core=1/1 gpio=7  oe=1/1
toggle-writeall      status=0x00000000 bits=131072 cycles=1343177 cycles/bit=10.247 swclk=35.130MHz core=1/1 gpio=7  oe=1/1
read-setclr          status=0x00000000 bits=131072 cycles=2439006 cycles/bit=18.608 swclk=19.346MHz core=1/1 gpio=7  oe=1/1
read-writeall        status=0x00000000 bits=131072 cycles=2448754 cycles/bit=18.682 swclk=19.269MHz core=1/1 gpio=7  oe=1/1
write-writeall       status=0x00000000 bits=131072 cycles=2151035 cycles/bit=16.411 swclk=21.936MHz core=1/1 gpio=7  oe=1/1
write-setclr-track   status=0x00000000 bits=131072 cycles=2795009 cycles/bit=21.324 swclk=16.882MHz core=1/1 gpio=7  oe=1/1
gpio48-toggle-setclr status=0x00000000 bits=131072 cycles=1589312 cycles/bit=12.125 swclk=29.689MHz core=1/1 gpio=48 oe=1/0
```

GPIO48 waveform capture:

- Capture: `skill/captures/dedic_gpio48_toggle_setclr_ch0_500m_20260615_121308.sr`
- DSView: `skill/captures/dedic_gpio48_toggle_setclr_ch0_500m_20260615_121308.dsl`
- Firmware result: `29.689 MHz`
- Main burst analysis:

```text
rises: 131040
duration: 4414.476 us
period mean: 33.688 ns
period min: 32.000 ns
period max: 46.000 ns
frequency: 29.684 MHz
gap periods above 1.5x nominal: 0
```

## Answer: Does GPIO48 / HP IO Reach 90 MHz?

No, not with this CPU-driven dedicated GPIO CSR loop.

GPIO48 produces the same class of result as GPIO7, around 29 to 35 MHz depending on the exact CSR sequence. This means the measured limit is dominated by CPU dedicated-GPIO CSR instruction cost and serialization, not by the LP/HP pad domain alone.

Changing to a better pad can improve edge quality and analyzer visibility, but the firmware cycle counter and GPIO48 waveform both show that it does not turn this path into a 90 MHz SWCLK engine.

## SWD Speed Root Cause

The current SWD data phase around 7.8 MHz is below the raw dedicated IO limit, but the raw limit is far below the original 90 MHz assumption.

Primary causes:

1. Dedicated GPIO CSR operations are not single-cycle in this measured path.
   - Best clock-only CSR loop is about 10.2 cycles/bit in the current `writeall` mode, around 35 MHz.
   - Read-style loop is about 18.6 cycles/bit, around 19.3 MHz.

2. SWD read data phase does more work per bit than the raw read benchmark.
   - Each bit does clock low, optional delay branch, SWDIO read, clock high, optional delay branch.
   - It also shifts/ORs the bit into `val` and updates parity per bit.
   - The delay variables are volatile and still loaded/tested even when effective delay is zero.

3. SWD write phase does more work per bit than a raw clock loop.
   - It extracts each data bit, conditionally changes SWDIO, tracks SWDIO state, clocks SWCLK, and updates parity.

4. Transfer-level gaps remain outside the bit loops.
   - Request, turnaround, ACK, data, parity, turnaround, and idle are separate C blocks.
   - SWDIO output enable/disable uses dedicated OEN CSR accesses.
   - Trace/bench checks are outside the bit loop, but still add branch pressure and code size.

## Optimization Plan

1. Keep `dedicated_io_benchmark.py` as the ceiling reference.
   - Use GPIO7/CH9 for SWD-relevant tests.
   - Use GPIO48/CH0 only for pad-domain cross-checks.

2. Add dedicated zero-delay variants for the critical SWD phases.
   - When all effective delays are zero, dispatch to macros/functions that contain no volatile delay load and no delay branch.
   - Keep the existing generic path for low-speed calibrated modes.

3. Replace per-bit read parity work.
   - Accumulate the 32-bit value only in the hot loop.
   - Compute parity after the loop using CPU arithmetic such as `__builtin_parity(val)`.
   - This should move the 32-bit read phase closer to the raw `read-setclr` ceiling.

4. Use the currently faster CSR sequence only where it is safe.
   - Current measurement shows whole-register `writeall` clock toggle can reach about 35 MHz.
   - Evaluate whether write-data phases can use precomputed whole-register values instead of set/clear tracking.
   - Do not use this blindly for read phases where SWDIO direction and nRESET state must be preserved.

5. Create a SWD transfer micro-benchmark that reports per-phase cycles.
   - Request
   - Turnaround
   - ACK
   - Read data
   - Read parity
   - Write data
   - Write parity
   - Idle

6. Use LA confirmation for every optimization step.
   - CH8: SWDIO
   - CH9: SWCLK
   - CH0 or CH3: marker
   - Confirm not only average frequency, but also gaps between request, ACK, data, and parity.

## Expected Near-Term Target

With CPU-driven dedicated GPIO only:

- Read data phase target: approach 15 to 19 MHz.
- Write data phase target: approach 16 to 22 MHz.
- Full SWD transfer throughput will be lower because request, ACK, turnaround, parity, idle, and DAP packet overhead remain.

The 90 MHz target is not realistic for this CPU CSR bitbang path based on current measurements. Higher SWD rates would require a peripheral-assisted path, most likely SPI/RMT-like clock generation with carefully handled turnaround and ACK/data sampling.
