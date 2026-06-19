# LA Product Raw Buffer RX Node Default

Date: 2026-06-19

Base commit: `f00f70a tools: bind local p4 ports by serial`

## Scope

This patch adjusts only the host product governor for high-entropy direct
raw-buffer capture. It does not change firmware, PRLE encoding, USB streaming,
BitScrambler, or the LA frame protocol.

## Reason

`la-capture` now routes through the product governor by default. When the
entropy probe selects high-entropy direct PSRAM raw-buffer capture, the inherited
raw-memory benchmark default was still:

```text
rx_bytes = 4096
```

On the local 40MHz Gray16 two-board setup this produced a valid capture, but the
active callback-window rate was only about:

```text
39.4 MB/s
```

The validated direct-PSRAM path uses larger receive nodes. With:

```text
rx_bytes = 32768
```

the same product capture reached about:

```text
76.1 MB/s
```

for an 80MB/s theoretical 40MHz x 16ch input.

## Change

Added:

```python
LA_RAW_PRODUCT_RX_BYTES = 32768
```

In `la_capture_auto()`, when high entropy selects direct raw-buffer capture, the
host now promotes the inherited default `4096` to `32768`:

```python
if int(raw_args.rx_bytes) == 4096:
    raw_args.rx_bytes = LA_RAW_PRODUCT_RX_BYTES
```

The lower-level benchmark commands keep their existing default. This is a
product-governor default, not a global benchmark behavior change.

The `entropy-decision` line now prints `rx_bytes` so the chosen value is visible
before capture starts.

## Validation

TX source:

```text
ESP32-P4 TX testbench
gray16 40000000 1 1
TX GPIO17 -> HB LA GPIO16
TX shifts on positive edge; HB samples external clock negative edge
```

Command after the patch, without passing `--rx-bytes`:

```text
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 \
  --seconds 0.02 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --entropy-probe-bytes 65536 \
  --stream-drain-seconds 1 \
  --summary-json capture/hb_product_gray16_40m_default_rx_smoke_20260619.json \
  --timeout-ms 10000 \
  --quiet
```

Result:

```text
entropy-decision ... mode=direct-psram-raw-buffer ... rx_bytes=32768
capture-governor-result: class=bounded_full selected_mode=direct-psram-raw-buffer
```

Key counters:

| Field | Value |
| --- | ---: |
| raw_mem_rx_bytes | 32768 |
| raw_mem_theoretical_bytes_per_sec | 80000000 |
| raw_mem_callback_window_bytes_per_sec | 76154332 |
| raw_mem_capture_done | 1 |
| rx_overflow | 0 |
| raw_mem_edata_out_of_range_count | 0 |
| raw_mem_descriptor_wrap_count | 0 |
| raw_mem_buffer_overflow | 0 |
| result_class | bounded_full |

The result is `bounded_full` because the default 4MB payload and 3MB stop guard
clamp a requested 1.6MB capture to a safe 1MB bounded burst. The saved burst is
valid and no front-end overflow occurred.

## Notes

`raw_mem_bytes_per_sec` and start-to-done rates include setup/stop overhead and
are expected to be lower on short captures. The callback-window rate is the
relevant active receive throughput metric for this check.

## Next Step

Use this product default while validating larger default payloads or product
UI/driver controls for capture depth. For longer 40MHz captures, increase
`--payload-bytes` and keep `--target-bytes <= payload_bytes - guard`.
