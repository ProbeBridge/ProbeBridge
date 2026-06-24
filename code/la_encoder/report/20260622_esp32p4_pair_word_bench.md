# ESP32-P4 pair word load benchmark

Added a standalone ESP-IDF app:

```text
code/la_encoder/esp32p4_pair_word_bench
```

Purpose: compare the two ways of building one PRLE pair `uint64_t` from the
fixed hardware 16x4 group-major repack layout:

- `shift_or`: `p[0] | p[8] << 8 | ... | p[56] << 56`
- `byte_store`: `uint8_t *w = (uint8_t *)&word; w[x] = p[y]`

The repack output layout is not changed.

Benchmark geometry:

- block size: `32256` bytes
- groups: `4032`
- pair words per pair: `504`
- pairs: `8`
- repeats per round: `4096`
- total loads per round: `4096 * 8 * 504 = 16,515,072`

ESP32-P4 speed optimization:

```text
CONFIG_COMPILER_OPTIMIZATION_PERF=y
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y
```

The benchmark component also applies:

```text
-O3
```

Build commands:

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\la_encoder\esp32p4_pair_word_bench
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COMx --monitor
```

Expected serial output includes five rounds like:

```text
bench name=shift_or repeats=4096 loads=16515072 elapsed_us=...
bench name=byte_store repeats=4096 loads=16515072 elapsed_us=...
round=0 compare=ok shift_us=... byte_us=... byte_vs_shift=...
```

Local verification status:

- HBProbe build/flash flow was verified from `skill/flash_hbprobe.py`.
- It uses `G:\esp32-s3\esp-idf\export.bat` and then runs `idf.py` from the
  project directory through `cmd /c`.
- Added matching helper:
  `code/la_encoder/esp32p4_pair_word_bench/flash_pair_word_bench.py`.
- Build-only command was run successfully:

```powershell
python .\flash_pair_word_bench.py --build-only
```

Build result:

```text
Project build complete.
la_encoder_p4_pair_word_bench.bin binary size 0x28700 bytes.
flash-size 16MB, flash-freq 40m
```

Generated `sdkconfig` was checked:

```text
CONFIG_IDF_TARGET="esp32p4"
CONFIG_COMPILER_OPTIMIZATION_PERF=y
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y
CONFIG_ESPTOOLPY_FLASHFREQ_40M=y
CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
```

Flash was not run in this step because no port was specified by the user.

## Full encoder flow update

Updated the ESP32-P4 app to run the complete single-CPU encoder path instead
of only the pair-word load micro-benchmark:

- generate one hbprobe-sized repacked raw DMA block in internal DMA RAM
- encode the block with the local PRLE raw/RLE mix encoder
- copy each encoded frame into one 30MB PSRAM byte ring through DMA2D M2M
- keep only small slot metadata in internal RAM
- after the run, rebuild expected frames and verify the PSRAM ring contents
- compare `shift_or` and `byte_store` pair-word load implementations

The test duration is now 1s of 40MHz LA input. With the hbprobe DMA block size
of 32256 bytes, this is 16128 samples/block, about 403.2us/block, so the board
test runs 2481 blocks.

The app console was changed to UART0 to match the COM23 CP210x path used for
flashing and logs. The project still builds with speed optimization:

```text
CONFIG_COMPILER_OPTIMIZATION_PERF=y
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y
main component: -O3
```

Build and flash on COM23 succeeded:

```text
la_encoder_p4_pair_word_bench.bin binary size 0x2f7e0 bytes
ESP32-P4 revision v1.0, MAC 60:55:f9:fb:02:65
flash-size 16MB, flash-freq 40m
```

Serial result:

```text
la_encoder_p4_full_encoder_1s duration_us=1000000 frame_count=2481 ring_bytes=31457280 block_bytes=32256 stage_bytes=32400 groups=4032 words_per_pair=504 speed_opt=1
frame_len=7224 slot_count=4354 initial_rle_mask=0xfb initial_raw_mask=0x04 entropy_raw_mask=0x04
result name=shift_or frames=2481 bytes=17922744 loads=10023240 encode_us=1400916 dma_us=145307 total_us=1550738 encode_avg_us=564.658 dma_avg_us=58.568 encode_ns_per_load=139.767 total_mib_s=11.022 checksum=0x4f5298a4 verify=ok
result name=byte_store frames=2481 bytes=17922744 loads=10023240 encode_us=1484995 dma_us=145281 total_us=1634831 encode_avg_us=598.547 dma_avg_us=58.557 encode_ns_per_load=148.155 total_mib_s=10.455 checksum=0x4f5298a4 verify=ok
compare=ok byte_vs_shift_total=1.054 byte_vs_shift_encode=1.060
```

Conclusion: with the complete encoder + DMA2D-to-PSRAM path, both variants
produce identical verified output. On this ESP32-P4 run, `byte_store` is about
6.0% slower in encode time than the current `shift_or` implementation.

## Shift-only cleanup

Removed the `byte_store` implementation and the second benchmark pass from the
ESP32-P4 app. The board app now keeps only the `shift_or` pair-word load path
inside the full encoder flow:

```text
input_raw_repack block -> PRLE raw/RLE mix encode -> DMA2D -> 30MB PSRAM ring -> verify
```

Build-only verification passed:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f630 bytes
```

## PPA row/lane direct token encode

Changed the RGB565 PPA test from encoder-side pair timeline reconstruction to
direct row/lane token encoding.

New geometry:

```text
BENCH_RGB565_GROUPS_PER_ROW = 8
input  RGB565 image = 32 x 504 pixels
output RGB565 image = 504 x 32 pixels
row_lanes = 64
row_words = 63
stage_bytes = 65536
```

The encoder now writes `BENCH_RAW_LAYOUT_PPA_ROW_LANES` frames. Each stream is
one PPA output row byte-lane. For example, row/lane data is compressed in the
PPA output order directly, without rebuilding the original pair/time order in
the encoder. The frame carries `BENCH_FRAME_FLAG_PPA_ROW_LANES`; the verifier
decodes each stream and maps it back to the original bitscrambler native raw
layout with:

```text
group = col * BENCH_RGB565_GROUPS_PER_ROW + phase
pair = pair2 * 2 + lane
```

Build and board test:

```text
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

Serial result, random16 input, 1 second logical capture:

```text
ppa_rgb565 variant=cw_horizontal_mirror rotation=270ccw mirror_x=1 mirror_y=0 ret=0x0 us=1217 verify=ok
frame_len=33200 slot_count=947 initial_rle_mask=0x00 initial_raw_mask=0xffffffff entropy_raw_mask=0x00
result name=ppa_rgb565_pipeline duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=82369200 loads=10003392 total_us=1945787 ppa_us=255239 encode_us=1429899 dma_us=251576 total_mib_s=40.371 last_rle_mask=0x00 last_raw_mask=0xffffffff entropy_raw_mask=0x00 checksum=0x2f47c964 verify=ok
complete=ok verify=0
```

Comparison against the previous 4-group-row pair2 reconstruction run:

```text
previous encode_us = 1821820
row/lane encode_us = 1429899
encoder reduction = 391921 us over 2481 frames, about 158 us/frame
```

The improvement comes from removing encoder-side row gather/reconstruction.
The tradeoff is a slightly larger high-entropy frame (`33200` bytes) due to
64 stream headers/tokens instead of 8 pair headers.

## Wider RGB565 PPA input tests

Tried wider RGB565 interpretations of the same 32256-byte bitscrambler native
DMA block while keeping encoder-side row/lane direct token compression.

`groups_per_row=28`:

```text
input  RGB565 image = 112 x 144 pixels
output RGB565 image = 144 x 112 pixels
row_lanes = 224
row_words = 18
ppa_rgb565 ... us=1219 verify=ok
frame_len=35440 slot_count=887
result ... frames=2481 bytes=87926640 loads=10003392 total_us=2044721 ppa_us=255018 encode_us=1519742 dma_us=260648 verify=ok
complete=ok verify=0
```

This required changing the PPA layout verifier from power-of-two masking to
generic modulo:

```text
phase = group % BENCH_RGB565_GROUPS_PER_ROW
```

`groups_per_row=63`:

```text
input  RGB565 image = 252 x 64 pixels
output RGB565 image = 64 x 252 pixels
row_lanes = 504
row_words = 8
ppa_rgb565 ... us=1190 verify=ok
frame_len=39360 slot_count=799
result ... frames=2481 bytes=97652160 loads=10003392 total_us=2194374 ppa_us=256314 encode_us=1651621 dma_us=277101 verify=ok
complete=ok verify=0
```

This required extending the PPA row/lane stream id in the test frame format:
for `BENCH_FRAME_FLAG_PPA_ROW_LANES`, byte 0 stores the low 8 bits and byte 3
stores the high bits. The normal pair-layout frames still use byte 0 only.

Current conclusion: PPA accepts the wider images and verifies correctly, but
the full pipeline gets slower as row/lane stream count grows. At random16 high
entropy, the data payload remains about one raw DMA block, while per-stream
headers and token state overhead grow:

```text
groups_per_row=8   row_lanes=64   frame_len=33200 encode_us=1429899
groups_per_row=28  row_lanes=224  frame_len=35440 encode_us=1519742
groups_per_row=63  row_lanes=504  frame_len=39360 encode_us=1651621
```

If the external marker shows PPA high time dropping with wider input, that
benefit is being offset in the current end-to-end encoder path by the larger
number of streams. Further widening is possible, but it should be tested as a
PPA-only sweep or with a different token stream grouping so the encoder does
not pay one header/state machine per row/lane.

## PPA-only measurement

Disabled the encoder and DMA2D ring write path in `app_main()` for a pure PPA
measurement. The active run now only does:

```text
ppa submit -> ppa wait
```

No `encode_prle_frame_layout()`, no frame length calculation, no DMA pool, and
no PSRAM ring allocation are used in the active benchmark path. GPIO4 is high
only for the PPA submit/wait window in this mode; GPIO2/GPIO3 should only pulse
during the startup self-test.

Geometry:

```text
groups_per_row = 63
input  RGB565 image = 252 x 64 pixels
output RGB565 image = 64 x 252 pixels
```

Build, flash, and serial result:

```text
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23

la_encoder_p4_rgb565_ppa_only duration_us=1000000 frame_count=2481 ... rgb565_groups_per_row=63 ppa_out=64x252 row_lanes=504 row_words=8 ...
ppa_rgb565 ... us=1217 verify=ok
result name=ppa_rgb565_only duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=80027136 loads=0 total_us=921671 ppa_us=919419 encode_us=0 dma_us=0 total_mib_s=82.806 ... verify=ok
complete=ok verify=0
```

Average PPA-only timing:

```text
total_us / frames = 921671 / 2481 = about 371 us/block
ppa_us   / frames = 919419 / 2481 = about 371 us/block
```

This confirms that the earlier wider-pipeline GPIO4 high time around 850 us was
not pure PPA hardware time. It included the delayed marker clear caused by the
pipeline structure, where PPA was submitted first and then marker clear happened
only after encoder and DMA work reached `ppa_wait()`.

## PPA-only narrow width checks

Measured the same PPA-only path with narrow RGB565 input widths.

4-pixel input width:

```text
BENCH_RGB565_GROUPS_PER_ROW = 1
input  RGB565 image = 4 x 4032 pixels
output RGB565 image = 4032 x 4 pixels

ppa_rgb565 ... us=1903 verify=ok
result name=ppa_rgb565_only frames=2481 bytes=80027136 total_us=2605172 ppa_us=2602963 encode_us=0 dma_us=0 total_mib_s=29.296 verify=ok
complete=ok verify=0
```

Average:

```text
2605172 / 2481 = about 1050 us/block
```

8-pixel input width:

```text
BENCH_RGB565_GROUPS_PER_ROW = 2
input  RGB565 image = 8 x 2016 pixels
output RGB565 image = 2016 x 8 pixels

ppa_rgb565 ... us=1392 verify=ok
result name=ppa_rgb565_only frames=2481 bytes=80027136 total_us=1459611 ppa_us=1457258 encode_us=0 dma_us=0 total_mib_s=52.288 verify=ok
complete=ok verify=0
```

Average:

```text
1459611 / 2481 = about 588 us/block
```

Current comparison from PPA-only runs:

```text
input width 4 px    total_us=2605172  avg=1050 us/block
input width 8 px    total_us=1459611  avg=588 us/block
input width 252 px  total_us=921671   avg=371 us/block
```

Conclusion: for this PPA SRM transpose workload, very narrow RGB565 images are
much slower. Increasing width improves PPA-only throughput up to the current
252-pixel test.

## PPA optimization options without increasing width

Current active narrow test is:

```text
BENCH_RGB565_GROUPS_PER_ROW = 2
input  RGB565 image = 8 x 2016 pixels
output RGB565 image = 2016 x 8 pixels
PPA-only result: total_us=1459611, ppa_us=1457258, frames=2481
average: about 588 us/block
```

Relevant findings from ESP-IDF PPA driver/HAL:

- The public PPA SRM path configures one TX and one RX DMA2D channel for every
  transaction.
- For RGB565 on the current P4 revision, SRM macroblock size is fixed at 16x16,
  and descriptor-port mode uses an 18x18 block.
- The current API path performs validation, scale conversion, input cache sync,
  output cache invalidation, transaction queue handling, config memcpy,
  descriptor writes, descriptor cache sync, DMA2D connect/config/callback setup,
  and then starts DMA2D/PPA.
- `PPA_DATA_BURST_LENGTH_128` is already selected, which is the maximum burst
  length exposed by the driver.
- GRAY8 would be the natural 8-bit transpose mode, but it is not supported on
  the current P4 revision used by this board.

The narrow 8-pixel input is inefficient because it underutilizes the SRM/DMA2D
macroblock path. Since width is fixed for this experiment, the practical
optimization target is fixed software/driver overhead and transaction gaps.

Priority 1: remove redundant output clearing/sync in the test wrapper.

Current wrapper code clears the whole output buffer and performs an output C2M
sync before calling `ppa_do_scale_rotate_mirror()`, then performs another output
M2C sync after wait. The public PPA driver already invalidates the output window
before the DMA write. For a full-block transpose, PPA writes the whole output
buffer, so the explicit `memset()` is not needed.

Expected impact: improves CPU-side `ppa_us` and total benchmark time. It will
not necessarily reduce GPIO4 high width, because GPIO4 is currently raised after
the pre-submit output clear/sync and lowered before the post-wait M2C sync.

Implemented and tested:

```text
Removed:
- ppa_rgb565_native_to_pair2_major(): output memset + explicit C2M before PPA
- ppa_rgb565_native_to_pair2_major(): explicit M2C after blocking PPA
- ppa_rgb565_submit_native_to_pair2_major(): output memset + explicit C2M before PPA
- ppa_rgb565_wait_pair2_major(): explicit M2C after wait
```

The public `ppa_do_scale_rotate_mirror()` path still performs its own input
C2M and output M2C invalidate before enqueueing the transaction.

8-pixel PPA-only result after this change:

```text
BENCH_RGB565_GROUPS_PER_ROW = 2
input  RGB565 image = 8 x 2016 pixels
output RGB565 image = 2016 x 8 pixels

ppa_rgb565 ... us=1431 verify=ok
result name=ppa_rgb565_only frames=2481 bytes=80027136 total_us=1301626 ppa_us=1299325 encode_us=0 dma_us=0 total_mib_s=58.634 verify=ok
complete=ok verify=0
```

Comparison:

```text
before priority 1: total_us=1459611, avg=588 us/block
after  priority 1: total_us=1301626, avg=525 us/block
improvement: 157985 us over 2481 blocks, about 64 us/block
```

Priority 2: queue multiple PPA transactions instead of submit/wait per block.

Current PPA-only loop is strictly:

```text
submit block N
wait block N
submit block N+1
wait block N+1
```

The IDF PPA core can hold multiple pending transactions when
`max_pending_trans_num` is increased. The ISR starts the next queued transaction
when the current transaction completes. With 3 input blocks and 2 output blocks
available, the benchmark can be changed to keep one transaction in flight and
one queued. This does not make the SRM engine faster, but it can remove the
CPU wakeup-to-next-submit gap.

Expected impact: improves sustained PPA-only throughput; likely visible in
total time more than in a single transaction pulse width.

Implemented and tested:

```text
Code changes:
- BENCH_PPA_QUEUE_DEPTH = 2, matching the two available PPA output blocks.
- PPA completion semaphore changed from binary to counting, otherwise a queued
  pair of completions can collapse into one wakeup.
- PPA-only loop now keeps up to two SRM transactions pending:
  submit until queue is full, wait FIFO completion, reuse the freed output
  block, then submit the next frame.
- The submit helper no longer drains the completion semaphore internally,
  because that would discard valid queued completion events.
```

8-pixel PPA-only result after priority 2:

```text
ppa_queue_depth=2
ppa_rgb565 ... us=1482 verify=ok
result name=ppa_rgb565_only frames=2481 bytes=80027136 total_us=1226106 ppa_us=1226105 encode_us=0 dma_us=0 total_mib_s=62.246 verify=ok
complete=ok verify=0
```

Comparison:

```text
after priority 1: total_us=1301626, avg=525 us/block
after priority 2: total_us=1226106, avg=494 us/block
improvement: 75520 us over 2481 blocks, about 30 us/block
```

Priority 3: implement a local fast SRM path instead of the public IDF PPA API.

For this benchmark the geometry, color mode, rotation, mirror, scale, burst
length, and buffer sizes are constants. A local fast path can prebuild almost
everything that `ppa_do_scale_rotate_mirror()` currently rebuilds per frame:

```text
DMA2D TX/RX channel connection
DMA2D transfer ability
RX callback registration
SRM color/rotation/mirror/scale registers
descriptor static fields
transaction queue objects
```

Per frame it should only update:

```text
TX descriptor buffer pointer
RX descriptor buffer pointer
descriptor owner/status fields
small descriptor cache sync if needed
PPA/DMA2D start
wait for RX EOF
```

This is the largest potential optimization while keeping the same image width,
because the 8-pixel case is dominated by fixed transaction overhead and
macroblock inefficiency.

Risk: this bypasses the public driver abstraction and must be kept isolated in
the benchmark first. It should not be merged into firmware until it is checked
against PPA/DMA2D ownership, interrupt, and cache coherency rules.

Priority 4: compare against a DMA2D-only gather path for narrow layouts.

If width must remain 8 pixels, PPA SRM is using an image-rotation engine for a
byte-layout transpose. hbprobe already contains DMA2D gather-style code paths
for pair extraction. A dedicated DMA2D gather benchmark may beat PPA for the
narrow layout because it avoids SRM macroblock waste.

Expected impact: unknown; needs A/B measurement. This is the main alternative
if a PPA fast path still cannot reach the required budget.

Lower-value items:

- Reducing burst length is not useful. IDF documentation states smaller PPA
  burst length reduces performance, and current code already uses 128.
- Splitting the tall 8-pixel image into smaller PPA transactions should not help
  because it increases per-transaction overhead.
- Changing to ARGB8888/RGB888 increases bytes per pixel and does not match the
  native raw layout. GRAY8 would match better, but current hardware revision
  rejects it.

## PPA RGB565 tiled transpose

The first RGB565 PPA test used the native block as a very narrow image:

```text
input  width=4, height=4032
output width=4032, height=4
```

This verified correctly, but the PPA stage was too slow for a 32 KiB block. The
likely cause is inefficient SRM macroblock handling for a 4-pixel-wide strip,
plus the fixed driver/cache-sync overhead per blocking transaction.

Changed the RGB565 view to keep the same 32256-byte block size while giving PPA
a wider input:

```text
input  width=16, height=1008
output width=1008, height=16
```

Each input row now holds four native LA groups. The PPA output row is:

```text
row = (group & 3) * 4 + pair2
col = group >> 2
```

The encoder path no longer treats PPA output as a contiguous pair2 row. It uses
`load_pair_word_pair2_tiled16()` to gather one 64-bit pair-word from the tiled
16-row output. The decoded-frame verifier still compares against the original
native raw sample blocks, not against the PPA output.

Board test on ESP32-P4 COM23, random16 input, 1 s logical data, single core:

```text
ppa_rgb565 variant=cw_horizontal_mirror rotation=270ccw mirror_x=1 mirror_y=0 ret=0x0 us=1189 verify=ok
ppa_rgb565_selected ret=0x0 valid=1 rotation=270ccw mirror_x=1 mirror_y=0 ppa_us=1189
result name=ppa_rgb565_single duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=2916327 ppa_us=749201 encode_us=1782671 dma_us=247411 total_mib_s=26.300 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0xad136e40 verify=ok
complete=ok verify=0
```

Comparison with the previous narrow RGB565 layout:

```text
previous probe ppa_us: 1904 us
current  probe ppa_us: 1189 us

previous 1 s PPA total: 2438872 us
current  1 s PPA total:  749201 us

previous total_us: 4211468 us
current  total_us: 2916327 us
```

The wider tiled layout substantially reduces PPA cost. The remaining bottleneck
is now the encoder gather/token path (`encode_us=1782671 us`), not the PPA
transaction itself.

## Single-task PPA/encoder pipeline

Changed the ESP32-P4 bench from strict blocking order:

```text
PPA(frame N) -> encode(frame N) -> DMA(frame N)
```

to a single-task double-buffered pipeline:

```text
submit PPA(frame N+1) -> encode(frame N) -> DMA(frame N) -> wait PPA(frame N+1)
```

This still runs in one task on one CPU. It does not create a second worker. The
five 32256-byte internal raw blocks are now split as:

```text
input blocks:  0, 1, 2
PPA outputs:   3, 4
```

PPA uses `PPA_TRANS_MODE_NON_BLOCKING` and a completion semaphore. The two PPA
output blocks prevent the encoder from reading a buffer while PPA is writing the
next frame.

Marker assignment for the pipeline build:

```text
GPIO4: PPA pending window
GPIO5: cache sync
GPIO2: encoder
GPIO3: DMA2D
```

A marker self-test runs before benchmark timing. It pulses GPIO4, GPIO5, GPIO2,
GPIO3 in sequence, each high for about 5 ms:

```text
pipeline_marker_selftest gpio4_gpio5_gpio2_gpio3 each_high_ms=5
```

GPIO0/GPIO1 showed a 32 kHz clock on the board, so the PPA/cache markers were
moved off those pins. If GPIO4 rising-edge trigger does not fire on this build,
first check physical pin/header mapping or probe connection. The firmware
reports a valid dedicated GPIO bundle:

```text
run_1s_ppa_rgb565_pipeline_markers ppa_gpio=4 mask=0x00000001 cache_gpio=5 mask=0x00000002 encode_gpio=2 mask=0x00000004 dma_gpio=3 mask=0x00000008
```

Board test on ESP32-P4 COM23, random16 input, 1 s logical data:

```text
result name=ppa_rgb565_pipeline duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=2328767 ppa_us=251694 encode_us=1821221 dma_us=246796 total_mib_s=32.935 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0xdfbb63e2 verify=ok
complete=ok verify=0
```

In this pipeline result, `ppa_us` is CPU time spent inside PPA submit/wait/cache
sync calls. The GPIO4 marker shows the full in-flight PPA pending window, which
can overlap with GPIO2/GPIO3.

## PPA GRAY8 transpose probe

Added a PPA SRM probe that treats the native bitscrambler block as a GRAY8
image:

```text
in:  width=8,    height=4032
out: width=4032, height=8
target layout: out[pair * 4032 + time] = in[time * 8 + pair]
```

The probe tries the requested equivalent geometry first:

```text
PPA_SRM_ROTATION_ANGLE_270 + mirror_x
```

`PPA_SRM_ROTATION_ANGLE_270` is used because the IDF PPA API defines rotation
angles as counter-clockwise; 270 CCW is 90 CW. It also tests the adjacent
90/270 + X/Y mirror combinations and verifies the byte layout before using the
output as encoder input.

Board result on COM23:

```text
ppa_gray8 variant=cw_horizontal_mirror rotation=270ccw mirror_x=1 mirror_y=0 ret=0x102 verify=fail
ppa_gray8 variant=cw_vertical_mirror   rotation=270ccw mirror_x=0 mirror_y=1 ret=0x102 verify=fail
ppa_gray8 variant=ccw_horizontal_mirror rotation=90ccw mirror_x=1 mirror_y=0 ret=0x102 verify=fail
ppa_gray8 variant=ccw_vertical_mirror   rotation=90ccw mirror_x=0 mirror_y=1 ret=0x102 verify=fail
ppa_gray8_selected ret=0xffffffff valid=0
```

The PPA driver logs the root cause:

```text
ppa_srm: ppa_do_scale_rotate_mirror(188): unsupported color mode
```

Local IDF source confirms this is a hardware/revision limitation for the
current board. `ppa_ll_srm_is_color_mode_supported()` only enables
`PPA_SRM_COLOR_MODE_GRAY8` when `HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300`.
This board boots as ESP32-P4 revision v1.0, and the project sdkconfig has:

```text
CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y
```

Conclusion: exact byte transpose through PPA SRM GRAY8 cannot run on the current
ESP32-P4 rev v1.0 board. The pair-major encoder path was added and is wired to
consume a verified PPA output without calling the strided `load_pair_word()`
gather, but the runtime path stops before encoding because PPA cannot produce a
valid GRAY8 output on this hardware.

## PPA RGB565 pair2 transpose

Tested the fallback suggested after GRAY8 failed: treat the native bitscrambler
block as an RGB565 image where one 16-bit pixel contains two adjacent pairs:

```text
input native block: width=4, height=4032, RGB565
pixel.low_byte  = pair_even
pixel.high_byte = pair_odd
PPA output: width=4032, height=4, RGB565
raw_sample_2pair_block[row=pair/2][col=time] = two packed pairs
```

The encoder still processes the original 8 logical pairs independently. The CPU
loader for this layout extracts one byte lane from each 16-bit pixel, so the
hot gather stride is reduced from native 64 bytes per pair-word to 16 bytes per
pair-word.

The current bench uses five raw sample blocks:

```text
block 0..3: native input blocks, rotated through the 2481-frame run
block 4: raw_sample_2pair_block, reused as the PPA RGB565 output buffer
```

Verification was changed to decode each encoded frame and compare every decoded
pair/time byte against the matching original native raw sample block. This
catches PPA transpose errors and CPU byte-lane extraction errors; it is not an
encode-against-PPA-output self-check.

Board result on COM23:

```text
ppa_rgb565 variant=cw_horizontal_mirror rotation=270ccw mirror_x=1 mirror_y=0 ret=0x0 us=1904 verify=ok
ppa_rgb565_selected ret=0x0 valid=1 rotation=270ccw mirror_x=1 mirror_y=0 ppa_us=1904
frame_len=32416 slot_count=970 initial_rle_mask=0x00 initial_raw_mask=0xff entropy_raw_mask=0x00
result name=ppa_rgb565_single frames=2481 bytes=80424096 total_us=4211468 ppa_us=2438872 encode_us=1385512 dma_us=247725 total_mib_s=18.212 verify=ok
complete=ok verify=0
```

Conclusion: RGB565 SRM can perform the requested transpose on the current P4
rev v1.0 board, and the encoded output decodes back to the native raw sample
blocks correctly. However, the full single-core pipeline does not meet the 1s
target for 1s of 40 MHz data. PPA SRM time alone is about 2.44s for 2481
blocks, roughly 983 us per block, while the target block period is about
400 us.

## Marker IO 3.3 V fix

The bench now follows hbprobe's board pad-domain setup before running the
encoder test:

```text
ESP_LDO_VO4 channel 4 = 3300 mV
```

Marker GPIO3/GPIO4 are also configured as normal GPIO outputs, driven low, and
set to `GPIO_DRIVE_CAP_3` before creating the dedicated GPIO bundle. This keeps
the marker pins in the expected 3.3 V pad domain and with a strong enough drive
setting before dedicated IO takes over.

One build issue was fixed during this change: a local variable named
`gpio_config` shadowed the IDF `gpio_config()` function, so it was renamed to
`marker_gpio_config`.

The dual-core full-block benchmark was also corrected to use a separate
`2 * BENCH_STAGE_BYTES` output buffer. The previous call split the single
`stage` buffer in half, giving each worker only 16320 bytes, which is too small
for the random16 token/raw output of 32272 bytes.

Build and COM23 flash passed:

```text
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

Serial result after flashing:

```text
board_power ldo_vo4_mv=3300
pipeline_strided ret=0x0 encoded_len=32272 pair_mask=0xff reorder_us=0 encode_us=819 total_us=819 tokens=8 raw_tokens=8 run_tokens=0 raw_words=4032 run_words=0 marker_gpio_reorder=3 marker_gpio_encode=4
pipeline_two_block ret=0x0 total_us=1100 worker0_len=32272 worker0_encode_us=835 worker0_pair_mask=0xff worker1_len=32272 worker1_encode_us=847 worker1_pair_mask=0xff marker_gpio_worker0=3 marker_gpio_worker1=4
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=1579453 encode_us=1328158 dma_us=246572 total_mib_s=48.560 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0x341ef93d verify=ok
complete=ok verify=0
```

## Full 1s dual-worker test

Added a full 1s dual-worker benchmark. This is different from the earlier
`pipeline_two_block` smoke test: the new path splits the full 2481-frame workload
between two pinned workers.

Implementation shape:

```text
worker0: core0, GPIO0 encode marker, GPIO1 DMA2D marker
worker1: core1, GPIO2 encode marker, GPIO3 DMA2D marker
```

Each worker has its own `stage`, DMA descriptors, DMA transaction, DMA wait
semaphore, and slot sequence table. The 30MB PSRAM ring is split into two 15MB
regions so the workers do not need a lock while writing frames. The raw input is
shared read-only.

Build, flash, and serial verification passed:

```text
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

Latest serial result:

```text
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=1580722 encode_us=1328143 dma_us=247558 total_mib_s=48.521 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0x341ef93d verify=ok
dual_markers worker=0 core=0 encode_gpio=0 encode_mask=0x00000001 dma_gpio=1 dma_mask=0x00000002
dual_markers worker=1 core=1 encode_gpio=2 encode_mask=0x00000001 dma_gpio=3 dma_mask=0x00000002
dual_result name=dual_shift_or total_us=835557 frames=2481 bytes=80424096 encode_us_sum=1391582 dma_us_sum=260378 total_mib_s=91.793 verify=ok
dual_worker worker=0 frames=1241 wraps=2 total_us=835493 encode_us=702327 dma_us=130699 checksum=0x6e3795df verify=ok
dual_worker worker=1 frames=1240 wraps=2 total_us=821266 encode_us=689255 dma_us=129679 checksum=0x21115b4d verify=ok
complete=ok verify=0 dual_verify=0
```

Measured speedup for this random16 token-mixed run:

```text
single worker wall time: 1,580,722 us
dual worker wall time  :   835,557 us
speedup               : 1.89x
```

## Dedicated IO marker core binding

hbprobe's dedicated IO helper records the core that created the bundle and
rejects use from another core. The bench was updated to follow that model:
marker bundles are created inside the task/core that writes them.

Current marker assignment:

```text
worker0 encode: GPIO0
worker0 DMA2D : GPIO1
worker1 encode: GPIO2
worker1 DMA2D : GPIO3
```

For the current full 1s path only worker0 is active, so GPIO0/GPIO1 now trace
the whole 1s loop:

```text
GPIO0 high = encode_prle_frame() for one frame
GPIO1 high = dma2d_copy_blocking() for one frame
```

`pipeline_two_block` creates its worker markers inside the two pinned worker
tasks. That verifies per-core marker binding for worker0 and worker1, but this
path currently measures encode-only full-block work, so the worker DMA markers
are reserved for the next dual-worker full-flow implementation.

Build, flash, and serial verification passed:

```text
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

Latest serial result:

```text
pipeline_strided ret=0x0 encoded_len=32272 pair_mask=0xff reorder_us=0 encode_us=820 total_us=820 tokens=8 raw_tokens=8 run_tokens=0 raw_words=4032 run_words=0 marker_gpio_encode=0
pipeline_two_block ret=0x0 total_us=1152 worker0_len=32272 worker0_encode_us=883 worker0_pair_mask=0xff worker1_len=32272 worker1_encode_us=840 worker1_pair_mask=0xff marker_gpio_worker0_encode=0 marker_gpio_worker0_dma=1 marker_gpio_worker1_encode=2 marker_gpio_worker1_dma=3
run_1s_markers worker0_encode_gpio=0 mask=0x00000001 worker0_dma_gpio=1 mask=0x00000002
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=1579368 encode_us=1328544 dma_us=245909 total_mib_s=48.563 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0x341ef93d verify=ok
complete=ok verify=0
```

## Byte-RLE experiment and cleanup

Tested a temporary byte-level RLE path that keeps the outer pair-word traversal
but processes the eight gathered bytes as eight independent RLE state updates.
This validates the idea of avoiding a final 64-bit merged value, but it still
expands the RLE compare/branch/emit decision work from one operation per
pair-word to eight operations per pair-word.

Temporary byte-RLE board result:

```text
la_encoder_p4_full_encoder_1s duration_us=1000000 frame_count=2481 ring_bytes=31457280 block_bytes=32256 stage_bytes=32400 groups=4032 words_per_pair=504 speed_opt=1 phase_timing=1 dst_c2m=0 byte_rle=1
frame_len=6888 slot_count=4566 initial_rle_mask=0xfd initial_raw_mask=0x02 entropy_raw_mask=0x00
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17089128 loads=75027921 total_us=3647985 encode_us=3512228 dma_us=131193 total_mib_s=4.468 last_rle_mask=0xfd last_raw_mask=0x02 entropy_raw_mask=0x00 checksum=0xce15d691 verify=ok
complete=ok verify=0
```

Conclusion:

- Correctness passed, but performance is much worse than word-RLE.
- Frame size dropped from 7224 to 6888 bytes, but `encode_us` increased from
  about 887 ms to 3512 ms for the 1 s test window.
- The failed byte-RLE branch was removed from source, including the mode define,
  byte run writer, byte-RLE function, encoder branch, and log field.

Restored word-RLE baseline after cleanup:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f760 bytes

la_encoder_p4_full_encoder_1s duration_us=1000000 frame_count=2481 ring_bytes=31457280 block_bytes=32256 stage_bytes=32400 groups=4032 words_per_pair=504 speed_opt=1 phase_timing=1 dst_c2m=0
frame_len=7224 slot_count=4354 initial_rle_mask=0xfb initial_raw_mask=0x04 entropy_raw_mask=0x04
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1024960 encode_us=887155 dma_us=133312 total_mib_s=16.676 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
complete=ok verify=0
```

Source cleanup check:

```text
rg "BYTE_RLE|BENCH_RLE_MODE_BYTE|put_u8_run|emit_pair_byte_rle|byte_rle|load_variant|horizontal" esp32p4_pair_word_bench.c
no matches
```

## Random16 input test

Added a deterministic random 16-bit input mode for the ESP32-P4 bench:

```text
BENCH_INPUT_RANDOM=1
BENCH_RANDOM_SEED=0x12345678
```

The random generator produces one 16-bit input sample at a time, then repacks it
through the same 16-channel bit-scrambler layout used by the encoder input.
This keeps the hardware-constrained repack layout unchanged.

Build and flash:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f810 bytes

python .\flash_pair_word_bench.py -p COM23
flash verify ok
```

Board result:

```text
la_encoder_p4_full_encoder_1s duration_us=1000000 frame_count=2481 ring_bytes=31457280 block_bytes=32256 stage_bytes=32400 groups=4032 words_per_pair=504 speed_opt=1 phase_timing=1 dst_c2m=0 input=random16 seed=0x12345678
frame_len=32400 slot_count=970 initial_rle_mask=0x00 initial_raw_mask=0xff entropy_raw_mask=0xff
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80384400 loads=1270272 total_us=1527292 encode_us=1274239 dma_us=248425 total_mib_s=50.194 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0xff checksum=0x0f099f6d verify=ok
complete=ok verify=0
```

Conclusion:

- Random16 high-entropy input is correctly handled.
- All eight 2-channel pairs were automatically selected as raw
  (`raw_mask=0xff`, `entropy_raw_mask=0xff`), without forcing raw mode.
- Frame length reached the maximum raw-frame size, 32400 bytes.
- The PSRAM ring wrapped twice during the 1 s test because each frame is much
  larger than the counter16 compressed frame.

## Token mixed span-scan experiment

Implemented a temporary `BENCH_ENCODING_TOKEN_MIXED` path using 64-bit
pair-word symbols. Each token is either:

```text
RAW_WORDS len + u64[len]
RUN_WORDS len + u64 value
```

The first implementation used a per-symbol state machine. It passed
correctness but was too slow on counter16:

```text
counter16 token_mixed=1 old state-machine
frame_len=7558
loads=10003392
encode_us=1263695
verify=ok
```

Then `emit_pair_token_mixed()` was changed to span scanning: detect a full RUN
span or RAW span first, then emit one token for the span. This reduces repeated
token state-machine work.

Counter16 span-scan result:

```text
la_encoder_p4_full_encoder_1s ... input=counter16 token_mixed=1
frame_len=7558 slot_count=4162 initial_rle_mask=0xfb initial_raw_mask=0x04 entropy_raw_mask=0x00
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=18751398 loads=10003392 total_us=1093769 encode_us=955264 dma_us=133934 total_mib_s=16.350 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x00 checksum=0x34eb7065 verify=ok
complete=ok verify=0
```

Random16 span-scan result:

```text
la_encoder_p4_full_encoder_1s ... input=random16 seed=0x12345678 token_mixed=1
frame_len=32416 slot_count=970 initial_rle_mask=0x00 initial_raw_mask=0xff entropy_raw_mask=0x00
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=1579366 encode_us=1328507 dma_us=246158 total_mib_s=48.563 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0x341ef93d verify=ok
complete=ok verify=0
```

Comparison:

```text
counter16 word-RLE baseline:          encode_us=887155  frame_len=7224
counter16 token mixed old:            encode_us=1263695 frame_len=7558
counter16 token mixed span-scan:      encode_us=955264  frame_len=7558

random16 raw fallback baseline:       encode_us=1274239 frame_len=32400
random16 token mixed old:             encode_us=1212471 frame_len=32416
random16 token mixed span-scan:       encode_us=1328507 frame_len=32416
```

Conclusion:

- Span scanning fixes a large part of the counter16 token-mixed overhead
  (`1263695 -> 955264 us`), so the first token-mixed implementation was indeed
  inefficient.
- Counter16 is still slower than the current word-RLE baseline and produces a
  slightly larger frame.
- Random16 became slower with span scanning. For RAW-heavy input, the added
  lookahead/span logic is worse than the simpler old token state machine, and
  both scan the full pair instead of using the existing entropy early-raw path.
- Next useful audit target is adding an early high-entropy RAW-token fast path
  or a mode selector, rather than using one token loop for both RUN-heavy and
  RAW-heavy inputs.

## Pair-word pipeline split module

Added an independent module for testing a two-stage pair-word pipeline without
mixing the logic into the main testbench file:

```text
code/la_encoder/esp32p4_pair_word_bench/main/la_pair_word_pipeline.h
code/la_encoder/esp32p4_pair_word_bench/main/la_pair_word_pipeline.c
```

The module separates:

```text
core A: in-place group-major -> pair-major reorder
core B: encode contiguous pair-major pair-word stream
```

Important constraint update:

- The reorder stage does not allocate a full `pair_words` intermediate buffer.
- It transposes the existing repack raw block in place:

```text
before: group-major
  raw[group * pair_count + pair]

after: pair-major
  raw[pair * group_count + group]
```

- The in-place transpose uses cycle rotation with one byte of temporary data
  and small local counters only.
- A small ready queue is used only to notify the encoder task when a pair-major
  segment is complete; it is not a data buffer.

The encoder stage consumes contiguous pair-major bytes and forms 64-bit
pair-word symbols from adjacent bytes, avoiding the original strided
`load_pair_word()` gather inside the pure encoder.

Dedicated IO markers were added following the hbprobe LA worker marker pattern:

```text
GPIO3: reorder task marker
GPIO4: encode task marker
```

Implementation uses:

```text
driver/dedic_gpio.h
hal/dedic_gpio_cpu_ll.h
dedic_gpio_new_bundle()
dedic_gpio_get_out_mask()
dedic_gpio_cpu_ll_enable_output()
dedic_gpio_cpu_ll_write_mask()
```

Each task initializes its marker bundle on its own pinned core to avoid using a
dedicated GPIO mask from the wrong core.

Verification:

```text
in-place transpose small-matrix simulation:
3x2: pass
4x3: pass
4032x8: pass

python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f680 bytes
build ok
```

## Pair-word pipeline board test

Connected the independent pipeline module to `app_main()` as a one-shot
smoke/benchmark before the existing full-frame test. The main raw block is left
unchanged; the pipeline receives a separate raw copy because its reorder stage
is intentionally in-place.

Build and flash:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x30f00 bytes

python .\flash_pair_word_bench.py -p COM23
flash verify ok
```

Board result with random16 input:

```text
la_encoder_p4_full_encoder_1s ... input=random16 seed=0x12345678 token_mixed=1
pipeline_dual_core ret=0x0 encoded_len=32272 pair_mask=0xff reorder_us=15254 encode_us=441 total_us=16225 tokens=8 raw_tokens=8 run_tokens=0 raw_words=4032 run_words=0 marker_gpio_reorder=3 marker_gpio_encode=4
```

The existing full-frame test still passes after the pipeline smoke test:

```text
frame_len=32416 slot_count=970 initial_rle_mask=0x00 initial_raw_mask=0xff entropy_raw_mask=0x00
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=1580258 encode_us=1328825 dma_us=246594 total_mib_s=48.535 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0x341ef93d verify=ok
complete=ok verify=0
```

Observations:

- The dedicated IO marker setup using GPIO3 for reorder and GPIO4 for encode
  runs without runtime failure.
- Once data is contiguous pair-major, token encoding for random16 is very fast:
  `encode_us=441` for one full DMA block payload.
- The current in-place transpose is the bottleneck: `reorder_us=15254`.
- `encoded_len=32272` is payload-only for eight pair token streams:
  `8 * (2-byte RAW token header + 504 * 8-byte words)`.
- This confirms the split is architecturally useful for the pure encoder stage,
  but the current in-place transpose algorithm is too slow and needs a better
  block-local swap schedule or a hardware/DMA-assisted strategy if this path is
  pursued.

## Direct strided pair-word pipeline test

Replaced the one-shot pipeline smoke path with direct strided pair-word loading
using the original `load_pair_word()` layout. This path does not mutate the raw
DMA block and does not allocate a second raw block.

Build and flash:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x30a80 bytes

python .\flash_pair_word_bench.py -p COM23
flash verify ok
```

Board result with random16 input:

```text
pipeline_strided ret=0x0 encoded_len=32272 pair_mask=0xff reorder_us=0 encode_us=874 total_us=874 tokens=8 raw_tokens=8 run_tokens=0 raw_words=4032 run_words=0 marker_gpio_reorder=3 marker_gpio_encode=4
```

The existing full-frame test still passes:

```text
frame_len=32416 slot_count=970 initial_rle_mask=0x00 initial_raw_mask=0xff entropy_raw_mask=0x00
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=2 bytes=80424096 loads=10003392 total_us=1579453 encode_us=1328880 dma_us=245667 total_mib_s=48.560 last_rle_mask=0x00 last_raw_mask=0xff entropy_raw_mask=0x00 checksum=0x341ef93d verify=ok
complete=ok verify=0
```

Comparison:

```text
in-place transpose + contiguous encode:
  reorder_us=15254 encode_us=441 total_us=16225

direct strided load_pair_word encode:
  reorder_us=0 encode_us=874 total_us=874
```

Conclusion:

- Direct `load_pair_word()` from the hardware repack layout is far faster than
  global in-place transpose for this workload.
- Contiguous encoding is faster once data is already pair-major, but producing
  that pair-major layout in place is much more expensive than the saved encoder
  time.
- The practical next direction is to keep `load_pair_word()` as the main input
  primitive and optimize the token/RLE decision logic around it, not to transpose
  the whole block.

## Counter16 RLE hot path pass

Clarification: `raw_mask=0x04` is not force raw mode. The bench remains in
raw/RLE auto mix mode. For the counter16 pattern, pair index 2 is selected as raw
by the entropy/raw fallback logic, which is why the result shows:

```text
initial_rle_mask=0xfb initial_raw_mask=0x04 entropy_raw_mask=0x04
```

Correction: the reason is not that logical ch4/ch5 have higher sample-level
toggle density than ch0/ch1. They do not. The entropy check compares consecutive
64-bit pair words, and each pair word covers 8 groups = 32 samples. For a
counter16 input, ch0/ch1 and ch2/ch3 toggle inside that 32-sample window but the
32-sample pattern repeats exactly from word to word, so RLE sees no transitions.
Pair2, ch4/ch5, changes at the same scale as the 32-sample word, so every
checked word differs and auto mix chooses raw.

Current bench transition count for counter16, without pair-byte rotation:

```text
pair=0 ch=0/1   sample64_trans=0/63   total_trans=0/503
pair=1 ch=2/3   sample64_trans=0/63   total_trans=0/503
pair=2 ch=4/5   sample64_trans=63/63  total_trans=503/503
pair=3 ch=6/7   sample64_trans=31/63  total_trans=251/503
pair=4 ch=8/9   sample64_trans=7/63   total_trans=62/503
pair=5 ch=10/11 sample64_trans=1/63   total_trans=15/503
pair=6 ch=12/13 sample64_trans=0/63   total_trans=3/503
pair=7 ch=14/15 sample64_trans=0/63   total_trans=0/503
```

There is also a layout caveat: hbprobe has `hbprobe_la_prle_direct_raw_pair()`.
When the runtime PRLE BitScrambler program is valid it returns logical pair
directly; otherwise legacy static captures use a one-pair rotation. Therefore a
mask bit must be interpreted together with the active raw pair mapping, not
blindly as a physical channel pair.

Implemented the agreed counter16-focused optimizations:

1. Removed hot-loop `*loads += 1U` writes from `emit_pair_word_rle()` and now
   accumulates the instrumentation counter locally.
2. Removed the unnecessary `run < UINT32_MAX` guard. A pair has only
   `BENCH_WORD_COUNT=504` words.
3. Removed generic capacity checks from the hot `put_u64_run()` path. The stage
   buffer is sized for the frame and the RLE path still falls back to raw once it
   reaches raw pair length.
4. Kept the common one-byte varint run path as the fall-through path.
5. Marked `load_pair_word_shift_or()` and the small varint/write helpers as
   always-inline IRAM hot-path code.

Build and flash verification:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f660 bytes

python .\flash_pair_word_bench.py -p COM23
flash: ok
```

Board result on ESP32-P4, 1s counter16 test, full encoder flow:

```text
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1030625 total_mib_s=16.585 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
complete=ok verify=0
```

Comparison:

```text
previous no-macro solidified total_us: 1376770
previous fused/unrolled pass total_us: 1198452
current total_us:                    1030625

vs no-macro solidified: about 25.14% faster
vs fused/unrolled pass: about 14.00% faster
```

Remaining likely optimization space:

1. Revisit `entropy_raw_precheck()` with an A/B compile switch. It is bounded,
   but for counter16 it is still extra work before the RLE pass.
2. Inspect generated assembly for `load_pair_word_shift_or()` and
   `emit_pair_word_rle()` to see whether GCC is scheduling the eight byte loads
   well on ESP32-P4.
3. Consider a counter16-specific fast path only after keeping the generic
   hbprobe frame format intact and after validating more input patterns.

## Further optimization analysis

Current disassembly shows only one encoder symbol:

```text
40009960 000006f2 t encode_prle_frame.constprop.0
```

`emit_pair_word_rle()`, `load_pair_word_shift_or()`, `put_u64()` and the small
varint writer have been inlined. However the final symbol is in `.flash.text`,
not `.iram0.text`. Therefore marking only the small callees `IRAM_ATTR` is not
enough after inlining. The complete hot encoder function should be tested with
`IRAM_ATTR`, otherwise instruction fetch still goes through flash/cache during
the 1s encode loop.

Additional optimization candidates, in priority order:

1. Move `encode_prle_frame()` itself to IRAM. This is the highest-value next
   test because the current complete hot function lives in flash after inlining.

2. Add `restrict` to hot encoder pointers (`raw`, `dst`, output fields where
   safe). The encoder currently has many pointer outputs, and the generated
   function still uses a 112-byte stack frame. Reducing aliasing uncertainty may
   help GCC keep more state in registers.

3. Build an A/B switch for DMA2D destination cache sync. `psram_ring` is
   memset and flushed before the timed loop, and CPU does not write the slot
   contents again before DMA. The per-frame destination `C2M` msync may be
   redundant in this benchmark and costs one extra cache operation per frame.
   This must be verified carefully because stale dirty cache lines can corrupt
   DMA results if the assumption is wrong.

4. Reduce DMA2D setup overhead. The current blocking copy path rebuilds
   descriptors, clears the transaction object, enqueues a job, and reconnects
   channels through `on_job_picked` for every frame. For 2481 frames this fixed
   overhead is measurable. A production path could preconfigure channels once
   and only update descriptors/start transfer per frame, or compare against CPU
   memcpy for this 7224-byte frame size.

5. Add a phase timing build switch again, but keep it outside the optimized
   result. The latest result lacks separate encode/DMA timing. Before changing
   DMA/cache behavior, measure `encode_us` and `dma_us` separately for the
   current optimized baseline.

6. Make benchmark instrumentation optional. `loads`, last masks, and per-frame
   result accumulation are useful for validation but are not encoder output. For
   final production timing, compile them out and keep correctness verification
   outside the timed loop.

7. Inspect whether fixed one-byte run varint is enough for the common counter16
   path. Some pairs have runs larger than 127, so the generic varint path cannot
   be removed globally, but pair-local fast handling may reduce branches if more
   real patterns have short runs.

8. Avoid counter16-only precomputed frames. Since the target is real raw block
   encoding, precomputing the frame and patching only sequence/offset would
   improve only this synthetic bench and should not be used as an encoder
   optimization.

## IRAM/restrict/cache-sync/DMA setup pass

Implemented the agreed 5-item optimization pass:

1. Marked the complete `encode_prle_frame()` hot function `IRAM_ATTR`.
2. Added `restrict` qualifiers to the hot encoder input/output pointers.
3. Added `BENCH_DMA2D_SYNC_DST_BEFORE_COPY` for target-side DMA C2M sync A/B.
4. Moved per-frame DMA2D transaction initialization out of the copy hot path:
   the transaction config and wait context are now prepared once before
   `run_1s()`, while each frame only updates descriptors and descriptor
   addresses.
5. Added `BENCH_MEASURE_PHASE_TIMING` and result fields for `encode_us` and
   `dma_us`.

Build verification:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f760 bytes
```

Symbol placement check after adding `IRAM_ATTR` to `encode_prle_frame()`:

```text
4ff01f0e 000006ee t encode_prle_frame.constprop.0
.iram0.text starts at 4ff00000
```

So the complete inlined encoder hot function is now in IRAM.

Board A/B results on ESP32-P4 COM23:

```text
dst_c2m=0
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1024612 encode_us=887182 dma_us=133061 total_mib_s=16.682 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok

dst_c2m=1
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1037050 encode_us=887415 dma_us=145211 total_mib_s=16.482 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
```

Final source is left with:

```text
BENCH_MEASURE_PHASE_TIMING=1
BENCH_DMA2D_SYNC_DST_BEFORE_COPY=0
```

Final board run after restoring `dst_c2m=0`:

```text
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1024992 encode_us=887174 dma_us=133404 total_mib_s=16.676 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
complete=ok verify=0
```

Comparison to the previous optimized result before this pass:

```text
previous total_us: 1030625
current total_us:  1024992
delta:             about 0.55% faster
```

The small net gain means the previous bottleneck is now mostly the RLE scan
itself plus unavoidable DMA copy overhead. `dst_c2m=0` is valid for this bench
because the PSRAM ring is zeroed and flushed before the timed loop and CPU does
not dirty slot contents before DMA writes them. For a production path, this
assumption must be preserved or the destination C2M sync must remain enabled.

## Next optimization search

Current final timing split:

```text
total_us=1024992 encode_us=887174 dma_us=133404
```

The encoder does 3592 pair-word loads per frame:

```text
7 RLE pairs * 504 words = 3528
1 entropy-raw pair * 64 words = 64
total = 3592 pair-word loads/frame
```

Each pair-word load is an 8-byte stride gather: 8 byte loads plus shift/or. This
is now the dominant algorithm cost.

Counter16 pair distribution:

```text
pair0 ch0/1   entropy=false trans64=0/63  runs=1   rle_len=10
pair1 ch2/3   entropy=false trans64=0/63  runs=1   rle_len=10
pair2 ch4/5   entropy=true  trans64=63/63 raw_len=4032
pair3 ch6/7   entropy=false trans64=31/63 runs=252 rle_len=2268
pair4 ch8/9   entropy=false trans64=7/63  runs=63  rle_len=567
pair5 ch10/11 entropy=false trans64=1/63  runs=16  rle_len=144
pair6 ch12/13 entropy=false trans64=0/63  runs=4   rle_len=39
pair7 ch14/15 entropy=false trans64=0/63  runs=1   rle_len=10
```

More optimization candidates:

1. Early entropy decision. With `sample_words=64` and a 3/4 threshold, raw is
   guaranteed once transitions reach 48. For pair2 this happens before the full
   64-word precheck, so the encoder can stop around word 49 instead of word 64.
   This is safe and helps dense pairs.

2. Early non-raw entropy decision. If `transitions + remaining_possible` can no
   longer reach 48, the entropy bookkeeping can stop for the rest of the precheck
   window. The RLE compare still runs, but transition counting and threshold
   logic can be skipped for low-transition pairs.

3. Stable-run fast path after a zero-transition precheck. For pairs whose first
   precheck window has no transition, scan the rest with a simpler loop that only
   checks for the first mismatch. If no mismatch occurs, emit one long run
   directly. This targets pair0, pair1 and pair7 in counter16 and still falls
   back to the normal path on the first mismatch.

4. Avoid writing discardable RLE output during entropy precheck. Current code
   emits RLE while counting transitions; if entropy later chooses raw, those
   writes are discarded. A two-pass precheck avoids wasted writes for dense
   pairs but adds extra loads for RLE pairs. This should be tested only after
   early entropy decision, because the load cost is likely more important than
   the discarded writes.

5. Add per-pair timing counters for one diagnostic build. The expected hot pair
   is pair3 because it has 252 runs and still scans the full 504 words. This
   would confirm whether run emission or gather dominates on P4.

6. A/B CPU memcpy versus DMA2D for the 7224-byte frame copy. Current DMA time is
   about 133 ms for 17.9 MB written, roughly 134 MiB/s including enqueue/wait
   overhead. A CPU copy may or may not beat DMA2D at this frame size; test only
   as a transport comparison, not as an encoder algorithm change.

7. Bigger structural change: process one 64-byte word block across all 8 pairs
   instead of scanning one pair at a time. This would read each 64-byte block
   sequentially and update multiple pair states together. It may reduce cache
   and branch overhead, but it will increase register pressure and code
   complexity. Treat as a separate prototype after smaller loop changes.

8. Disable diagnostic timing for final throughput runs. `esp_timer_get_time()`
   is now called twice per frame for phase timing. Keep it for analysis builds,
   but compile it out for final performance numbers.

## Horizontal 8-pair prototype

Constraint for this pass: do not fit the encoder to the current counter16 test
case. The prototype keeps the raw/RLE auto mix state machine generic for unknown
input waveforms.

Implemented a disabled A/B prototype controlled by:

```text
BENCH_ENCODER_HORIZONTAL
```

The horizontal prototype processes a 64-byte word block across all 8 pairs and
keeps per-pair RLE state. To preserve the existing frame format, it writes each
pair into a fixed 4032-byte scratch slot inside the existing 32400-byte stage
buffer, then compacts the selected raw/RLE payloads into the normal sequential
frame layout.

The approach is functionally correct but slower on ESP32-P4:

```text
horizontal=1
la_encoder_p4_pair_word_bench.bin binary size 0x2fce0 bytes
encode symbol: 4ff01f0e 00000b8a t encode_prle_frame_horizontal.constprop.0
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=3870995 encode_us=3732847 dma_us=133565 total_mib_s=4.416 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
```

Final source was restored to the faster default:

```text
BENCH_ENCODER_HORIZONTAL=0

result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1025324 encode_us=887240 dma_us=133728 total_mib_s=16.670 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
complete=ok verify=0
```

Conclusion: this direct horizontal rewrite is not a useful optimization. The
expected benefit from contiguous 64-byte block access is overwhelmed by:

- per-pair state arrays and mask checks in the hot loop
- fixed per-pair scratch slots
- final payload compaction with `memmove`
- larger IRAM function body and higher register pressure

The prototype is kept behind `BENCH_ENCODER_HORIZONTAL=0` for future reference,
but the active path remains the vertical pair encoder.

DMA2D note: hbprobe already has dedicated PSRAM/DMA2D benchmark code and the
PRLE path uses DMA2D for encoder-owned PSRAM writes above
`HBPROBE_LA_PRLE_DMA2D_MIN_BYTES=4096`. The current frame is 7224 bytes, so the
bench remains aligned with the firmware direction of using DMA2D for this copy
size rather than switching to CPU `memcpy`.

## Pair-word load A/B

Tested an alternative generic loader for `load_pair_word()`:

- baseline: 8 byte loads at `p[0], p[8], ... p[56]`
- tested variant: aligned 32-bit group load plus byte extraction for the target
  pair lane

The tested variant is not input-pattern specific, but it is slower on ESP32-P4:

```text
u32-lane variant
la_encoder_p4_pair_word_bench.bin binary size 0x2f940 bytes
encode symbol: 4ff01f0e 000008bc t encode_prle_frame.constprop.0
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1393525 encode_us=1255714 dma_us=133297 total_mib_s=12.266 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
```

Per instruction, the failed branch was removed immediately instead of keeping it
behind a compile switch. The active source is back to the single proven byte
gather loader.

Final board result after removing the failed branch:

```text
la_encoder_p4_pair_word_bench.bin binary size 0x2f760 bytes
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1025095 encode_us=887270 dma_us=133378 total_mib_s=16.674 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
complete=ok verify=0
```

## Optimization analysis

Current hot path:

```text
encode_prle_frame()
  for each pair: entropy_raw_precheck()
  for each pair:
    emit_pair_word_rle() or emit_pair_raw()
    write_pair_header()
  write frame header
```

The last measured full-flow result before the recent IRAM-only changes was:

```text
frames=2481
bytes=17922744
loads=10023240
encode_us=1400916
encode_avg_us=564.658
encode_ns_per_load=139.767
verify=ok
```

Optimization candidates, highest priority first:

1. Make `entropy_raw_precheck()` optional and benchmark both ways.
   It adds up to 64 pair-word loads per pair before the real encoder. On the
   counter input this is about `8 * 64 = 512` loads per frame. The full RLE path
   is `8 * 504 = 4032` loads, so the precheck is around 12.7% extra load work
   when it does not cause a raw shortcut. For low-entropy or predictable inputs,
   disabling it may be faster. For high-transition inputs, it can save time by
   avoiding the full RLE attempt.

2. Fuse precheck with RLE for a single-pass decision.
   Instead of scanning 64 words first and then scanning the same pair again,
   start RLE directly and track transition density during the first 64 words.
   If the pair is clearly raw, abort early and emit raw. This preserves the
   heuristic but removes duplicate reads for the first sample window.

3. Specialize `varint_put()` / `put_u64_run()` for common run lengths.
   Current `put_u64_run()` always calls generic varint logic. In this encoder,
   most run lengths are likely small enough for 1-byte varints. A fast path like
   `if (run < 128) dst[off++] = run; else varint_put_slow(...)` should reduce
   branches and loop overhead.

4. Move `varint_put()` and `put_u64_run()` to IRAM, or inline the fast path into
   `emit_pair_word_rle()`.
   `emit_pair_word_rle()` is now in IRAM, but it calls `put_u64_run()` and
   `varint_put()`, which are still ordinary functions. Keeping hot callees in
   the same memory region avoids flash-cache dependency and call overhead.

5. Reduce capacity checks in the inner RLE loop.
   `put_u64_run()` checks capacity on every run emission. Since the destination
   stage buffer capacity and worst-case raw fallback threshold are known, the RLE
   loop can use a precomputed end pointer or check less frequently. This should
   be done carefully because malformed frame writes would be hard failures.

6. Keep `offset`, `encoded_len`, `run_count`, and `aborted` local until function
   exit.
   `emit_pair_word_rle()` currently writes through output pointers at several
   points, especially on abort. Returning a compact result struct or writing
   outputs once at the end can reduce memory traffic and aliasing constraints.

7. Replace `load_pair_word_shift_or()` with a target-specific unrolled macro or
   forced-inline body inside `emit_pair_word_rle()`.
   The function is `static inline IRAM_ATTR`, but the compiler may still make
   conservative choices. A macro or always-inline helper can be tested to ensure
   the eight byte loads and shifts are directly in the loop.

8. Use two-word or four-word unrolling in `emit_pair_word_rle()`.
   The loop currently handles one 64-bit pair-word per iteration. Unrolling by
   2 or 4 may reduce branch overhead and improve scheduling for the byte loads.
   This should be measured because larger IRAM code can hurt instruction cache
   locality.

9. Optimize raw fallback copy.
   `emit_pair_raw()` copies one byte per group with stride 8. For raw-heavy
   signals this becomes important. It can be moved to IRAM and unrolled, or raw
   output layout could be generated while scanning if frame format allows it.

10. Avoid rebuilding identical frame header fields every frame.
    Most header fields are constant. Preinitialize a 48-byte header template in
    `stage`, then only patch `sequence`, payload length, and byte offset. This is
    smaller than the RLE cost, but easy and low risk.

11. Avoid per-frame `esp_timer_get_time()` around encode in final performance
    mode.
    Current benchmark timing calls are outside the encoder but inside the 1s
    loop. For production-like throughput testing, measure the whole loop and use
    fewer timer calls to reduce benchmark distortion.

12. Feed changing input blocks for realistic branch behavior.
    Current bench loops over the same repacked block. That is good for comparing
    local code changes, but real LA data changes every DMA block. A test mode
    that rotates several prepared blocks can expose cache and branch behavior
    closer to production.

## Fused precheck and RLE unroll

Implemented the agreed optimization set:

- fused `entropy_raw_precheck()` into `emit_pair_word_rle()` so the first 64
  pair-words are not scanned twice
- removed the standalone `entropy_raw_precheck()` function
- changed RLE scan to 2x unroll after measuring 4x unroll
- added `BENCH_MEASURE_PHASE_TIMING`; final firmware sets it to 0 so the 1s
  loop is timed as a whole without per-frame encode/dma timer calls

Observed effects:

```text
old full-flow reference:
  frames=2481 loads=10023240 encode_us=1400916 total_us=1550738 verify=ok

4x unroll, phase_timing=1:
  frames=2481 loads=8911752 encode_us=1415168 total_us=1566979 verify=ok
  conclusion: worse despite fewer counted loads

2x unroll, phase_timing=1:
  frames=2481 loads=8911752 encode_us=1233325 total_us=1384103 verify=ok
  encode speedup vs old reference: about 12.0%

final 2x unroll, phase_timing=0:
  frames=2481 loads=8911752 total_us=1376086 total_mib_s=12.421 verify=ok
```

The fused path reduces counted pair-word loads from 4040/frame to 3592/frame
for the counter input. The 4x unroll increased code/register pressure on the
ESP32-P4 and was slower; 2x unroll is the retained implementation.

Final app was built and flashed to COM23 successfully. The final binary size:

```text
la_encoder_p4_pair_word_bench.bin binary size 0x2f6e0 bytes
```

## Cleanup after optimization

Solidified the optimized path and removed disabled benchmark code:

- removed `BENCH_MEASURE_PHASE_TIMING`
- removed `#if/#endif` gated per-frame encode/dma timing
- removed `encode_us`, `dma_us`, and phase-timing output fields
- kept only whole-loop timing through `total_us`
- expanded the RLE helper macros directly inside `emit_pair_word_rle()` because
  they depended on local variables and were less readable as macros

Build and flash verification passed on COM23:

```text
la_encoder_p4_pair_word_bench.bin binary size 0x2f530 bytes
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1376770 total_mib_s=12.415 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
complete=ok verify=0
```

Remaining optimization space:

1. Add a one-byte varint fast path in `put_u64_run()`.
   The current RLE writer still calls generic `varint_put()` for every run.
   If most run lengths are below 128, directly writing one byte avoids the
   varint loop and a function call on the hot write path.

2. Move `put_u64_run()` and `varint_put()` to IRAM or inline the common path.
   `emit_pair_word_rle()` is in IRAM, but the run writer helpers are still
   separate callees. This is now the next low-risk hot-path cleanup.

3. Measure raw-heavy inputs before optimizing `emit_pair_raw()`.
   The current counter case has one raw pair (`raw_mask=0x04`). If gray code,
   SPI, or I2C inputs produce more raw pairs, the stride-8 raw copy may become
   important and should be moved to IRAM or unrolled.

4. Replace repeated entropy threshold checks after every word with a single
   check positioned at the 64th word.
   The current expanded code checks `word == sample_words` after each handled
   value. Since `sample_words` is a fixed 64 for this build, the RLE loop can be
   split into a first 64-word section and a remaining section to remove that
   branch from most iterations.

5. Split high-transition early-raw path from normal RLE path.
   The fused path currently maintains transition counters in the normal RLE
   loop. A dedicated first-64-word loop can decide raw/RLE, then continue with a
   simpler RLE loop that no longer tracks entropy.

6. Use prepared multiple input blocks for benchmark realism.
   The current test repeats one block. That is useful for stable microbenchmark
   comparison but optimistic for branch/cache behavior. A ring of prepared input
   blocks can make future measurements closer to real LA capture.

## Run-writer and entropy-loop cleanup

Implemented the next optimization pass:

- `put_u64_run()` is now `static inline IRAM_ATTR`.
- `varint_put()` is now `IRAM_ATTR`.
- `put_u64_run()` has a one-byte varint fast path for `run < 128`.
- `emit_pair_word_rle()` is split into:
  - first `sample_words` section with entropy transition counting
  - one entropy threshold check after that section
  - remaining pure RLE section with no entropy branch
- Removed the previous helper macros and expanded the RLE logic directly in the
  function for readability.

Build and board test:

```text
la_encoder_p4_pair_word_bench.bin binary size 0x2f730 bytes
result name=shift_or duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=17922744 loads=8911752 total_us=1198452 total_mib_s=14.262 last_rle_mask=0xfb last_raw_mask=0x04 entropy_raw_mask=0x04 checksum=0x4f5298a4 verify=ok
complete=ok verify=0
```

Comparison:

```text
previous solidified total_us: 1376770
current total_us:            1198452
improvement:                 about 12.95%
```

Remaining optimization space after this pass:

1. `emit_pair_raw()` is still a plain stride-8 byte copy. If more real inputs
   produce raw pairs, moving it to IRAM and unrolling it should be tested.

2. `write_pair_header()` and `write_frame_header` operations are still outside
   IRAM and rewritten every frame. A preinitialized frame header template could
   reduce small fixed overhead.

3. `load_pair_word_shift_or()` still performs eight byte loads per pair-word.
   The layout is fixed by hardware, but instruction scheduling or hand-written
   target-specific code may still improve this path.

4. The benchmark still repeats one prepared input block. For production
   confidence, add a multi-block test mode with counter/gray/SPI/I2C-like input
   blocks and compare both correctness and timing.

5. The full flow still uses one blocking DMA2D copy per frame. Production could
   overlap encode and DMA with a ping-pong staging buffer, but that changes the
   single-worker timing model and should be measured separately.

## Counter16-focused reassessment

Updated optimization scope:

- Do not optimize `emit_pair_raw()` for now. It is a simple stride copy and is
  not the current counter16 bottleneck.
- Do not pursue frame/pair header templating now. The current code writes header
  fields directly every frame; it is not a prefilled template, but the total
  header volume is tiny compared with the RLE scan.
- Do not add multi-pattern input yet. Keep counter16 as the first stable target.
- Do not test encode/DMA overlap or dual-worker behavior because it changes the
  single-worker model and can compete with other tasks.

Remaining counter16-relevant optimization candidates:

1. Remove per-word `*loads += 1U` writes from the hot loop, or accumulate in a
   local variable and write back once per pair/frame. This counter is benchmark
   instrumentation, not encoder output. Repeated pointer writes can add memory
   traffic and aliasing pressure in `emit_pair_word_rle()`.

2. Remove `run < UINT32_MAX` from the hot compare path. `run` cannot approach
   `UINT32_MAX` because a pair has only `BENCH_WORD_COUNT=504` words. The
   overflow guard is generic but unnecessary for this fixed block geometry.

3. Reduce RLE capacity checks in the hot run writer. The encoder already falls
   back to raw when RLE output reaches `raw_pair_len`. Since the stage buffer is
   sized for the full frame, the per-run generic `capacity` check can likely be
   narrowed to the raw fallback limit or moved out of the common path.

4. Consider branch hints or branch layout for the common RLE case. For counter16,
   `rle_mask=0xfb` and `raw_mask=0x04`, so most pairs are RLE. The code can be
   arranged to keep the RLE path fall-through and the raw/abort cases out of the
   hot path.

5. Keep `load_pair_word_shift_or()` under review. It remains the fundamental
   fixed-layout gather: eight byte loads and shifts per pair-word. Hardware
   layout cannot change, but instruction scheduling or a target-specific
   always-inline form may still matter.

`entropy_raw_precheck()` does not scan every sample in the DMA block. It clamps
the precheck length to `BENCH_ENTROPY_SAMPLE_WORDS=64` pair-words. One pair-word
covers 8 groups, and each group contains 4 samples, so the precheck looks at at
most 64 * 8 * 4 = 2048 samples per pair. The full block is 4032 groups, or
16128 samples.

Current assessment: the precheck is useful if the input has high transition
density because it can skip the full RLE attempt for that pair. For low-entropy
signals such as the counter test, it is extra work, but bounded to 64 loads per
pair and much smaller than a full pair scan of 504 loads. It is a good candidate
for a separate A/B switch if we want to measure whether removing it helps the
common hbprobe workloads.

## Direct shift loader

Removed the old `load_fn` function-pointer plumbing. The encoder path now calls
the single target loader directly:

```text
load_pair_word_shift_or()
```

The loader is marked with `IRAM_ATTR` and `esp_attr.h` is included explicitly.

Build-only verification passed after the change:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f630 bytes
```

## Flash script

Added a one-command COM23 flash script:

```text
code/la_encoder/esp32p4_pair_word_bench/flash_com23.bat
```

It changes to the project directory and runs:

```text
python flash_pair_word_bench.py -p COM23
```

The script returns exit code 0 on successful build+flash and nonzero on failure.

## IRAM hot path update

Moved additional encoder hot-path functions to IRAM:

```text
emit_pair_word_rle()
put_u16()
put_u32()
put_u64()
```

`put_u16()` and `put_u32()` are now `static inline` with `IRAM_ATTR`; `put_u64()`
is `IRAM_ATTR` and uses the inline 32-bit stores.

Build-only verification passed:

```text
python .\flash_pair_word_bench.py --build-only
la_encoder_p4_pair_word_bench.bin binary size 0x2f630 bytes
```
