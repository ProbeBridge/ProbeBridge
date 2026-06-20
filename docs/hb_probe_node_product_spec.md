# HB Probe Node Product Spec

Status: living product definition  
Last updated: 2026-06-21

This document is the stable reference for HB Probe Node product targets and
specification decisions. One-off benchmark reports should link here instead of
redefining the product goal.

## Product Name

Public product name:

```text
HB Probe Node
```

Short name:

```text
HBPN
```

Public meaning:

```text
HB = High Bandwidth
Probe = debug/capture probe
Node = extensible debug, logic-analysis, protocol-capture, and bridge node
```

Internal note: `HB` also maps to family initials. Public-facing materials should
use `High Bandwidth`.

## Product Line

| Product | Positioning | Hardware direction |
| --- | --- | --- |
| HB Probe Node / HBPN Basic | Basic product | ESP32-P4 + RP2350 front-end connected over GP-SPI2 QSPI/OSPI |
| HBPN+ | Plus product | ESP32-P4 + PH1P35MDG324/PH1P35MHG324 front-end with SiP DDR RAM |
| HBPN Pro | Pro product | USB 3.0 data plane and/or stronger FPGA/deeper capture architecture |

This document focuses on the current HBPN Basic product unless explicitly stated
otherwise.

## Basic Architecture

HBPN Basic is no longer defined as a P4-only product. The target architecture is:

```text
ESP32-P4
<-> GP-SPI2 QSPI/OSPI link
<-> RP2350
<-> PIO timing front-end
```

RP2350 responsibilities:

- Implement QSPI/OSPI slave using PIO for the P4 data-plane link.
- Implement high-speed SWD timing paths in the 30-75 MHz class where feasible.
- Implement other variable-rate timing connections where PIO is a better fit
  than P4 GPIO/SPI/RMT.
- Offload tight edge/turnaround/timing generation from the ESP32-P4 when that
  improves determinism or frees P4 CPU time for USB, LA, and bridge work.

ESP32-P4 responsibilities:

- USB HS device stack.
- CMSIS-DAP command handling and host-facing protocol.
- High-level bridge control.
- LA capture governor, PSRAM storage, PRLE/raw-buffer management, and PC data
  readout.
- Coordination of the RP2350 front-end over GP-SPI2 QSPI/OSPI.

The Basic product should still preserve the current P4 LA path as the active
prototype path until the RP2350 front-end firmware and link protocol are ready.

## Plus Architecture

HBPN+ target front-end candidates:

```text
PH1P35MDG324
PH1P35MHG324
```

HBPN+ uses the PH1P35M device as the SWD/LA/bridge front-end and uses its SiP
DDR RAM for deeper capture and higher sampling frequency.

Expected Plus responsibilities:

- LA front-end sampling and buffering.
- SWD/JTAG/bridge timing generation where hard real-time behavior is required.
- Higher-rate or deeper LA capture than the Basic product.
- Use SiP DDR RAM as the primary high-depth sample store before USB readout.

ESP32-P4 remains the USB HS control/data bridge and product coordinator.

## Basic Product Goals

HBPN Basic should provide:

- CMSIS-DAP compatible debug probe functions.
- Fast SWD/JTAG/SWO support on the ESP32-P4 path.
- USB bridge functions for protocols such as SPI/I2C/UART/GPIO where practical.
- 16-channel logic analyzer capture on the ESP32-P4 PARLIO/BitScrambler path.
- Product behavior that preserves captured samples first, and treats USB HS as
  a drain path rather than the only success condition.

The core LA goal is:

```text
16ch LA capture
-> entropy-selected PRLE or raw-buffer path
-> PSRAM capture storage
-> USB readout during or after capture
-> PC-side decode/export/trigger-window handling
```

## LA Product Entry

The user-facing LA entry is:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture ...
```

`la-capture` must use the product capture governor by default.

The old normal streaming path:

```text
PARLIO -> raw ring -> encode task -> comp ring -> USB aggregate
```

is legacy/debug only and must require an explicit diagnostic option such as:

```bash
--legacy-streaming
```

High-rate users should not accidentally enter the legacy path.

## LA Capture Result Classes

All LA product paths should report one of these result classes:

| Result | Meaning | Product interpretation |
| --- | --- | --- |
| `streaming_live` | USB drain kept up during capture | success |
| `bounded_complete` | requested target length was captured before storage filled | success |
| `bounded_full` | PSRAM capture storage filled and capture stopped cleanly before overwrite | success up to saved depth |
| `capture_overflow` | front-end, encoder, PSRAM writer, or USB transfer failed and data is incomplete | failure |

`bounded_full` is not a capture failure. It means the waveform or requested
duration exceeded the available capture depth, but the saved sample window is
valid.

User-facing failure classification:

| Class | Counters/events | User guidance |
| --- | --- | --- |
| Configuration exceeds realtime processing | `raw_overflow`, `encode_overflow`, direct block overwrite risk | Lower sample rate, disable channels/pairs, or force more pairs to RAW |
| Normal bounded completion | target reached, post-trigger window reached, PSRAM capture storage full | Capture is valid up to saved depth; upload/readout continues after sampling stops |
| Internal/device error | PARLIO/BitScrambler/DMA/cache/descriptor errors, `edata` out of expected range, USB control/readback error | Save logs and retry/report firmware version and error code |

PSRAM full and USB backlog are not user-configuration failures in bounded
capture mode. They stop or delay capture/readout without silently dropping
already saved samples.

## LA Capture Governor

The product governor chooses between two main LA storage paths.

### Low-Entropy Path: PRLE PSRAM

Use when entropy probe or live policy indicates PRLE is useful.

Current path:

```text
PARLIO RX
-> BitScrambler 16ch/4-sample group-major layout
-> direct internal block capture
-> two-worker block PRLE encoder
-> fixed PSRAM blocks
-> two LA EP IN USB stream/drain
```

Current product default:

```text
PRLE PSRAM ring >= 30 MiB
```

Current PC-side constant:

```python
LA_PRLE_PRODUCT_PSRAM_BYTES = 30 * 1024 * 1024
```

If USB cannot drain as fast as capture produces completed blocks, firmware must
preserve data in PSRAM. When the PSRAM block ring approaches full, firmware must
stop capture cleanly, report `bounded_full`, and continue uploading finalized
blocks.

### PRLE Physical Channel Policy And Fixed Encoder Pairs

The product UI and input connector are always physical-channel based. D0..D15 in
HBView must correspond one-to-one to the LA input pins; users must not be asked
to rewire signals or mentally remap channels to improve compression.

The ESP32-P4 PRLE encoder algorithm is fixed around the current BitScrambler
16ch/4s pair-lane output. It must not dynamically repack arbitrary physical
channels into new encoder pairs. PC/HBView owns the fixed BitScrambler lane to
physical D-channel mapping and must restore samples to D0..D15 before presenting
data to protocol decoders.

Product-visible PRLE policy is configured per physical channel:

| Mode | Meaning | CPU behavior | Typical use |
| --- | --- | --- | --- |
| `MIX` | Entropy-guided RAW/RLE | The containing fixed pair may run the existing entropy precheck; low-entropy pairs use pair-u64 RLE, high-entropy or aborted pairs use RAW | Default |
| `RAW` | Force raw for this physical channel | The host governor forces the containing fixed encoder pair to RAW. If one channel in a pair is forced RAW, its pair mate is also carried RAW. | High-entropy data, clocks, random buses, or when reducing encoder CPU load |

For compatibility and diagnostics, CLI tools may still expose pair-level
`RAW`/`MIX` controls, but product UI should prefer per-physical-channel RAW
toggles. Pair policy in status/summary refers to the fixed encoder pairs.

The current pair modes are:

| Mode | Meaning | CPU behavior | Typical use |
| --- | --- | --- | --- |
| `MIX` | Entropy-guided RAW/RLE | Run the existing entropy precheck; low-entropy pairs use pair-u64 RLE, high-entropy or aborted pairs use RAW | Default |
| `RAW` | Force raw for this pair | Skip entropy/RLE for the pair and emit RAW directly | High-entropy data, clocks, random buses, or when reducing encoder CPU load |

There is no product-visible `RLE only` mode. RLE-only is not cheaper than
`MIX`; it removes the high-entropy skip path and can increase worst-case CPU
time. Existing force-RLE controls are benchmark/diagnostic only.

Active channel count is interpreted at pair granularity:

| Active channels | Active pairs | 40 MSps raw-equivalent input |
| ---: | ---: | ---: |
| 16 | 8 | 80 MB/s |
| 14 | 7 | 70 MB/s |
| 12 | 6 | 60 MB/s |
| 10 | 5 | 50 MB/s |
| 8 | 4 | 40 MB/s |

Product expectation:

- 16ch at 40 MSps defaults to PRLE RAW for all active pairs. It is not a
  default mixed PRLE streaming configuration.
- Default `MIX` is enabled only where the measured encoder path has margin.
  Current P4-only product default allows MIX when:

```text
sample_rate_hz <= 20 MHz
and sample_rate_hz * active_channels <= 240,000,000 channel-samples/s
```

- Outside that default-safe region, the host governor forces active pairs to
  `RAW` unless the user explicitly overrides pair policy.
- User/PC tooling may still allow per-pair `RAW`/`MIX` overrides for diagnostics
  or known sparse signals. If capture cannot keep up, the product guidance is to
  lower sample rate, disable channels/pairs, or force more pairs to `RAW`.
- 40 MSps explicit-MIX testing is pattern-dependent. `counter16` can complete
  bounded 16ch capture, but the adversarial `advmix16` short-run pattern shows
  that 14/15/16ch MIX can overflow on longer captures. Treat 10ch / 5 MIX
  pairs as the conservative 40 MSps recommendation and 12ch / 6 MIX pairs as
  user opt-in/low-margin. 14ch / 7 MIX pairs and above should default to RAW
  unless the user explicitly accepts a bounded-capture failure risk or forces
  more pairs to RAW.
- PC UI/driver should expose physical-channel RAW toggles. It may show logical
  fixed-pair diagnostics for developers, but protocol decoders must always receive
  physical D-channel order.

### Explicit Diagnostic/Fallback Path: Direct Raw Buffer

The direct raw-buffer path remains useful for diagnostics and bounded raw-burst
experiments, but the default product governor should first keep high-entropy
captures inside the PRLE raw/mix container by forcing RAW pairs.

Current path:

```text
PARLIO RX
-> BitScrambler
-> direct PSRAM raw-buffer capture
-> stop by target bytes, trigger rule, or safe buffer limit
-> optional readback/export after stop
```

The high-entropy path does not promise indefinite USB realtime streaming.
Product behavior is bounded raw capture with explicit capture-depth reporting.

## Default LA Capacity Model

For 16-channel capture, raw byte rate is:

```text
raw_bytes_per_second = sample_rate_hz * 2
```

Raw-equivalent depth for 30 MiB:

| Sample rate | Raw input rate | Raw-equivalent depth |
| ---: | ---: | ---: |
| 5 MHz | 10 MB/s | about 3.15 s |
| 20 MHz | 40 MB/s | about 0.79 s |
| 40 MHz | 80 MB/s | about 0.39 s |

Useful PRLE compression extends practical depth. High-entropy input reduces to
raw-buffer bounded depth.

## LA Input Reliability Qualification

40 MHz counter/gray continuity testing is an input-front-end reliability
qualification item, not the primary software functional-path acceptance test.

Functional PRLE/raw-buffer path validation checks:

- PARLIO/BitScrambler starts and runs without driver errors.
- Encoder/raw-buffer storage reports no raw/encode/PSRAM overflow for the
  selected product mode.
- PRLE block sequence is complete after PC-side two-EP sorting.
- USB readout has no invalid headers, missing blocks, or duplicate blocks.
- Captured data is preserved up to the reported bounded depth or stop reason.

Input reliability qualification checks:

- Counter/gray sample continuity at the requested input frequency.
- Channel-to-pin ordering and lane mapping.
- Sampling edge margin versus the external source.
- Drive strength, ringing, crosstalk, ground return, and wiring/PCB SI margin.
- Frequency/channel-count derating on the development-board jumper setup.

For the current development boards, 40 MHz continuity failures with PRLE block
sequence intact should be reported as `input_reliability_unqualified` unless
there is evidence of firmware overflow or USB/PSRAM data loss. The jumper-wire
setup is acceptable for software path validation, but it is not a product
acceptance fixture for 40 MHz digital input reliability.

Product-board qualification should use a controlled fixture:

- short and repeatable signal/ground routing,
- known registered counter/gray source,
- drive-strength and edge-rate sweep,
- channel subset sweep,
- binary counter and gray-code cases,
- external LA cross-check when needed.

HBView and CLI reports should therefore separate:

```text
capture path result: streaming_live / bounded_complete / bounded_full / capture_overflow
input reliability result: untested / pass / fail / unqualified_fixture
```

## Trigger Model

Current direction:

- Product trigger is PC-side sample search over captured data. It must support
  any LA channel without consuming ESP32-P4 CPU for waveform scanning.
- Firmware may provide an optional coarse GPIO trigger timestamp/byte snapshot
  for experiments or latency measurement, but this is not the primary product
  trigger mechanism.
- PC driver performs edge search and pre/post window extraction after raw-buffer
  or PRLE readout.
- Final product should expose pre/post trigger window semantics at PC/HBView
  level.

Do not require sample-accurate trigger in firmware before the PRLE/raw-buffer
storage path is stable.

## Data Export

Product-facing PC tooling should support:

- PRLE block stream readout.
- Raw-buffer readback.
- Block sequence sorting and duplicate/loss detection.
- Conversion to sigrok `.sr`.
- Conversion to DSView `.dsl` when useful for local inspection.
- Later HBView integration.

The current conversion helper `skill/sr_to_dsview_fast.py` is part of the local
inspection workflow.

## Memory Policy

The LA product path may use almost all PSRAM while capture is active.

Current default:

```text
PRLE product ring: 30 MiB
```

Implications:

- Other large PSRAM features must either be inactive during LA capture or reuse
  the LA storage model.
- Firmware should report allocation failure clearly if a board/profile cannot
  provide the requested contiguous PSRAM block.
- DAP and bridge features should keep their internal buffers modest so LA can
  reserve enough RAM for high-rate operation.

### Realtime Waveform Transfer Memory Policy

Realtime waveform transfer must avoid allocator churn and memory fragmentation.
The data plane should not pass samples through JSON, per-frame heap objects, or
many variable-size short-lived allocations.

Required direction:

- Use fixed-size PRLE/raw sample blocks sized for USB/HBView throughput.
- Allocate sample block pools, USB DMA buffers, and GUI ingest buffers up front.
- Recycle blocks through explicit FREE/FILLING/READY/INFLIGHT states.
- Include sequence headers so the PC/HBView side can sort, detect gaps, and
  recover from out-of-order completion.
- Batch GUI append/update work rather than appending one sample or one tiny
  frame at a time.
- Keep RPC/MCP/HBView local control sockets as control-plane only: start
  capture, stop capture, open summary, open artifact, query status.

If a future live HBView data plane needs lower latency than artifact import,
use a bounded fixed-block transport such as a local socket with reusable slabs
or shared-memory/ring slots. Do not stream waveform payloads as JSON messages.

## Current Constraints

- HBPN Basic target is ESP32-P4 + RP2350. The current P4-only LA path remains
  the active prototype path until RP2350 firmware/link work is ready.
- HBPN+ target is ESP32-P4 + PH1P35MDG324/PH1P35MHG324 front-end with SiP DDR RAM.
- 16ch 40 MHz class capture is the active target on the current P4 board.
- 40 MHz input reliability must be re-qualified on the product PCB. Current
  development-board jumper wiring is useful for software validation, but its
  PI/SI margin is not a product acceptance criterion.
- Legacy normal streaming is not a product-quality high-rate LA path.
- USB HS bandwidth determines whether capture can continue indefinitely, not
  whether a bounded capture is valid.
- High entropy input may stop at bounded depth and report `bounded_full`.
- The current PRLE path is optimized around the 16ch/4-sample BitScrambler
  layout and 2-channel-pair word RLE.

## Next Product Work

Priority order:

1. Add PRLE decoded sample-continuity validation, not only block sequence checks.
2. Make PC-side any-channel trigger search/window extraction the default trigger behavior.
3. Run longer 40 MHz PRLE captures until `bounded_full`, then verify upload-after-stop block ordering and completeness.
4. Add a concise product summary for every capture:
   - selected mode
   - result class
   - capture depth
   - compression ratio
   - PSRAM full/trigger/target stop reason
   - recommended user action
5. Continue optimizing PRLE only where measurements show product impact.
