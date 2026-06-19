# Segmented direct raw-buffer design note - 2026-06-19

Base commit: `75d723a docs: define la product summary contract`

## Goal

Determine the next safe implementation path for using most PSRAM in
high-entropy raw-buffer LA capture without mounting one giant PARLIO/GDMA
payload.

## Current finding

The current direct raw-buffer path is:

```text
PARLIO RX + BitScrambler
-> indirect_mount=false
-> one app-owned PSRAM payload
-> PARLIO/GDMA descriptor ring over that payload
-> on_partial_receive records edata offset/length segments
-> stop
-> host reads the valid logical segment window
```

The existing `s_raw_mem_direct_segments[]` table is not a multi-payload storage
ring. It records callback-visible slices inside one payload so the host can
read back data in correct logical order after DMA address wrapping.

Relevant firmware locations:

- `code/hbprobe/main/hbprobe_la.c`
  - `hbprobe_la_raw_mem_direct_segment_t`
  - `s_raw_mem_direct_payload`
  - `s_raw_mem_direct_segments[]`
  - `hbprobe_la_bench_rx_start()`
  - `parlio_rx_unit_receive(s_rx_unit, receive_payload, bench_rx_bytes, ...)`
  - `HBPROBE_REQ_LA_RAW_MEM_READ`

## Why 30 MiB monolithic raw payload is not the product solution

A 30 MiB direct PSRAM raw payload attempts to mount roughly:

```text
ceil(31457280 / 4095) = 7682 descriptors
```

The current firmware guard rejects descriptor count above
`HBPROBE_LA_RAW_MEM_DIRECT_SETUP_DESC_GUARD = 4096`. The failed high-entropy
product test returned:

```text
setup_stage=3
setup_error=0x106
estimated_descriptors=7682
first_callback_seen=0
```

This is setup/link size failure, not PARLIO receive bandwidth failure.

The tested safe high-entropy product smoke uses the existing 4 MiB direct
payload:

```text
payload=4 MiB
target=400000 bytes
40 MHz x 16ch counter16
rx_overflow=0
edata_out_of_range=0
descriptor_wrap_count=0
result=bounded_complete
```

## Public API limitation

The public `parlio_rx_unit_receive()` call takes one payload pointer and one
payload length. With `indirect_mount=false`, the driver mounts the supplied
payload into GDMA descriptors. It does not expose an app-owned list of multiple
payload segments that can be individually owned/recycled.

Therefore a true segmented direct raw capture cannot be implemented cleanly as
only a host option. It needs one of these firmware/driver designs.

## Candidate designs

### A. Conservative product path now

Keep high-entropy raw-buffer product capture on the current monolithic payload,
default 4 MiB, with explicit `--payload-bytes` override up to known-good sizes.

Pros:

- already works
- no firmware risk
- safe bounded readback semantics already exist

Cons:

- high-entropy raw depth is limited until segmented mode exists
- 30 MiB product storage applies only to PRLE ring, not raw

This is the current committed behavior.

### B. Driver-level segmented payload ring

Patch/localize PARLIO RX driver to accept or internally build a GDMA ring across
multiple app-owned PSRAM segments, for example:

```text
segment[0] = 512 KiB or 1 MiB
segment[1] = 512 KiB or 1 MiB
...
segment[N-1]
descriptor ring links across segments
```

Firmware would report:

- segment index
- segment offset
- callback logical byte position
- wrap count
- stop reason

Pros:

- can use most PSRAM for high-entropy raw capture
- still zero-copy from PARLIO/GDMA into PSRAM
- descriptor count per segment is bounded

Cons:

- requires local IDF/PARLIO driver changes or a lower-level PARLIO/GDMA mount
  path
- still no block ownership while capture is running; it is bounded burst
  storage, not streaming ownership

### C. Repeated receive rearm

Use multiple smaller public `parlio_rx_unit_receive()` calls and rotate payload
buffers from ISR/task.

Rejected for product high-rate LA:

- current no-gap path depends on `partial_rx_en=true`, infinite transaction,
  no `receive_from_isr()` rearm
- rearm risks RX clock/data gaps

### D. Copy-to-PSRAM staging

Receive into internal DMA buffer and copy into PSRAM segment ring.

Rejected as the primary 40 MHz x 16ch raw product path:

- previous copy-to-PSRAM testing was below the theoretical 80 MB/s input rate
- consumes CPU/AXI bandwidth that should be reserved for PRLE/SWD/bridge work

## Recommended next implementation

Do not change the current product path again until the segmented design is
implemented behind a benchmark-only mode.

Add benchmark mode first:

```text
RAW_MEM_DIRECT_PSRAM_SEGMENTED
```

Initial constraints:

- segment size: 1 MiB
- segment count: 4, 8, 16, 24, 30 if PSRAM allows
- target bytes <= total segment bytes minus guard
- no USB streaming while capture is active
- same `partial_rx_en=true`
- same external clock options
- host readback by logical segment table after stop

Pass criteria:

- 40 MHz x 16ch counter16
- target 4 MiB, 8 MiB, 16 MiB, then near 30 MiB
- `rx_overflow=0`
- `edata_out_of_range=0`
- no unsafe overwrite before stop
- host raw-to-SR decode succeeds for first/trigger/last windows

If public PARLIO API cannot mount a multi-segment descriptor ring without
rearm, implement this in a local PARLIO RX driver patch or a dedicated lower
level PARLIO/GDMA path. Do not hide it behind `--payload-bytes 30MiB` until it
passes.

## Product implication

Current product claim should be:

- PRLE low-entropy storage: 30 MiB PSRAM ring default
- high-entropy raw-buffer storage: bounded direct raw payload, currently 4 MiB
  default, larger only when explicitly tested
- future product goal: segmented direct raw-buffer capture using most PSRAM
