# HBProbe Windows + RP2350 gated validation plan - 2026-06-26

## Current Baseline

- Windows/P4 pinmap has been updated for the RP2350 transmitter setup.
- Static wire check passed after moving `D14` from ESP32-P4 `IO45` to `IO48`.
- Current validated mapping:

| Signal | RP2350 GPIO | ESP32-P4 GPIO | Status |
| --- | ---: | ---: | --- |
| D0 | GP0 | IO2 | PASS |
| D1 | GP1 | IO3 | PASS |
| D2 | GP2 | IO4 | PASS |
| D3 | GP3 | IO5 | PASS |
| D4 | GP4 | IO6 | PASS |
| D5 | GP5 | IO20 | PASS |
| D6 | GP6 | IO21 | PASS |
| D7 | GP7 | IO22 | PASS |
| D8 | GP8 | IO23 | PASS |
| D9 | GP9 | IO26 | PASS |
| D10 | GP10 | IO27 | PASS |
| D11 | GP11 | IO32 | PASS |
| D12 | GP12 | IO33 | PASS |
| D13 | GP13 | IO36 | PASS, but IO36 is an ESP32-P4 boot strap pin |
| D14 | GP14 | IO48 | PASS |
| D15 | GP15 | IO46 | PASS |
| CLK | GP22 | IO47 | PASS |

- RP2350 idle/default GPIO state has been changed to input pull-down. This allowed ESP32-P4 flashing through `COM23` again.
- `D13 -> IO36` remains a known boot-strap risk. It is acceptable for the current debug phase only because RP2350 idle input pull-down has been validated. Final hardware/pinmap should avoid ESP32-P4 `GPIO34..GPIO38`.
- Product byte-ring to dual-USB synthetic validation has passed for all-raw direct-copy input.
- Real PARLIO RX and runtime BitScrambler correctness are still not validated on the Windows RP2350 setup.

## Gate Rule

This plan is strictly gated.

After each item is completed, work must stop and the operator must review the result. The next item must not start until the operator explicitly confirms.

Each gate result should record:

- command or firmware build used;
- exact pinmap and frequency;
- pass/fail result;
- artifacts, logs, or JSON output paths;
- observed anomalies;
- explicit operator confirmation before continuing.

## Gate 1: Record Current Hardware And Pinmap State

Goal: Freeze the known-good static wiring baseline before dynamic capture tests.

Tasks:

- Record the flashed P4 firmware state and RP2350 firmware state.
- Record the final Windows pinmap with `D14 -> IO48`.
- Record the static wire-check PASS artifact:
  - `rp2350_to_p4_wire_check_io48.json`
- Record the RP2350 idle input pull-down requirement for P4 flashing.

Exit criteria:

- A report update exists with the final mapping and wire-check result.
- Operator confirms the physical wiring is unchanged.

Manual confirmation required before Gate 2.

## Gate 2: PARLIO Raw Low-Speed Validation

Goal: Verify real `RP2350 TX -> ESP32-P4 PARLIO RX` without BitScrambler or encoder.

Initial test:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz rising 1 --port COM29
python code\hbprobe\tools\hb_la_parlio_raw_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge neg --pattern counter16 --json-output <artifact>.json --raw-output <artifact>.bin
```

Adjust only if required:

- `rx-sample-edge`: `neg` vs `pos`
- RP2350 data-change edge: `rising` vs `falling`

Do not apply byte offset, pair rotation, or compensation.

Exit criteria:

- Raw PARLIO samples decode as continuous `counter16`.
- D13/IO36, D14/IO48, D15/IO46, and CLK/IO47 are included in the decoded result.
- No hidden offset or rotation is used.

Manual confirmation required before Gate 3.

## Gate 3: Standalone BitScrambler Low-Speed Validation

Goal: Verify `PARLIO RX -> BitScrambler` independent of encoder, PSRAM, and USB product streaming.

Tests:

- `static16`
- `counter16` with sample counts: 128, 256, 512, 4096
- optional `walking16` if the first two patterns disagree

Rules:

- No raw byte offset compensation.
- No pair rotation compensation.
- Host must report the first mismatch and sample index.

Exit criteria:

- Either BitScrambler output passes at low speed without compensation, or the failing boundary is reproducible and documented.
- If the old sample-128 failure appears, stop and analyze before changing product code.

Manual confirmation required before Gate 4.

## Gate 4: Pair Pre-Rotate Decision Experiment

Goal: Determine whether the runtime pair pre-rotation from the older PRLE fix is still required.

Experiment:

- Add a temporary build flag or runtime option:
  - normal runtime pre-rotate;
  - no pre-rotate.
- Test both modes with:
  - `static16`;
  - `walking16`;
  - low-speed `counter16`.

Decision matrix:

- If no-rotate passes debug and product PRLE: remove the old pre-rotation.
- If no-rotate passes debug but fails product PRLE: keep pre-rotation and make debug decode/status report the runtime layout explicitly.
- If both modes fail dynamically: continue investigating PARLIO/BitScrambler start order and receive boundaries.

Exit criteria:

- A documented decision exists.
- No production compensation is added without evidence.

Manual confirmation required before Gate 5.

## Gate 5: Frequency Ramp

Goal: Separate functional correctness from signal-integrity and timing margin.

Frequency order:

1. 1 MHz
2. 10 MHz
3. 20 MHz
4. 40 MHz

At each frequency:

- run PARLIO raw validation first;
- run standalone BitScrambler validation second;
- only adjust sampling edge or RP2350 data-change edge if evidence supports it.

Exit criteria:

- Each frequency has a pass/fail artifact.
- Any frequency-specific failure is classified as functional, sampling-edge, or SI/timing related.

Manual confirmation required before Gate 6.

## Gate 6: Product Path With Real RP2350 Input

Goal: Validate the full product chain:

```text
RP2350 TX -> PARLIO RX -> BitScrambler -> encoder -> PSRAM byte ring -> dual USB IN -> PC validation
```

Rules:

- PC side is authoritative for data correctness.
- Device side records timing, bandwidth, counters, and overflow/error status only.
- Do not use fake USB stream or single-endpoint product mode for product validation.

Exit criteria:

- A bounded real-input capture passes host sequence and payload validation.
- No raw/encode/PSRAM/USB overflow is reported.
- Throughput is recorded separately from correctness.

Manual confirmation required before Gate 7.

## Gate 7: Encoder Worst-Case Synthetic Modes

Goal: Extend performance validation beyond all-pair raw direct-copy.

Required synthetic modes:

- `all_raw_direct`
- `mixed_raw_rle`
- `rle_abort_to_raw`
- `checker_by_pair`
- `boundary_mix`

Required metrics:

- raw/RLE mask per frame or per mode;
- per-worker encode avg/max time;
- DMA2D PSRAM avg/max time;
- finalized PSRAM block count;
- split/frame boundary count;
- host-side sequence and payload correctness.

Exit criteria:

- Worst-case encoder behavior is measured separately from the all-raw fast path.
- Any optimization proposal is based on measured bottlenecks.

Manual confirmation required before cleanup or commit.

## Cleanup Gate

Goal: Prevent debug-only paths from polluting product code and future agent context.

Tasks:

- Review newly added debug files, temporary flags, unused branches, unused variables, and host scripts.
- Remove only items that are confirmed not to serve the final product goal.
- Keep debug benches in separately named debug files.
- Do not merge debug bench parameters into formal product validation scripts.

Exit criteria:

- Operator approves each removal.
- Product validation CLI and debug bench CLI remain clearly separated.

## Gate 1 Result - 2026-06-26

Status: completed, awaiting operator confirmation before Gate 2.

Commands and observations:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-status
```

- P4 HBProbe app responded on USB.
- LA state: idle (`state=0`, `active=0`).
- USB open: `usb_open=1`.
- Last LA error: `last_error=0`.
- Product mode baseline state: `bench_mode=7`.
- PSRAM available: `psram_free_bytes=33462728`, `psram_largest_free_block=33030144`.

```powershell
python - <inline serial status reader for COM29>
```

RP2350 status:

```text
running=0 mode=0 edge=0 requested_clk=1000000 actual_clk=1000000 sys_clk=150000000 pio_clkdiv=75 seed=0x00000001 rng=0x00000000 counter=0x0000 burst=65536 loaded=0 sent=0 remaining=0 blocks=0 dma=0 fifo_empty=1
```

Static wire-check artifact:

```text
rp2350_to_p4_wire_check_io48.json
```

Result:

- JSON top-level `pass=true`.
- All 17 lines passed under the current Windows pinmap.
- Final dynamic-test mapping remains:

| Signal | RP2350 GPIO | ESP32-P4 GPIO |
| --- | ---: | ---: |
| D0 | GP0 | IO2 |
| D1 | GP1 | IO3 |
| D2 | GP2 | IO4 |
| D3 | GP3 | IO5 |
| D4 | GP4 | IO6 |
| D5 | GP5 | IO20 |
| D6 | GP6 | IO21 |
| D7 | GP7 | IO22 |
| D8 | GP8 | IO23 |
| D9 | GP9 | IO26 |
| D10 | GP10 | IO27 |
| D11 | GP11 | IO32 |
| D12 | GP12 | IO33 |
| D13 | GP13 | IO36 |
| D14 | GP14 | IO48 |
| D15 | GP15 | IO46 |
| CLK | GP22 | IO47 |

Known caveat:

- `D13 -> IO36` still uses an ESP32-P4 boot strap pin. RP2350 input pull-down idle state currently allows flashing, but this remains a final-pinout risk.

Gate 1 exit criteria:

- Current P4 firmware state recorded: done.
- Current RP2350 firmware state recorded: done.
- Final Windows pinmap with `D14 -> IO48` recorded: done.
- Static wire-check PASS artifact recorded: done.

Manual operator confirmation is required before starting Gate 2.

## Gate 2 Result - 2026-06-26

Status: completed, awaiting operator confirmation before Gate 3.

Hardware and pinmap:

- RP2350 transmitter connected to the Windows ESP32-P4 pinmap recorded in Gate 1.
- P4 RX clock: `IO47`.
- No byte offset, pair rotation, lane remap, or compensation was applied in the raw debug path.

Raw `counter16` edge search:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz rising 1000 --port COM29
python code\hbprobe\tools\hb_la_parlio_raw_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge neg --pattern counter16 --json-output artifacts\gate2\parlio_raw_1mhz_rising_neg.json --raw-output artifacts\gate2\parlio_raw_1mhz_rising_neg.bin
```

- Captured `4096/4096`, overflow `0`, error `0`.
- Failed `counter16`: `bad_edges=128`, `first_bad_edge=0`.
- Failure shape was concentrated at carry boundaries, consistent with sampling near data transition.

```powershell
python code\hbprobe\tools\hb_la_parlio_raw_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --pattern counter16 --json-output artifacts\gate2\parlio_raw_1mhz_rising_pos.json --raw-output artifacts\gate2\parlio_raw_1mhz_rising_pos.bin
```

- Captured `4096/4096`, overflow `0`, error `0`.
- Failed `counter16`: `bad_edges=4049`.

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hb_la_parlio_raw_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge neg --pattern counter16 --json-output artifacts\gate2\parlio_raw_1mhz_falling_neg.json --raw-output artifacts\gate2\parlio_raw_1mhz_falling_neg.bin
```

- Captured `4096/4096`, overflow `0`, error `0`.
- Failed `counter16`: `bad_edges=3998`, `first_bad_edge=17`.

Stable raw `counter16` result:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hb_la_parlio_raw_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --pattern counter16 --json-output artifacts\gate2\parlio_raw_1mhz_falling_pos.json --raw-output artifacts\gate2\parlio_raw_1mhz_falling_pos.bin
```

- Captured `4096/4096`, overflow `0`, error `0`.
- Passed `counter16`: `bad_edges=0`, `first_bad_edge=-1`.
- Transition mask was `0x1fff`; this 4096-sample counter window covered D0..D12 only, so an additional all-lane dynamic pattern was required for D13..D15.

All-lane dynamic coverage:

```powershell
python code\rp2350tb\tools\waveform_hid.py --pattern walking1 --frequency 1MHz --edge falling --loops 1000 --save-bin artifacts\gate2\rp2350_walking1_65536.bin
python code\hbprobe\tools\hb_la_parlio_raw_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --pattern walking16 --json-output artifacts\gate2\parlio_raw_1mhz_falling_pos_walking16.json --raw-output artifacts\gate2\parlio_raw_1mhz_falling_pos_walking16.bin
python code\hbprobe\tools\hb_la_parlio_raw_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --discard-samples 1 --pattern walking16 --json-output artifacts\gate2\parlio_raw_1mhz_falling_pos_walking16_discard1.json --raw-output artifacts\gate2\parlio_raw_1mhz_falling_pos_walking16_discard1.bin
```

- RP2350 waveform mode uploaded `65536` samples and started at `1 MHz`, data-change edge `falling`.
- First walking16 capture:
  - Captured `4096/4096`, overflow `0`, error `0`.
  - Transition mask `0xffff`, proving D0..D15 all toggled in the captured raw PARLIO word stream.
  - `bad_onehot_samples=0`.
  - `bad_step_edges=1`, `first_bad=0`; the only error was the first edge at capture start.
- Repeat with `--discard-samples 1`:
  - Captured `4096/4096`, overflow `0`, error `0`.
  - Transition mask `0xffff`.
  - Passed walking16 steady-state check: `bad_onehot_samples=0`, `bad_step_edges=0`, `first_bad=-1`.

Gate 2 conclusion:

- Correct 1 MHz low-speed sampling combination is:
  - RP2350 data-change edge: `falling`;
  - ESP32-P4 PARLIO RX sample edge: `pos`.
- `counter16` is continuous with no raw byte offset or lane rotation under that edge combination.
- `walking16` confirms D13/IO36, D14/IO48, D15/IO46, and all lower data pins are dynamically present in the raw PARLIO capture.
- The single first-edge duplicate observed in one walking16 run is a capture-start boundary artifact; steady state passes after dropping the first sample. This is not the same as the previous raw byte offset issue and must not be hidden by product-path compensation.

Manual operator confirmation is required before starting Gate 3.

## Gate 3 Result - 2026-06-26

Status: completed with a documented startup/timing anomaly, awaiting operator
confirmation before Gate 4.

Implementation constraints followed:

- Added a new device-side debug bench file:
  - `code/hbprobe/main/hb_la_bs_standalone_debug.c`
- Added a new PC-side debug bench file:
  - `code/hbprobe/tools/hb_la_bs_standalone_debug.py`
- Added only minimal USB/CMake/header dispatch glue:
  - `HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_*` request range `0x74..0x78`
  - standalone info magic `0x4c425344`
- Did not modify `hb_la_input.c`, `hb_la_encoder.c`, or RP2350 firmware for this gate.
- The PC standalone tool was cleaned so it does not control any transmitter.
  RP2350 TX is started separately with existing RP2350 tools.

Build and flash:

```powershell
. G:\esp32-s3\esp-idf\export.ps1; idf.py build
. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

- Build passed.
- Flash to ESP32-P4 `COM23` passed.
- Post-flash LA status responded over USB with `last_error=0`, `state=0`.

Common test setup:

- Windows pinmap from Gate 1.
- RX clock `IO47`.
- RP2350 data-change edge `falling`.
- ESP32-P4 PARLIO sample edge `pos`.
- No byte offset, pair rotation, or host compensation is used for pass/fail.

Static16:

```powershell
python code\rp2350tb\tools\waveform_hid.py --file artifacts\gate3\rp2350_static_0000_65536.bin --frequency 1MHz --edge falling --loops 1000
python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --pattern static16 --static-value 0x0000 --json-output artifacts\gate3\bs_standalone_static16_0000_4096.json --raw-output artifacts\gate3\bs_standalone_static16_0000_4096.bin
```

Result:

- Passed.
- Captured `4096/4096`, overflow `0`, error `0`.
- Map check passed: logical-to-physical identity `0..15`.
- Pattern check passed: `bad_samples=0`.

Counter16 at 1 MHz:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples <N> --rx-sample-edge pos --pattern counter16 --json-output artifacts\gate3\bs_standalone_counter16_<N>.json --raw-output artifacts\gate3\bs_standalone_counter16_<N>.bin
```

Results:

- `N=128`: first run failed:
  - artifact `artifacts\gate3\bs_standalone_counter16_128.json`
  - `bad_samples=127`, `first_bad_sample=1`
  - raw PARLIO debug taken immediately afterward passed for `128/128`, so this was not a wire/PARLIO raw decode failure.
- `N=128`: retry passed:
  - artifact `artifacts\gate3\bs_standalone_counter16_128_retry.json`
  - `bad_samples=0`
- `N=256`: passed:
  - artifact `artifacts\gate3\bs_standalone_counter16_256.json`
  - `bad_samples=0`
- `N=512`: passed:
  - artifact `artifacts\gate3\bs_standalone_counter16_512.json`
  - `bad_samples=0`
- `N=4096`: passed:
  - artifact `artifacts\gate3\bs_standalone_counter16_4096.json`
  - `bad_samples=0`

Counter16 repeatability check:

```powershell
for ($i=0; $i -lt 20; $i++) {
  python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 128 --rx-sample-edge pos --pattern counter16 --json-output artifacts\gate3\bs_standalone_counter16_128_loop_${i}.json --raw-output artifacts\gate3\bs_standalone_counter16_128_loop_${i}.bin
}
```

Result:

- At `1 MHz`, `128`-sample counter16 short windows passed `15/20` and failed `5/20`.
- Failures are reproducible but intermittent.
- Failure artifacts:
  - `artifacts\gate3\bs_standalone_counter16_128_loop_0.json`
  - `artifacts\gate3\bs_standalone_counter16_128_loop_8.json`
  - `artifacts\gate3\bs_standalone_counter16_128_loop_9.json`
  - `artifacts\gate3\bs_standalone_counter16_128_loop_10.json`
  - `artifacts\gate3\bs_standalone_counter16_128_loop_16.json`
- Two failure shapes were observed:
  - capture begins on a 4-byte half-group boundary; offline byte-offset scan can recover some of these with offset `4`, but this is diagnostic only and not a pass condition;
  - mismatch appears at low-byte carry boundaries such as `0xc1ff -> 0xc200` or `0x8cff -> 0x8d00`, where part of the logical word appears to come from an adjacent sample.

Counter16 at 100 kHz:

```powershell
python code\rp2350tb\tools\start_counter16.py 100kHz falling 100 --port COM29
for ($i=0; $i -lt 20; $i++) {
  python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 100000 --samples 128 --rx-sample-edge pos --pattern counter16 --json-output artifacts\gate3\bs_standalone_counter16_100khz_128_loop_${i}.json --raw-output artifacts\gate3\bs_standalone_counter16_100khz_128_loop_${i}.bin
}
```

Result:

- Passed `20/20`.
- This indicates the standalone BitScrambler mapping is functionally correct at lower frequency, and the `1 MHz` short-window anomaly is likely startup phase/timing-margin related rather than a fixed map error.

Walking16:

```powershell
python code\rp2350tb\tools\waveform_hid.py --pattern walking1 --frequency 1MHz --edge falling --loops 1000 --save-bin artifacts\gate3\rp2350_walking1_65536.bin
python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --pattern walking16 --json-output artifacts\gate3\bs_standalone_walking16_4096.json --raw-output artifacts\gate3\bs_standalone_walking16_4096.bin
python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --discard-samples 3 --pattern walking16 --json-output artifacts\gate3\bs_standalone_walking16_4096_discard3.json --raw-output artifacts\gate3\bs_standalone_walking16_4096_discard3.bin
```

Result:

- Without discard: failed at capture start.
- With `--discard-samples 3`: steady state passed with `bad_samples=0`.
- This supports the startup-boundary diagnosis, but discard is diagnostic only and is not a product-path fix.

Gate 3 conclusion:

- Standalone BitScrambler map generation and host decode are correct:
  - static16 passed;
  - counter16 passed at `100 kHz`;
  - counter16 passed at `1 MHz` for `256/512/4096` and for a retried `128` sample capture;
  - walking16 steady state passed after the first few startup samples.
- There is a real `1 MHz` startup anomaly in short captures:
  - intermittent `128`-sample failures;
  - occasional 4-byte half-group start;
  - occasional carry-boundary mixed-sample words.
- Raw PARLIO remains correct at `1 MHz`, so the anomaly is after raw PARLIO and before or inside BitScrambler output packing.
- This is closely related to the older pair-byte pre-rotation issue already documented in product `hb_la_input.c`, but Gate 3 did not modify product input or encoder code.

Gate 4 should explicitly test normal runtime pre-rotate vs no pre-rotate and should also decide whether startup alignment requires a hardware/driver start-order fix, a deliberate initial warmup discard before product framing, or a BitScrambler program change. No product compensation has been added in Gate 3.

Manual operator confirmation is required before starting Gate 4.

## Gate 3.5 Investigation - 2026-06-26

Scope:

- Investigate the standalone BitScrambler startup anomaly before entering Gate 4.
- Read local ESP-IDF driver sources and the ESP32-P4 TRM.
- Do not modify product `hb_la_input.c`, product `hb_la_encoder.c`, or RP2350 code.

Sources checked:

- ESP-IDF PARLIO RX driver:
  - `G:\esp32-s3\esp-idf\components\esp_driver_parlio\src\parlio_rx.c`
  - `G:\esp32-s3\esp-idf\components\esp_driver_parlio\include\driver\parlio_rx.h`
  - `G:\esp32-s3\esp-idf\components\esp_hal_parlio\esp32p4\include\hal\parlio_ll.h`
- ESP-IDF BitScrambler driver:
  - `G:\esp32-s3\esp-idf\components\esp_driver_bitscrambler\src\bitscrambler.c`
  - `G:\esp32-s3\esp-idf\components\esp_hal_dma\esp32p4\include\hal\bitscrambler_ll.h`
  - `G:\esp32-s3\esp-idf\components\soc\esp32p4\register\hw_ver3\soc\bitscrambler_struct.h`
- ESP32-P4 TRM local extraction:
  - PARLIO chapter pages around `2915..2924`
  - BitScrambler chapter pages around `2943..2956` and RX control register pages `2964..2965`

IDF findings:

- `parlio_rx_unit_enable()` treats `.flags.free_clk = 0` as a non-free-running clock path. In that path, it resets the PARLIO RX FIFO and starts RX immediately during enable:
  - `parlio_ll_rx_reset_fifo(...)`
  - `parlio_ll_rx_start(..., true)`
  - RX clock enable
- For `.flags.free_clk = 1`, the driver delays `parlio_ll_rx_start(..., true)` until a receive transaction is mounted and GDMA is started.
- `parlio_rx_soft_delimiter_start_stop()` only writes `rx_sw_en`; it does not mount the DMA transaction and does not guarantee that downstream DMA/BitScrambler output is ready.
- `parlio_rx_unit_receive()` mounts the transaction buffer and starts GDMA. In the free-running path, this is also where the driver starts RX and enables the RX clock.
- The current standalone debug order is:
  - enable/load/reset/start BitScrambler;
  - enable PARLIO RX;
  - start software delimiter;
  - create stop task;
  - call `parlio_rx_unit_receive()`.
- Therefore data acceptance can begin before the receive DMA transaction is mounted, and BitScrambler can be running before the downstream frame boundary is fully established.

TRM findings:

- PARLIO receives data into an asynchronous RX FIFO and then stores data to memory through GDMA.
- PARLIO software enable mode receives only when both `PARL_IO_RX_SW_EN` and `PARL_IO_RX_START` are set, but the TRM states that software enable cannot be aligned exactly with valid data because of clock-domain differences. Validity must be established by the valid clock edge.
- PARLIO async FIFO reset has clock-domain restrictions. FIFO reset synchronization takes two clock cycles across AXI/GDMA and Core clock domains. For non-free-running external clocks, reset/start sequencing must be handled carefully, otherwise transfer state can become unstable.
- The TRM requires `PARL_IO_RX_START` to be stable before external data transfer starts when the clock is not free-running.
- BitScrambler reads input into a 64-bit register and can optionally prefetch the first 64 bits on startup/reset.
- BitScrambler programming procedure starts the BitScrambler by clearing HALT, then starts the DMA transaction. However, in the current PARLIO RX + soft delimiter usage, the external input stream and PARLIO receive gating must also be aligned with the mounted GDMA transaction. The generic BitScrambler procedure alone does not solve the PARLIO RX start boundary.
- BitScrambler halt flushes FIFOs; a FIFO reset and restart are required before a new transaction.

Current root-cause assessment:

- The observed failure is unlikely to be a fixed BitScrambler mapping bug:
  - static16 passes;
  - counter16 passes at `100 kHz`;
  - counter16 usually passes at `1 MHz` except short-window startup cases;
  - walking16 passes after a small startup discard.
- The failure is also not primarily a wire/PARLIO raw decode problem, because raw PARLIO validation passes at `1 MHz`.
- The most likely cause is incorrect standalone start sequencing around PARLIO software enable, PARLIO free-running clock mode, DMA mount, and BitScrambler start/reset.
- The strongest concrete issues are:
  - `.free_clk` is configured as `0` even though the RP2350 burst clock is effectively free-running during the capture window;
  - `parlio_rx_soft_delimiter_start_stop(..., true)` is called before `parlio_rx_unit_receive()`;
  - BitScrambler is started before PARLIO RX transaction/DMA readiness is established;
  - PARLIO async FIFO reset and BitScrambler FIFO reset are both simple pulses at the driver layer, so they do not by themselves guarantee a clean first-sample boundary against an already-running external clock.

Conclusion:

- Do not assume an ESP32-P4 BitScrambler silicon bug at this point.
- Gate 3.5 should first validate a corrected standalone start sequence in the debug-only files.
- Product path changes should wait until the standalone cause is reproduced and fixed.

Proposed next isolated experiment, pending operator confirmation:

- In `hb_la_bs_standalone_debug.c` only:
  - set PARLIO RX `.flags.free_clk = 1`;
  - keep BitScrambler configured, loaded, and reset, but do not start it before the RX transaction is mounted;
  - call `parlio_rx_unit_enable(...)`;
  - call `parlio_rx_unit_receive(...)` to mount buffer and start GDMA;
  - start BitScrambler;
  - then set software delimiter `rx_sw_en = true`.
- Rebuild/flash and rerun only the standalone Gate 3 tests:
  - counter16 `1 MHz`, `128` samples, repeated 20 times;
  - walking16 `1 MHz` without startup discard;
  - optional raw PARLIO spot check if any regression appears.

Manual operator confirmation is required before applying the Gate 3.5 standalone experiment.

## Gate 3.5 Experiment Result - 2026-06-26

Change applied:

- Only `code/hbprobe/main/hb_la_bs_standalone_debug.c` was changed.
- Product `hb_la_input.c`, product `hb_la_encoder.c`, and RP2350 code were not modified.
- PARLIO RX standalone config changed from `.free_clk = 0` to `.free_clk = 1`.
- Standalone start sequence changed from:
  - start BitScrambler;
  - enable PARLIO;
  - enable soft delimiter;
  - mount receive transaction;
- to:
  - configure/load/reset BitScrambler but keep it halted;
  - enable PARLIO;
  - mount receive transaction and start GDMA;
  - start BitScrambler;
  - enable soft delimiter.

Build and flash:

```powershell
. G:\esp32-s3\esp-idf\export.ps1; idf.py build
. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Result:

- Build passed.
- Flash to ESP32-P4 `COM23` passed.

Counter16 short-window repeat:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
for ($i=0; $i -lt 20; $i++) {
  python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 128 --rx-sample-edge pos --pattern counter16 --json-output artifacts\gate3_5\bs_standalone_counter16_128_startfix_loop_${i}.json --raw-output artifacts\gate3_5\bs_standalone_counter16_128_startfix_loop_${i}.bin
}
```

Result:

- Passed `20/20`.
- All 20 JSON files report:
  - `captured_samples=128`;
  - `overflow=0`;
  - `last_error=0`;
  - `map_check.pass=true`;
  - `pattern_check.bad_samples=0`.
- This directly improves the previous Gate 3 result, where the same `1 MHz`, `128`-sample short-window counter16 test passed only `15/20`.

Walking16 without startup discard:

```powershell
python code\rp2350tb\tools\waveform_hid.py --pattern walking1 --frequency 1MHz --edge falling --loops 1000 --save-bin artifacts\gate3_5\rp2350_walking1_65536_startfix.bin
python code\hbprobe\tools\hb_la_bs_standalone_debug.py --pinmap windows --rx-clk-gpio 47 --sample-rate-hz 1000000 --samples 4096 --rx-sample-edge pos --pattern walking16 --json-output artifacts\gate3_5\bs_standalone_walking16_4096_startfix.json --raw-output artifacts\gate3_5\bs_standalone_walking16_4096_startfix.bin
```

Result:

- Passed without `--discard-samples`.
- `captured_samples=4096`, `overflow=0`, `last_error=0`.
- `map_check.pass=true`.
- `pattern_check.bad_samples=0`, `first_bad_sample=-1`.

Gate 3.5 conclusion:

- The startup anomaly was caused by software/driver usage sequencing, not by a fixed BitScrambler mapping error.
- The corrected standalone sequence removes both observed symptoms:
  - short-window `counter16` intermittent startup failures;
  - `walking16` startup failure that previously required discard.
- The evidence now points to this root cause:
  - PARLIO was configured as non-free-running and could start RX at `enable()`;
  - soft delimiter was enabled before the RX DMA transaction was mounted;
  - BitScrambler was started before the PARLIO RX/GDMA boundary was established.
- This fix is still only in the debug standalone path. Product input/encoder code has not yet been changed.

Manual operator confirmation is required before propagating the corrected start-order idea into the product PARLIO RX -> BitScrambler path or before entering Gate 4.

## Product Input Start-Order Propagation - 2026-06-26

Scope:

- Apply the Gate 3.5 start-order fix to the product `PARLIO RX -> BitScrambler` input path.
- Keep encoder logic unchanged.
- Keep RP2350 code unchanged.

Code changed:

- `code/hbprobe/main/hb_la_input.c`

Change details:

- Renamed the product helper conceptually from "start BitScrambler" to "prepare BitScrambler":
  - create RX BitScrambler;
  - enable it;
  - load runtime-generated program;
  - reset it;
  - leave it halted.
- Set PARLIO RX `.flags.free_clk = 1`.
- Changed product input start sequence from:
  - prepare and start BitScrambler;
  - enable PARLIO RX;
  - enable soft delimiter;
  - mount receive transaction;
- to:
  - create PARLIO RX;
  - prepare BitScrambler but keep halted;
  - enable PARLIO RX;
  - call `parlio_rx_unit_receive()` to mount RX DMA;
  - call `bitscrambler_start()`;
  - enable soft delimiter.

Build and flash:

```powershell
. G:\esp32-s3\esp-idf\export.ps1; idf.py build
. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Result:

- Build passed.
- Flash to ESP32-P4 `COM23` passed.
- `python code\hbprobe\tools\hbprobe_bulk.py la-status` after flash reported:
  - `state=0`;
  - `active=0`;
  - `last_error=0`;
  - `usb_open=1`.

Product input debug smoke:

```powershell
python code\rp2350tb\tools\waveform_hid.py --pattern walking1 --frequency 1MHz --edge falling --loops 1000 --save-bin artifacts\gate3_5\rp2350_walking1_65536_product_startfix_3.bin
python code\hbprobe\tools\hbprobe_bulk.py --sample-rate-hz 1000000 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --raw-byte-offset 0 --expected-pattern walking-channel --preview-samples 16 --raw-output artifacts\gate3_5\product_debug_walking16_startfix_walking_channel.raw --decoded-output artifacts\gate3_5\product_debug_walking16_startfix_walking_channel.txt la-debug-reorder
```

Observed:

- Product input debug capture completed:
  - `requested_len=32256`;
  - `captured_len=32256`;
  - `captured=1`;
  - `overflow=0`;
  - `last_error=0`.
- Tool-level `walking-channel` check failed because it assumes sample 0 starts at bit0, while the RP2350 free-running walking source was captured at an arbitrary phase.
- Offline phase-independent walking check over `product_debug_walking16_startfix_walking_channel.txt`:
  - first sample `0x4000`;
  - first `16124` decoded samples are valid one-hot walking and step correctly;
  - final 4 samples are `0x0000`, consistent with debug capture EOF/tailing dummy data rather than startup mixing.

Counter16 product debug smoke:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hbprobe_bulk.py --sample-rate-hz 1000000 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --raw-byte-offset 1 --expected-pattern counter16 --preview-samples 16 --raw-output artifacts\gate3_5\product_debug_counter16_startfix_offset1.raw --decoded-output artifacts\gate3_5\product_debug_counter16_startfix_offset1.txt la-debug-reorder
```

Observed:

- Product input debug capture completed:
  - `requested_len=32256`;
  - `captured_len=32256`;
  - `captured=1`;
  - `overflow=0`;
  - `last_error=0`.
- Existing host tool `expected-pattern counter16` failed because it expects sample 0 to be `0x0000`; the external counter is free-running and starts at an arbitrary value.
- Offline offset scan showed:
  - `raw-byte-offset=0` decodes as step `+4`, not a normal counter sequence;
  - `raw-byte-offset=1` mostly decodes as a normal `+1` counter sequence.
- With `raw-byte-offset=1`, a residual carry-boundary issue remains:
  - local window: `0xfff7 0xfff8 0xfff9 0xfffa 0xfffb 0x3ffc 0x3ffd 0x3ffe 0x3fff 0x0000 0x0001 ...`
  - this is not the Gate 3.5 startup failure; it matches the older product runtime pre-rotation / raw byte offset issue.

Conclusion:

- The Gate 3.5 start-order fix has been propagated into the product input path and the product input debug capture can now complete with no device-side error or overflow.
- The standalone startup anomaly root cause remains fixed by sequencing.
- A separate product-format issue remains:
  - product debug output still needs `raw-byte-offset=1` for counter16 host recovery;
  - carry-boundary mixed/high-bit behavior remains around counter rollover;
  - this points back to the runtime BitScrambler pair pre-rotation / host decode format, not to PARLIO startup sequencing.

Manual operator confirmation is required before changing the product runtime BitScrambler pair pre-rotation or host product debug decode.

## Gate 3.6 Runtime Format Isolation - 2026-06-26

Scope:

- Isolate the residual product runtime format issue without entering encoder, PSRAM, or USB product streaming.
- Do not modify RP2350 code.
- Do not add device-side variant code unless PC-side isolation cannot distinguish the issue.

Retired debug-only PC transform search:

- `code/hbprobe/tools/hb_la_runtime_format_debug.py`
- This section records a temporary Gate 3.6 diagnostic behavior that has been removed from the current tool.
- Historical purpose:
  - capture through the existing product `hb_la_input_debug_start()` path, or analyze an existing raw debug capture;
  - sweep host byte positions inside an 8-byte group;
  - sweep per-group pair-byte rotations;
  - score phase-independent `counter16` and `walking16`;
  - write JSON and decoded CSV artifacts.
- This transform-search behavior must not be reintroduced without explicit operator confirmation.

Counter16 capture:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hb_la_runtime_format_debug.py --capture --sample-rate-hz 1000000 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --pattern counter16 --raw-output artifacts\gate3_5\runtime_format_counter16_capture.raw --json-output artifacts\gate3_5\runtime_format_counter16_capture.json --decoded-output artifacts\gate3_5\runtime_format_counter16_capture_best.csv
```

Result:

- Product debug capture completed:
  - `captured=1`;
  - `captured_len=32256`;
  - `overflow=0`;
  - `last_error=0`.
- Best historical diagnostic transform:
  - natural group start;
  - one-step pair-byte rotation;
  - `bad=0`;
  - `ok=True`.
- Preview after best transform:
  - `0x2b4c 0x2b4d 0x2b4e 0x2b4f 0x2b50 ...`
- This proves the previous `raw-byte-offset=1` observation was a workaround for a pair-byte rotation, not a true raw byte alignment requirement.

Walking16 capture:

```powershell
python code\rp2350tb\tools\waveform_hid.py --pattern walking1 --frequency 1MHz --edge falling --loops 1000 --save-bin artifacts\gate3_5\rp2350_walking1_runtime_format.bin
python code\hbprobe\tools\hb_la_runtime_format_debug.py --capture --sample-rate-hz 1000000 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --pattern walking16 --raw-output artifacts\gate3_5\runtime_format_walking16_capture.raw --json-output artifacts\gate3_5\runtime_format_walking16_capture.json --decoded-output artifacts\gate3_5\runtime_format_walking16_capture_best.csv
```

Result:

- Product debug capture completed:
  - `captured=1`;
  - `captured_len=32256`;
  - `overflow=0`;
  - `last_error=0`.
- Several pair rotations score as valid for walking16 because a one-hot walking stream remains a valid walking stream under pair rotation; only the starting bit changes.
- This makes walking16 useful for lane activity and continuity, but counter16 is the decisive format discriminator.

Current runtime format diagnosis:

- Product `hb_la_input.c` runtime BitScrambler currently pre-rotates pair bytes:
  - output byte 0 contains logical pair 7;
  - output byte 1 contains logical pair 0;
  - output byte 2 contains logical pair 1;
  - and so on.
- The historical analyzer's best transform exactly reversed that pre-rotation:
  - decoded pair 0 reads raw byte 1;
  - decoded pair 1 reads raw byte 2;
  - ...
  - decoded pair 7 reads raw byte 0.
- Therefore the residual issue is not a BitScrambler data corruption or carry-boundary hardware bug.
- It is a pair-byte order contract mismatch between:
  - product runtime BitScrambler output;
  - product debug host decode;
  - and possibly the encoder's expected input byte order.

Decision:

- No new device-side debug variant is needed yet.
- The PC-side isolation proved the historical one-step pair-byte mismatch needed to recover correct counter16.
- The next change should be one of:
  - remove/reverse the runtime BitScrambler pre-rotation in `hb_la_input.c`, if the encoder should consume natural pair order;
  - or update product debug/host decode to apply the documented product pair order, if the encoder already expects the current pre-rotated order.
- This choice affects product data contract, so it requires operator confirmation before code changes.

Manual operator confirmation is required before changing runtime BitScrambler pair order or product host decode pair order.

## Gate 3.6 Corrected Diagnosis - 2026-06-26

The historical one-step pair-rotation analyzer result must not become a product workaround.
It was only a diagnostic transform that exposed the real problem.

Additional code comparison:

- Standalone BitScrambler debug program:
  - `code/hbprobe/main/hb_la_bs_standalone_debug.c`
  - uses `logical_pair = output_pair`;
  - passed `counter16` and `walking16`.
- BitScrambler verify program:
  - `code/hbprobe/main/hb_la_bs_verify.c`
  - uses `logical_pair = output_pair`.
- Product runtime BitScrambler program:
  - `code/hbprobe/main/hb_la_input.c`
  - uses `logical_pair = (output_pair + (HB_LA_PAIR_COUNT - 1U)) & (HB_LA_PAIR_COUNT - 1U)`;
  - this explicitly emits output byte order `pair7, pair0, pair1, ..., pair6`.

Downstream contract:

- Product encoder reads pair layout using the raw byte offset as the logical pair index:
  - `hb_la_load_pair_u64(raw + pair)`;
  - `hb_la_emit_16x4_pair_raw(raw, ..., pair, ...)`;
  - `hb_la_entropy_force_mask(raw, ..., pair)`.
- Product host decode also treats `group_bytes[pair]` as logical pair `pair`.
- Therefore the encoder and host contract is natural pair order:
  - byte 0 = pair0;
  - byte 1 = pair1;
  - ...
  - byte 7 = pair7.

Corrected root cause:

- The residual host recovery behavior through byte-position or pair-rotation adjustment is not an acceptable product decode rule.
- It is not caused by PARLIO RX byte alignment or DMA byte ordering.
- It is caused by the product runtime BitScrambler mux configuration in `hb_la_input.c`, which intentionally pre-rotates pair bytes by one position based on an older workaround.
- After Gate 3.5 fixed the start sequencing, that older pre-rotation is no longer justified and now violates the natural pair-order contract expected by encoder and host decode.

Required product fix, pending operator confirmation:

- Change product runtime BitScrambler generation in `hb_la_input.c` to match standalone/verify:
  - replace the pre-rotated `logical_pair` expression with `logical_pair = output_pair`;
  - remove the stale pre-rotation comment.
- Then rerun:
  - product debug `counter16` using natural BitScrambler output order and the device-reported channel map;
  - product debug `walking16`;
  - next gate product encoder/PSRAM/USB validation.

Manual operator confirmation is required before removing product runtime BitScrambler pre-rotation.

## Product Runtime BitScrambler Pair Order Fix - 2026-06-26

Process correction:

- The one-step pair-rotation host-side transform was diagnostic only.
- It must not be used as a product workaround.
- Future work rule: do not introduce workaround behavior, host-side compensation, hidden offset, byte rotation, pair rotation, or discard-based compensation unless it is explicitly reported and manually confirmed.
- The delayed discovery happened because the analysis did not immediately prioritize the strongest comparison:
  - standalone and verify BitScrambler programs used natural pair order and passed;
  - product runtime BitScrambler was the only path with an extra pair pre-rotation.
- The correct debugging order for similar failures is now:
  - compare the known-good minimal path with the product path;
  - inspect device-side peripheral/program configuration first;
  - treat PC-side transforms as diagnostics only.

Code changed:

- `code/hbprobe/main/hb_la_input.c`

Fix:

- Removed the stale product runtime BitScrambler pair pre-rotation.
- Runtime BitScrambler now matches standalone and verify:

```c
const uint32_t logical_pair = output_pair;
```

- Removed the stale comment claiming the encoder requires one-pair pre-rotation.

Build and flash:

```powershell
. G:\esp32-s3\esp-idf\export.ps1; idf.py build
. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Result:

- Build passed.
- Flash to ESP32-P4 `COM23` passed.

Counter16 natural-order product debug validation:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hb_la_runtime_format_debug.py --capture --sample-rate-hz 1000000 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --pattern counter16 --raw-output artifacts\gate3_5\runtime_format_counter16_noprerotate.raw --json-output artifacts\gate3_5\runtime_format_counter16_noprerotate.json --decoded-output artifacts\gate3_5\runtime_format_counter16_noprerotate.csv
```

Result:

- Product debug capture completed:
  - `captured=1`;
  - `captured_len=32256`;
  - `overflow=0`;
  - `last_error=0`.
- Device-map decode passed:
  - the PC debug tool has no byte-offset or pair-rotation controls;
  - decode uses natural BitScrambler output order plus the device-reported `logical_to_physical[]` map;
  - `bad=0`;
  - `ok=True`.
- Preview:
  - `0x3315 0x3316 0x3317 0x3318 0x3319 ...`

Walking16 natural-order product debug validation:

```powershell
python code\rp2350tb\tools\waveform_hid.py --pattern walking1 --frequency 1MHz --edge falling --loops 1000 --save-bin artifacts\gate3_5\rp2350_walking1_noprerotate.bin
python code\hbprobe\tools\hb_la_runtime_format_debug.py --capture --sample-rate-hz 1000000 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --pattern walking16 --raw-output artifacts\gate3_5\runtime_format_walking16_noprerotate.raw --json-output artifacts\gate3_5\runtime_format_walking16_noprerotate.json --decoded-output artifacts\gate3_5\runtime_format_walking16_noprerotate.csv
```

Result:

- Product debug capture completed:
  - `captured=1`;
  - `captured_len=32256`;
  - `overflow=0`;
  - `last_error=0`.
- Device-map decode passed:
  - the PC debug tool has no byte-offset or pair-rotation controls;
  - decode uses natural BitScrambler output order plus the device-reported `logical_to_physical[]` map;
  - `bad=0`;
  - `ok=True`.
- Preview:
  - `0x0001 0x0002 0x0004 0x0008 0x0010 ... 0x8000`.

Conclusion:

- Product runtime BitScrambler pair order is now corrected.
- The previous `raw-byte-offset=1` and rollover/carry-boundary anomaly are resolved without a workaround.
- Current validated path:
  - RP2350 TX;
  - ESP32-P4 PARLIO RX;
  - product runtime BitScrambler;
  - product input debug capture;
  - PC decode using natural BitScrambler output order and the device-reported channel map.

Manual operator confirmation is required before entering Gate 3.7: dynamic product BitScrambler channel-map validation.

## Gate 3.7 Plan: Dynamic Product BitScrambler Channel-Map Validation

Rationale:

- Product `hb_la_input.c` generates the BitScrambler program dynamically from `hb_la_config_t`.
- Product channel mapping uses:
  - `requested_enabled_mask`;
  - `requested_raw_mask`;
  - `logical_to_physical[]`;
  - `physical_to_logical[]`;
  - padding channels for odd logical counts.
- If this dynamic mapping is wrong, later encoder/PSRAM/USB tests will produce ambiguous failures and encourage incorrect guesses.
- Therefore encoder, PSRAM, and USB validation must wait until dynamic BitScrambler channel-map behavior is verified directly.

Scope:

- Use product `hb_la_input_debug_start()` path only.
- Do not enter encoder, PSRAM, or USB product streaming.
- Do not modify RP2350 code.
- Do not use byte offset, pair rotation, sample discard, or other compensation as a pass condition.
- Do not implement host-side transform search in the current PC debug tool unless it is explicitly reported and manually confirmed first.

Device-side requirement:

- The runtime BitScrambler program must be the same one product capture will use.
- The test must exercise dynamic generation from real `hb_la_config_t`, not a separate fixed standalone program.

PC-side requirement:

- Add or extend a debug-only tool dedicated to channel-map validation.
- It must explicitly configure the product channel map through existing product control requests.
- It must capture product input debug raw data.
- It must decode natural BitScrambler output order only.
- It must read the device-reported channel map and treat it as authoritative.
- It must not expose byte-offset, pair-rotation, sample-discard, or hidden compensation options.
- It must compute expected physical/logical samples from the configured device map.

Required test matrix:

1. Identity full-width map:
   - enabled `0xffff`;
   - raw `0xffff`;
   - logical `0..15 -> physical 0..15`;
   - patterns: `counter16`, `walking16`;
   - expected: natural decode passes with no offset/rotation.
2. Reversed full-width map:
   - enabled `0xffff`;
   - logical `0..15 -> physical 15..0`;
   - patterns: `counter16`, `walking16`;
   - expected: decoded logical words equal physical input remapped through the reversed map.
3. Sparse non-contiguous map:
   - enabled subset such as `{0, 2, 5, 7, 8, 13, 14, 15}`;
   - patterns: `counter16`, `walking16`;
   - expected: enabled logical channels follow their mapped physical pins; disabled/padding logical bits remain zero.
4. Odd logical channel count:
   - enabled odd-count subset;
   - expected: generated padding lane is zero and does not steal or shift the following logical pairs.
5. Raw/mix policy boundary:
   - all raw pairs;
   - mixed raw/mix requested masks if product config supports it at input-map level;
   - expected: runtime BS output order remains natural regardless of later encoder pair policy.

Pass criteria:

- For every case:
  - device capture completes with `captured=1`;
  - `overflow=0`;
  - `last_error=0`;
  - natural BitScrambler output decode with the device channel map passes;
  - no startup discard is needed;
  - no host-side compensation is accepted.
- For `walking16`:
  - all expected enabled physical lanes are observed through their configured logical positions.
- For `counter16`:
  - logical samples match the remapped physical counter sequence across low-byte and high-byte carry boundaries.

Manual operator confirmation is required before implementing or running Gate 3.7.

## PC Debug Tool Cleanup - 2026-06-26

`code/hbprobe/tools/hb_la_runtime_format_debug.py` was changed from a transform-search analyzer into a device-map analyzer:

- Removed the command-line controls that swept host byte positions or pair rotations.
- The tool now always decodes the raw product BitScrambler output in natural order.
- The tool reads `REQ_LA_PRLE_CHANNEL_MAP` from the ESP32-P4 and uses `logical_to_physical[]` / `valid_logical_mask` as the only decode authority.
- The tool explicitly documents that byte skipping, pair rotation, sample discard, and hidden layout compensation are forbidden.

Recheck with existing product debug raw data:

```powershell
python code\hbprobe\tools\hb_la_runtime_format_debug.py --input artifacts\gate3_5\runtime_format_counter16_noprerotate.raw --pattern counter16 --json-output artifacts\gate3_5\runtime_format_counter16_mapdecode_recheck.json --decoded-output artifacts\gate3_5\runtime_format_counter16_mapdecode_recheck.csv
```

Result:

- Device map readback passed:
  - `map_version=3`;
  - `valid_logical=0xffff`;
  - `logical_to_physical=[0, 1, 2, ..., 15]`.
- Counter16 physical-channel validation passed:
  - `bad=0`;
  - `ok=True`.

This cleanup prevents the PC-side tool from accepting layout workarounds as pass conditions. Gate 3.7 should use this rule for all dynamic channel-map tests.

## Gate 3.7 Execution: Dynamic Product BitScrambler Channel-Map Validation - 2026-06-26

Scope kept:

- Product `hb_la_input_debug_start()` path only.
- No encoder, PSRAM, or USB streaming validation.
- No RP2350 code changes.
- No host byte offset, pair rotation, sample discard, or hidden compensation.

PC debug tool added:

- `code/hbprobe/tools/hb_la_channel_map_debug.py`
- Debug-only Gate 3.7 tool.
- Uses existing product control requests:
  - `REQ_LA_PRLE_BENCH_CONFIG` selector `10` for physical enabled mask;
  - selector `11` for physical raw mask;
  - `REQ_LA_PRLE_CHANNEL_MAP` for authoritative device map readback.
- Captures through product input debug raw block.
- Decodes natural BitScrambler output order only.
- Remaps decoded logical samples back to physical channels using the device-reported map.
- Verifies:
  - configured map equals the independently expected map from requested enabled/raw masks;
  - capture-time map still equals expected map;
  - invalid/padding logical lanes are zero;
  - `counter16` / `walking16` match the physical input pattern under the enabled-channel mask.

Important finding:

- The first `sparse-odd` counter run failed with:
  - `configured_map_ok=True`;
  - `capture_map_ok=True`;
  - `pattern_bad=0`;
  - `invalid_logical_bad=15996`.
- Root cause:
  - product `hb_la_input.c` runtime BitScrambler generation treated `logical_to_physical[lane] == 0xff` as `physical = logical_ch`;
  - padding and unused logical lanes therefore sampled real physical inputs instead of zero.
- Fix:
  - in `hb_la_input.c`, padding/unused logical lanes now map to `HB_LA_PRLE_BS_IN_LOW`.
  - This is a product input fix, not a PC-side workaround.

Build and flash:

```powershell
. G:\esp32-s3\esp-idf\export.ps1; idf.py build
. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Result:

- Build passed.
- Flash to ESP32-P4 `COM23` passed.

Validated test matrix after the fix:

| Case | Enabled mask | Raw mask | Expected map property | counter16 | walking16 |
| --- | ---: | ---: | --- | --- | --- |
| `identity-full` | `0xffff` | `0x0000` | logical `0..15 -> physical 0..15` | pass | pass |
| `all-raw-full` | `0xffff` | `0xffff` | all pairs raw, natural logical order | pass | pass |
| `raw-high-mix-low` | `0xffff` | `0xff00` | logical `0..7 -> physical 8..15`, then `0..7` | pass | pass |
| `sparse-even` | `0xc3a5` | `0x8001` | 8 valid logical lanes, no padding | pass | pass |
| `sparse-odd` | `0xc1a5` | `0x8021` | 7 valid logical lanes plus one zero padding lane | pass | pass |

Representative pass output:

- `sparse-odd counter16`:
  - `active=8`;
  - `valid=0x00f7`;
  - `padding=0x0008`;
  - `raw_pairs=0x03`;
  - `logical_to_physical=[0, 5, 15, 255, 2, 7, 8, 14, 255, ...]`;
  - `configured_map_ok=True`;
  - `capture_map_ok=True`;
  - `pattern_bad=0`;
  - `invalid_logical_bad=0`;
  - `ok=True`.
- `raw-high-mix-low counter16`:
  - `logical_to_physical=[8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7]`;
  - `pattern_bad=0`;
  - `invalid_logical_bad=0`;
  - `ok=True`.

Artifacts:

- `artifacts/gate3_7/channel_map_after_lowfix_*_{counter16,walking16}.json`
- `artifacts/gate3_7/channel_map_after_lowfix_*_{counter16,walking16}.raw`
- `artifacts/gate3_7/channel_map_after_lowfix_*_{counter16,walking16}.csv`

Operational note:

- USB control-transfer tests must be run serially against the P4.
- A parallel attempt caused libusb `Access denied` on competing processes; the successful validation runs were all serialized.

Gate 3.7 conclusion:

- Dynamic product BitScrambler channel-map generation is now validated for full, all-raw, raw/mix reordered, sparse even, and sparse odd/padding cases.
- PC-side decode uses only the device-reported channel map.
- Padding/unused logical outputs are now zero.
- Manual operator confirmation is required before entering the next gate.

## Gate 4 Plan: Low-Speed Product Integration Validation - 2026-06-26

Goal:

Validate the real low-speed product chain:

```text
RP2350 TX -> ESP32-P4 PARLIO RX -> BitScrambler -> encoder -> PSRAM byte ring -> dual USB IN -> PC validation
```

Gate 4 replaces the older pair pre-rotate decision gate. Pair order and dynamic channel-map behavior were resolved in Gate 3.6 and Gate 3.7.

Rules:

- Use formal product path only.
- Use real RP2350 input.
- PC side is authoritative for data correctness.
- Device side is used for timing, bandwidth, counters, and overflow/error status only.
- Use dual USB IN endpoints with asynchronous PC receive.
- Do not use fake USB stream.
- Do not accept single-endpoint mode as a product pass condition.
- Do not use byte offset, pair rotation, sample discard, or hidden compensation.
- Decode PRLE data only according to the device-reported channel map.
- Keep product validation tooling separate from debug bench tooling.

Implementation item:

1. Add a narrow final-product PC validation script:
   - path: `code/hbprobe/tools/hb_la_product_validate.py`;
   - purpose: only final product validation, not debug/bench exploration;
   - internally use the existing product capture control/decode helpers;
   - force `la-product-capture`;
   - force `--stream-usb`;
   - force `--stream-ep-count 2`;
   - force `--prle-async-stream`;
   - force host continuity/data validation;
   - reject or omit fake USB and single EP controls.

Execution items:

2. Product smoke at `1 MHz`, `counter16`, identity/full map:
   - bounded target bytes;
   - dual EP async stream;
   - host PRLE decode and counter continuity validation.
3. Product smoke at `1 MHz`, `counter16`, sparse odd map:
   - validates product encoder/USB path with dynamic channel map and padding lane.
4. Product smoke at `1 MHz`, `walking16`, identity/full map:
   - validates single-lane activity through full product path.
5. Record device metrics:
   - raw bytes observed;
   - encoded bytes written;
   - PSRAM block count;
   - encoder avg/max time;
   - USB stream submitted/completed bytes;
   - async per-EP receive counts;
   - overflow/error counters.

Pass criteria:

- Product capture completes.
- Host stream has no bad headers, sequence errors, missing blocks, duplicate blocks, or invalid payload lengths.
- Host PRLE decode succeeds using the device channel map.
- Host continuity/pattern validation passes.
- Device reports no raw, encoder, PSRAM, or USB overflow.
- Both USB IN endpoints receive data in the dual-EP async run.
- Throughput is recorded, but throughput is not the pass/fail criterion for this low-speed gate.

Manual operator confirmation is required after each execution item before moving to the next item.

### Gate 4 Item 1 Result - Product Validation Script

Added:

- `code/hbprobe/tools/hb_la_product_validate.py`

Purpose:

- Final product validation wrapper only.
- It runs the formal product capture path:

```text
RP2350 TX -> PARLIO RX -> BitScrambler -> encoder -> PSRAM byte ring -> dual USB IN -> PC PRLE validation
```

Controls deliberately not exposed:

- fake USB stream;
- single-endpoint product pass mode;
- debug raw decode;
- byte offset;
- pair rotation;
- discard-based compensation.

Fixed internal product settings:

- `la-product-capture`;
- `--stream-usb`;
- `--stream-ep-count 2`;
- `--prle-async-stream`;
- `--validate-prle-continuity`;
- `--counter-mask auto`, resolved from the device channel map.

Script checks:

```powershell
python -m py_compile code\hbprobe\tools\hb_la_product_validate.py
python code\hbprobe\tools\hb_la_product_validate.py --help
```

Result:

- Syntax check passed.
- CLI help confirms no fake/single/offset/rotate/discard controls are exposed.

Manual operator confirmation is required before Gate 4 Item 2: `1 MHz` `counter16` identity/full-map product smoke.

### Gate 4 Item 2 Investigation - 2026-06-26

Target:

- `1 MHz` RP2350 `counter16`
- identity/full channel map
- real product path
- dual EP async USB receive
- host PRLE continuity validation

Findings and fixes:

1. The first `la-product-capture` implementation was not actually starting the
   real product input path.
   - PC tool route called `la_parlio_rle_psram_bench()`.
   - That function used `HBPROBE_REQ_LA_PRLE_BENCH_START`.
   - Firmware maps that request to `hbprobe_la_synthetic_start()`, which feeds a
     fixed pseudo-random raw block to the encoder.
   - Artifact symptom: all 33 PRLE frame payload hashes were identical.
   - Fix: product capture now sets `product_start=True` and calls
     `REQ_LA_START`/`ctrl_la_start()`; bench/debug commands still use the bench
     start request.

2. Device status could retain stale synthetic input stats after reset.
   - `s_synthetic_stats.direct_completed_blocks != 0` caused status to report
     old synthetic `bytes_observed` and block counters during a later product
     run.
   - Fix: product start and LA reset now clear `s_synthetic_stats` and
     `s_synthetic_active`.
   - Build and flash passed after this firmware change.

3. PC async receive with multiple outstanding transfers per endpoint corrupted
   host reassembly on Windows.
   - Device side reported complete stream:
     - `prle_seq_ready_count=6`, `0..5`, no missing/errors/duplicates;
     - `prle_seq_submit_count=6`, `0..5`, no missing/errors/duplicates;
     - `prle_seq_complete_count=6`, `0..5`, no missing/errors/duplicates.
   - Host side with async depth 8 saw missing blocks and resync:
     - examples: host missing sequence `1` and `4`;
     - `bad_headers=3`;
     - `resync_bytes=25686`.
   - Fixes in the PC tool:
     - async reader now drains/reassembles during capture instead of deferring
       all parsing until close/cancel;
     - product validation wrapper default `--async-depth` is now `1`.
   - With `async_depth=1`, host received all device blocks:
     - `reads=6`, `blocks=6`;
     - `missing_sequences=0`;
     - `bad_headers=0`;
     - `invalid_payload_lengths=0`;
     - both endpoints were used (`0x85` and `0x86`).

Remaining failure:

- USB transport and PRLE block sequencing are now intact at this gate.
- Host continuity still fails because decoded samples are a deterministic
  2-bit rotated counter, not a normal `counter16`.
- Observed first samples:

```text
0x519d, 0x919d, 0xd19d, 0x119e,
0x519e, 0x919e, 0xd19e, 0x119f, ...
```

- Applying `rol16(sample, 2)` gives a clean `+1` counter:

```text
0x4675, 0x4676, 0x4677, 0x4678, ...
```

- This is not accepted as a PC-side compensation.
- This is also not attributed to the older RP2350 `high14` / `TXD2..TXD15`
  note. That note is unrelated to this Gate 4 failure because previous physical
  wire tests, PARLIO raw validation, standalone BitScrambler validation, and
  dynamic product BitScrambler channel-map validation had already passed on the
  current wiring.
- The correct current statement is:

```text
product PRLE decoded stream currently behaves as observed = ror16(counter16, 2)
```

- Offline inspection of
  `artifacts/gate4/hb_item2_counter16_identity_1mhz_asyncdepth1.prle` shows the
  rotation is already present in the PRLE pair payload bytes:
  - the expanded payload for all 8 pairs matches theoretical
    `ror16(counter16, 2)` pair bytes with `0/32256` mismatching group bytes;
  - the same payload has large mismatch against a normal `counter16`
    interpretation;
  - the failure is equivalent to one-pair circular rotation:
    actual pair0 is normal pair1, actual pair1 is normal pair2, ...,
    actual pair7 is normal pair0.
- Therefore this artifact does not show a PC mixed-PRLE decode bug. It shows
  the encoder/PSRAM/USB stream received pair-rotated raw bytes, or the firmware
  that produced the artifact still used the older product runtime BitScrambler
  pair pre-rotation.
- Current source has already been changed to `logical_pair = output_pair`, and
  the artifact timestamp is later than that source edit. This creates a
  firmware/path consistency question that must be checked directly on board:
  confirm that the flashed firmware is the current source and that product
  start is not reusing an old BitScrambler program/path.

Current Gate 4 Item 2 status:

- Not passed.
- Product path start is fixed.
- Device synthetic-state pollution is fixed.
- PC async receive has a reliable low-speed validation setting
  (`async_depth=1`).
- The blocker is now deterministic one-pair rotation in the product PRLE payload
  despite previous PARLIO/BitScrambler debug gates passing.

Artifacts:

- `artifacts/gate4/hb_item2_counter16_identity_1mhz_asyncdepth1.prle`
- `artifacts/gate4/item2_counter16_identity_1mhz_asyncdepth1.summary.json`
- `artifacts/gate4/hb_item2_counter16_identity_1mhz_diagnostic_summary.prle`
- `artifacts/gate4/item2_counter16_identity_1mhz_diagnostic_summary.summary.json`

Required manual decision before continuing:

- Re-run a minimal current-firmware product capture and a product input-debug
  capture back-to-back under the same RP2350 `counter16` stream.
- If input-debug remains natural but product PRLE is pair-rotated, inspect
  product start/build/flash consistency and BitScrambler program lifetime before
  changing encoder or PC decode.
- Do not add PC-side byte offset, pair rotation, bit rotation, or sample discard
  compensation.

### Gate 4 Item 2 Current-Firmware Back-To-Back Check - 2026-06-26

Purpose:

- Eliminate stale-firmware ambiguity after the product PRLE artifact showed the
  old one-pair rotation shape even though current source uses
  `logical_pair = output_pair`.
- Compare current-firmware product input-debug output against current-firmware
  full product PRLE output under the same `1 MHz` RP2350 `counter16` stream.

Build and flash:

```powershell
. G:\esp32-s3\esp-idf\export.ps1; idf.py build
. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Result:

- Build passed.
- Flash to ESP32-P4 `COM23` passed.

Product input-debug capture:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hb_la_runtime_format_debug.py --capture --sample-rate-hz 1000000 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --pattern counter16 --raw-output artifacts\gate4\currentfw_input_debug_counter16.raw --json-output artifacts\gate4\currentfw_input_debug_counter16.json --decoded-output artifacts\gate4\currentfw_input_debug_counter16.csv
```

Result:

- Product runtime BitScrambler input-debug capture passed:
  - `captured_len=32256`;
  - `overflow=0`;
  - `last_error=0`;
  - `valid_logical=0xffff`;
  - `logical_to_physical=[0, 1, ..., 15]`;
  - `pattern bad=0`, `ok=True`.
- Preview was a natural counter:

```text
0x1cac, 0x1cad, 0x1cae, 0x1caf,
0x1cb0, 0x1cb1, 0x1cb2, 0x1cb3, ...
```

Product PRLE capture:

```powershell
python code\rp2350tb\tools\start_counter16.py 1MHz falling 1000 --port COM29
python code\hbprobe\tools\hb_la_product_validate.py --sample-rate-hz 1000000 --target-bytes 0x100000 --seconds 1.0 --rx-clock external --rx-clk-gpio 47 --rx-sample-edge pos --counter-kind counter16 --async-depth 1 --output-dir artifacts\gate4 --name currentfw_product_counter16_identity_1mhz_asyncdepth1
```

Result:

- Device product path remained clean:
  - `direct_origin_valid=1`;
  - `direct_origin_offset=0`;
  - `direct_completed_blocks=33`;
  - `direct_encoded_blocks=33`;
  - `raw_overflow=0`;
  - `encode_overflow=0`;
  - `psram_overflow=0`;
  - `usb_stream_submit_count=6`;
  - `usb_stream_complete_count=6`;
  - device ready/submit/complete sequence diagnostics reported no missing,
    duplicate, or error sequences.
- Host async transport was not clean in this run:
  - `bad_headers=1`;
  - `missing_sequences=1`;
  - missing sequence example: `4`;
  - `resync_bytes=230`.
- This host transport issue is separate from the pair-order finding below,
  because block 0 and frame 0 are still available for offline PRLE payload
  inspection.

Offline PRLE payload inspection:

- Artifact:
  - `artifacts/gate4/hb_currentfw_product_counter16_identity_1mhz_asyncdepth1.prle`
- First decoded PRLE samples:

```text
0xbf41, 0xff41, 0x3f42, 0x7f42,
0xbf42, 0xff42, 0x3f43, 0x7f43, ...
```

- Applying `rol16(sample, 2)` gives a natural counter:

```text
0xfd06, 0xfd07, 0xfd08, 0xfd09,
0xfd0a, 0xfd0b, 0xfd0c, 0xfd0d, ...
```

- Expanded frame-0 pair payload comparison:
  - normal `counter16`: `27040/32256` group-byte mismatches;
  - `ror16(counter16, 2)`: `0/32256` group-byte mismatches.
- Therefore current firmware still has this split behavior:
  - product input-debug first raw block is natural;
  - product PRLE block submitted to encoder is one-pair rotated.

Current narrowed hypothesis:

- The BitScrambler map itself is not the failing boundary in this check.
- The failing boundary is after product input-debug's first-block view and
  before or at product encoder submission from the PARLIO/BitScrambler byte
  ring.
- The product path submits raw blocks after warmup from a circular zero-copy
  receive ring. The existing debug capture only validates the first raw block.
  The PRLE result is consistent with the encoder seeing a raw block whose
  group-major data begins at byte offset `+1`, which appears as a one-pair
  circular rotation.
- No PC-side compensation has been added.

Required manual confirmation before next action:

- Add a debug-only multi-block product input capture/check so the PC can inspect
  several consecutive raw blocks from the same product PARLIO/BitScrambler ring.
- The check should determine whether block 0 is natural while later block
  boundaries become byte-offset `+1`, matching the product PRLE encoder input.
- Keep this in debug-only tooling; do not change product PC decode or add
  offset/rotation compensation.
