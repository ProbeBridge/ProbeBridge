# ESP32-P4 BitScrambler loopback tile reorder benchmark

Date: 2026-06-24

## Route

New code route:

- `code/la_encoder/esp32p4_pair_word_bench/main/bs_loopback_tile/bs_loopback_tile_benchmark.c`
- `code/la_encoder/esp32p4_pair_word_bench/main/bs_loopback_tile/bs_loopback_16ch_4s_pair_bytes.bsasm`

This route tests PARLIO-direct-style sample-major 16-bit data in DMA RAM, then runs BitScrambler RAM-to-RAM loopback to produce the same 4-sample pair-byte layout used by the existing hbprobe BitScrambler RX program.

The hbprobe firmware code was not modified.

## Test Configuration

- Board: ESP32-P4 on COM23
- Build: `-O3`
- Input: random 16-bit sample-major data
- Real hbprobe block size: 32256 bytes
- Groups per block: 4032
- Samples per block: 16128
- Test duration model: 1 second at 40 MHz
- Frame count: 2481 blocks
- BitScrambler attach: `GPSPI2` loopback
- BitScrambler program: 3 instructions, `prefetch true`, `eof_on downstream`, `trailing_bytes 0`

## EOF/Flush Handling

Exact `32256B input -> 32256B output` did not produce a clean loopback EOF:

- No input guard: completed early with `bytes_written=32249`, missing 7 bytes.
- 8B input guard, exact 32256B output buffer: wrote 32256B but timed out waiting for EOF.

Working configuration:

- Loopback input length: `32256 + 8 = 32264` bytes
- Loopback output buffer length: `32256 + 64 = 32320` bytes, cache-line aligned
- Driver reported `bytes_written=32257`
- Verification compares only the first real 32256 bytes against expected output.

This means per-block loopback currently needs an 8B input guard and output slack for EOF. The real data layout is unchanged; the extra bytes are only for BitScrambler loopback transaction termination.

## Serial Result

Key UART lines:

```text
la_encoder_p4_bs_loopback_tile duration_us=1000000 frame_count=2481 block_bytes=32256 groups=4032 samples=16128 speed_opt=1 input=random16 seed=0x12345678 route=bs_loopback_tile tile_groups=1 sample_major_in=1 pair_byte_out=1 loopback_input_bytes=32264 guard_bytes=8 loopback_output_bytes=32320 output_slack_bytes=64
bs_loopback_last_bytes_written=32257 output_bytes=32320 slack_bytes=64
run_done name=bs_loopback_16ch_4s_pair_bytes err=0x0
result name=bs_loopback_16ch_4s_pair_bytes duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=80027136 loads=0 total_us=311167 ppa_us=0 encode_us=0 dma_us=311167 total_mib_s=245.270 checksum=0x9e992495 verify=ok
complete=ok verify=0 avg_ns_per_block=125419
```

## Conclusion

BitScrambler RAM-to-RAM tile reorder is functional and much faster than the measured PPA transpose route:

- Average reorder time: about `125 us/block`
- Effective throughput: about `245 MiB/s`
- Verification passed for random input over 2481 blocks.

Remaining integration issue: handle the BitScrambler loopback EOF/guard bytes cleanly for a continuous live capture pipeline, either by processing a continuous DMA buffer with lookahead or by carrying the small transaction boundary residue between blocks.
