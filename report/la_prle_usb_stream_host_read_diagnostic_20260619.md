# LA PRLE USB Stream Host Read Diagnostic

Date: 2026-06-19
Base commit: `62e3dd2 report: validate prle block product baseline`

## Goal

Test real 2-EP USB streaming for the current 40 MHz direct-internal-block PRLE
product path, and determine whether active EP0 status polling is the reason
real USB streaming is far slower than fake USB.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Host Change

`la-parlio-rle-psram-bench --stream-usb` can now be combined with
`--no-active-status-poll`.

When this option is used and stream USB is active, the host:

1. Starts the PRLE stream.
2. Reads only LA EP IN endpoints during the expected active capture window.
3. Avoids EP0 status polling during that active window.
4. Takes status after the expected capture duration.
5. Stops/drains as before.

This is a diagnostic host change only. It does not change firmware, endpoint
descriptors, PRLE encoding, or the device USB stream implementation.

## Test Setup

Pattern:

```text
la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000
```

Common PRLE command:

```text
la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge pos \
  --sample-rate 40000000 \
  --active-channels 16 \
  --seconds 0.2 \
  --payload-bytes 193920 \
  --psram-buffer-bytes 8388608 \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-chunk-size 65024
```

Logs:

- `capture/prle_usb_product_stream_20260619/counter8clk_40m_0p2s_usb2ep.log`
- `capture/prle_usb_product_stream_20260619/counter8clk_40m_0p2s_usb2ep_nopoll.log`
- `capture/prle_usb_product_stream_20260619/counter8clk_40m_0p2s_usb2ep_nopoll_50ms.log`

## Results

| Case | stream timeout | active EP0 poll | host payload rate | device USB rate | submit/complete | psram_overflow | block_overflow | notes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| baseline | 50 ms | yes | 8.67 MB/s | 8.71 MB/s | 129 / 129 | 1098 | 366 | full reads, slow |
| no-poll | 1 ms | no | 6.92 MB/s | 6.95 MB/s | 129 / 129 | 1098 | 366 | many short reads, parser not block-safe |
| no-poll | 50 ms | no | 7.12 MB/s | 7.15 MB/s | 129 / 129 | 1098 | 366 | full reads, still slow |

Device-side common result:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=1098`
- `psram_block_overflow_count=366`
- `direct_completed_blocks=495`
- `direct_encoded_blocks=495`
- only `129` fixed PSRAM blocks were finalized and streamed before the ring
  filled

## Interpretation

Avoiding active EP0 status polling did not materially improve real USB stream
throughput. The no-poll 50 ms run still transfers only about 7 MB/s.

The 1 ms timeout run is not usable for PRLE block parsing because PyUSB returns
many short reads. The current PRLE stream parser assumes one bulk read equals
one fixed PSRAM block, so short reads produce `bad_headers` and sequence noise.

Fake USB on the same direct-internal-block path completed about 128 MB/s, so the
encode/PSRAM producer path is not the limit for this test. The problem is the
current real USB host/device stream consumption path:

- PRLE stream host reader uses synchronous PyUSB bulk reads.
- It does not use the existing high-throughput `python-libusb1` async reader
  used by `la-ep-in-bench`.
- It does not reassemble fragmented fixed blocks when short reads occur.
- Device block ring fills while the host drains only about 7-9 MB/s.

## Conclusion

EP0 active status polling is not the primary cause of the 40 MHz real PRLE USB
failure.

The next implementation task should replace the PRLE stream host reader with an
async libusb1 reader and fixed-block reassembler:

1. submit multiple async IN transfers per endpoint
2. collect completions without blocking on either endpoint
3. reassemble 65024-byte PRLE blocks from arbitrary chunk boundaries
4. validate block headers and sequence order after reassembly
5. retest the same 40 MHz direct-internal-block run

Until that exists, the current 40 MHz PRLE product path is validated with fake
USB only, not real USB streaming.
