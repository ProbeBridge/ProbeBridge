# GW1N-LV4 QN88 LA Front-End Design

## Current Project

Target device:

- `GW1N-LV4QN88C6/I5`

Current Gowin-generated IDES IP:

- 16-lane IDES8: `src/gowin_ddr/gowin_ddr.v`
- 1-lane IDES8 reference: `src/gowin_ddr_input1bit/gowin_ddr.v`

The 16-lane IP output is `q[127:0]`. Its layout is sample-major:

```text
q[15:0]     = sample0, ch15..ch0
q[31:16]    = sample1, ch15..ch0
q[47:32]    = sample2, ch15..ch0
q[63:48]    = sample3, ch15..ch0
q[79:64]    = sample4, ch15..ch0
q[95:80]    = sample5, ch15..ch0
q[111:96]   = sample6, ch15..ch0
q[127:112]  = sample7, ch15..ch0
```

## Decisions So Far

Use the 16-lane Gowin-generated IDES8 IP instead of replacing it with 16 separate one-lane IP instances. This keeps the generated IP compact and matches the existing project.

Do not compress the 16-bit sample words directly. A single high-frequency clock-like channel would make every 16-bit sample appear changed and would destroy compression for the other low-entropy channels.

Insert a sample-major to channel-major transpose stage immediately after the 16-lane IDES8 output.

The transpose relation is pure rewiring:

```verilog
ch_byte[ch][bit] = q[bit * 16 + ch];
```

Recommended registered output layout:

```text
channel_major[7:0]       = ch0 samples 0..7
channel_major[15:8]      = ch1 samples 0..7
...
channel_major[127:120]   = ch15 samples 0..7
```

The transpose itself should cost effectively 0 LUTs. Add one `pclk` register stage after transpose for timing and clean module boundaries. This costs 128 FFs, which is acceptable on GW1N-LV4.

## Compression Direction

Compression should be channel-major. Each channel provides one byte per `pclk`, representing 8 time-adjacent samples for that channel.

This makes the common case efficient:

- Idle channel: many `8'h00` or `8'hff` bytes
- Slow digital signal: long repeated bytes, sparse changes
- Clock-like channel: only that channel becomes high-rate
- Mixed real-world capture: high-frequency channels do not pollute low-frequency channels

## Random/Incompressible Waveform Policy

Random data must not be forced through per-channel token encoding. A random 16-channel waveform has near-full entropy, so the best possible encoded size is close to raw size. The compressor must detect this and switch to a raw block format with minimal header overhead.

Design target:

- In incompressible cases, output/input byte ratio should be close to `1.00`.
- Header overhead should be below 1% for practical block sizes.
- The raw path should preserve the original IDES data without unnecessary per-channel masks or per-sample headers.

Recommended raw block mode:

```text
RAW_BLOCK header: 32 bits
RAW_BLOCK payload: N frames of raw q[127:0]
```

Each IDES frame is 128 bits = 16 bytes. Header overhead:

```text
N = 16 frames:  4 / (16 * 16) = 1.56%
N = 32 frames:  4 / (32 * 16) = 0.78%
N = 64 frames:  4 / (64 * 16) = 0.39%
N = 128 frames: 4 / (128 * 16) = 0.20%
```

Use `N = 32` or `N = 64` as the first implementation target. `N = 64` is a good balance: low overhead, simple buffering, and acceptable latency.

For random data, prefer transmitting original sample-major `q[127:0]` payload in the raw block. The receiver can understand the raw block layout. This avoids spending logic on a transpose path that will not reduce the data size.

## Adaptive Block Encoder

Use micro-block based encoding instead of deciding token type for every `pclk` independently.

Block input:

```text
N IDES frames, each 128 bits
```

During block collection, compute low-cost statistics:

- Per-channel repeated byte count
- Per-channel byte changed count
- Count of `8'h00`, `8'hff`, `8'h55`, `8'haa`
- Estimated encoded size for channel-token mode
- Raw size = `N * 16 + 4` bytes

At the end of the block, choose one mode:

```text
if estimated_token_size + safety_margin < raw_size:
    emit TOKEN_BLOCK
else:
    emit RAW_BLOCK
```

This guarantees that random data does not expand much. It also avoids pathological cases where a clock channel makes a mixed sample-major RLE stream larger than raw.

Compression statistics are channel-major. Do not estimate compressibility by RLE on the 16-bit sample-major word, because one active clock channel would make all 16-bit samples look different and hide idle channels.

Use two independent estimates:

```text
raw_estimate       = 4 + N * 16
channel_estimate   = 4 + sum(per-channel estimated payload bytes)
```

The selected block mode is the one with the smallest estimate, with a margin requirement:

```text
if channel_estimate + margin < raw_estimate:
    TOKEN_BLOCK
else:
    RAW_BLOCK
```

Recommended first margin:

```text
margin = 4 bytes
```

This avoids selecting token mode for marginal wins that may disappear due to alignment or FIFO packing.

## Block Header Format

Use a fixed 32-bit block header for every block. A 32-bit header is easy to generate in FPGA logic, naturally aligns with FIFO/OSPI words, and keeps random-data overhead below 1% with 32 or more raw frames per block.

Header layout:

```text
31:28  type
27:24  flags
23:16  frame_count_minus1
15:0   aux
```

Fields:

```text
type:
  0x0 RAW_BLOCK
  0x1 CH_DELTA_BLOCK
  0x2 CH_RLE_BLOCK
  0x3 CLOCK_HINT_BLOCK, reserved for later
  0xf GAP_OR_OVERFLOW

flags:
  bit0: first block after start/trigger
  bit1: last block or capture stopped
  bit2: overflow happened before this block
  bit3: aux field valid for this block type

frame_count_minus1:
  Number of IDES pclk frames in this block minus one.
  Each frame contains 8 time samples per channel.

aux:
  RAW_BLOCK: optional sequence low 16 bits, or 0 in first implementation
  CH_DELTA_BLOCK: optional changed-channel summary, or 0
  CH_RLE_BLOCK: optional channel mask, or 0
  GAP_OR_OVERFLOW: dropped block count modulo 65536
```

First implementation should set `aux = 0` except for `GAP_OR_OVERFLOW`. Keep a separate 32-bit sequence counter internally if needed; do not put it in every block unless receiver debugging proves it is worth the bandwidth.

## TOKEN_BLOCK Payload Formats

### CH_DELTA_BLOCK

This mode is frame-local but channel-major aware. It is good when only a few channels change per `pclk` frame.

Payload per IDES frame:

```text
uint16 active_mask
uint8  changed_channel_byte[]  // in channel order, ch0..ch15
```

Meaning:

```text
if active_mask[ch] == 1:
    consume one byte from payload and update channel ch
else:
    repeat previous byte for channel ch
```

Worst case for one frame:

```text
2 + 16 = 18 bytes
```

Raw frame is 16 bytes, so if many channels are active this mode is worse than raw. The encoder must estimate this and choose RAW_BLOCK.

Block estimate:

```text
ch_delta_estimate = 4 + N * 2 + total_active_channel_count
```

Select this only when:

```text
ch_delta_estimate + margin < raw_estimate
```

### CH_RLE_BLOCK

This mode is per-channel run-length encoding. It is good for idle channels or slowly changing channels.

Payload starts with a 16-bit channel mask:

```text
uint16 encoded_channel_mask
```

For each encoded channel in channel order, emit a channel stream:

```text
uint8 channel_id_and_record_count
record[]
```

To keep the first implementation simple, use fixed 16-bit records:

```text
15:14 record_type
13:8  run_len_minus1
7:0   value
```

Record types:

```text
00: repeat value for run_len frames
01: raw byte follows in value, run_len should be 1 in first implementation
10: reserved
11: end-of-channel, optional if record_count is used
```

The first implementation can skip `channel_id_and_record_count` and instead emit a fixed record count per channel, but variable record count is more compact. Keep run length limited to 64 frames for a 6-bit field; longer runs become multiple records.

Select CH_RLE only when its estimated payload is smaller than raw by the margin. Otherwise use RAW_BLOCK.

## First Token Modes

Start with these modes only:

```text
0x0 RAW_BLOCK
0x1 CH_DELTA_BLOCK
0x2 CH_RLE_BLOCK
0x3 CLOCK_HINT_BLOCK, optional later
```

### RAW_BLOCK

Payload is raw sample-major `q[127:0]` frames.

Use when:

- Random data
- Many channels are changing
- Token estimate is not clearly smaller than raw

### CH_DELTA_BLOCK

Payload is channel-major and only includes changed channel bytes.

Per frame:

```text
active_mask[15:0]
payload bytes for active channels in channel order
```

Use when:

- A few channels change often
- Most channels repeat their previous byte

### CH_RLE_BLOCK

Payload is per-channel repeated byte/run records.

Use when:

- Many channels are idle
- Long repeated `8'h00` or `8'hff` bytes dominate

### CLOCK_HINT_BLOCK

Optional later. Detect channels that repeatedly emit `8'h55` or `8'haa` and represent them as clock-like channels with phase and run length. Do not add this in the first implementation unless the simpler modes are already verified.

## Buffering

A block encoder needs temporary storage for raw frames until the mode decision is made.

For `N = 64`:

```text
64 * 16 bytes = 1024 bytes per block
```

Use ping-pong buffering:

- One block is being filled from IDES
- One completed block is being encoded/emitted

Minimum raw staging buffer:

```text
2 * 1024 bytes = 2 KB
```

This fits comfortably in GW1N-LV4 BSRAM.

## Overflow Policy

The compressor must expose:

- `overflow`
- `dropped_block_count`
- `raw_block_count`
- `token_block_count`
- optional `max_fifo_level`

If the output FIFO is full:

- Prefer dropping whole blocks over corrupting token streams.
- Emit a discontinuity marker when output resumes.
- The receiver must treat dropped-block markers as capture gaps.

## GW1N-LV4 Resource Estimate, CH_RLE First

GW1N-LV4 resources used for planning:

```text
LUT4:      4608
BSRAM:     180 Kbit
PLL:       2
User IO:   QN88 class, around 71 user IO depending configuration pins
```

The IDES8 deserializers are hard IOLOGIC and should not be counted as LUT shift-register cost.

### Recommended First Implementation

Implement first:

```text
IDES8 16-lane IP
sample-major to channel-major registered transpose
N=64 block collector
RAW_BLOCK output
CH_RLE_BLOCK output
adaptive mode decision
small output FIFO
overflow/gap marker
```

Defer:

```text
CH_DELTA_BLOCK
CLOCK_HINT_BLOCK
large history/statistics windows
```

The design is now CH_RLE first. RAW_BLOCK remains mandatory as the incompressible-data fallback.

### Estimated Resource Breakdown

Approximate resources for the CH_RLE-first implementation:

```text
sample-major -> channel-major transpose:
  LUT:   0-20
  FF:    128
  BSRAM: 0

block raw ping-pong buffer, N=64:
  payload per block: 64 * 128 bit = 8192 bit = 1024 byte
  ping-pong: 16384 bit = 2048 byte
  BSRAM: 1 block in an ideal true-dual-port packing, 2 blocks if simpler banking is used
  LUT:   50-150 address/control
  FF:    80-160

per-channel statistics and mode estimator:
  LUT:   150-300
  FF:    200-400
  BSRAM: 0

RAW_BLOCK emitter:
  LUT:   80-180
  FF:    80-160
  BSRAM: 0

CH_RLE_BLOCK estimator:
  LUT:   250-500
  FF:    250-450
  BSRAM: 0

CH_RLE_BLOCK emitter, fixed simple record format:
  LUT:   450-900
  FF:    350-750
  BSRAM: 0-1 block

per-channel run state:
  LUT:   100-220
  FF:    250-500
  BSRAM: 0

small output FIFO:
  BSRAM: 1-2 blocks, depending depth and width
  LUT:   80-180
  FF:    80-180

overflow/gap/status counters:
  LUT:   50-120
  FF:    80-180
  BSRAM: 0
```

Expected CH_RLE-first implementation total:

```text
LUT:   1200-2300
FF:    1300-2600
BSRAM: 2-5 blocks
```

This is still feasible on GW1N-LV4, but it is no longer a very small compressor. It leaves roughly 50-70% LUT headroom before OSPI transmit logic, SPI control, SWD/JTAG bit engine, CDC, and debug/status logic. Timing discipline matters.

### CH_DELTA Cost If Added Later

CH_DELTA_BLOCK is useful for sparse but frequent activity, but it is not required for the CH_RLE-first path.

Estimated additional cost:

```text
LUT:   +250 to +500
FF:    +250 to +500
BSRAM: +0
```

With both CH_RLE and CH_DELTA included, expected compressor total becomes:

```text
LUT:   1500-2800
FF:    1600-3100
BSRAM: 2-5 blocks
```

This is feasible but starts to compete with the rest of the FPGA design. Add CH_DELTA only if traces show CH_RLE leaves too much bandwidth unused for sparse activity cases.

### Practical Recommendation

Use this staged resource plan:

```text
Stage 1:
  RAW_BLOCK only
  Proves IDES capture, block buffering, FIFO, and receiver format.

Stage 2:
  Add CH_RLE_BLOCK
  Handles idle and slow channels with strong compression.

Stage 3:
  Add CH_DELTA_BLOCK if needed
  Improves sparse but frequent activity cases.

Stage 4:
  Add CLOCK_HINT_BLOCK
  Optional optimization for clock-like channels such as 8'h55/8'haa.
```

If GW1N-LV4 timing becomes tight, keep `N=64`, keep RAW + CH_RLE, and drop CH_DELTA/CLOCK_HINT from the FPGA. Let the P4/PC-side decoder do more interpretation.

### CH_RLE-First Encoder Shape

Use a simple block-level CH_RLE encoder rather than a fully streaming variable packer in the first version.

For each channel, scan the N bytes in the block and emit records:

```text
record[15:14] type
record[13:8]  run_len_minus1
record[7:0]   value
```

First-version record types:

```text
00: repeat value for run_len frames
01: raw single byte, run_len should be 1
10: reserved
11: end-of-channel
```

Use a per-channel byte run detector:

```text
prev_byte[ch]
run_len[ch]
record_count[ch]
estimated_bytes[ch]
```

During block collection, update the estimate without emitting records yet. At the end of the block:

```text
raw_estimate = 4 + N * 16
rle_estimate = 4 + 2 + sum(channel_record_bytes)

if rle_estimate + margin < raw_estimate:
    replay block buffer and emit CH_RLE_BLOCK
else:
    emit RAW_BLOCK
```

The extra `2` in `rle_estimate` is the `encoded_channel_mask`.

This needs the raw block buffer anyway, but avoids having to store speculative RLE records that might later be discarded.
