# ESP32-P4 BitScrambler loopback pair-major8 benchmark

Date: 2026-06-24

## Goal

Test whether BitScrambler loopback can produce time-continuous pair-major data directly:

```text
pair0: group0 group1 ... group4031
pair1: group0 group1 ... group4031
...
pair7: group0 group1 ... group4031
```

This layout lets the token/mix encoder read each pair as contiguous bytes, without CPU `load_pair_word` gather.

The hbprobe firmware code was not modified.

## Route

New route directory:

- `code/la_encoder/esp32p4_pair_word_bench/main/bs_loopback_pair_major8/`

Implementation:

- 8 independent BitScrambler programs, one per pair.
- Each pass reads the same 32256B sample-major input block.
- Each pass writes one pair row.
- Row layout: `4096B` stride, first `4032B` valid, `64B` slack for loopback EOF/output alignment.
- Final output storage: `8 * 4096 = 32768B`.

The working BitScrambler program shape is:

```text
cfg prefetch false
cfg eof_on downstream
cfg trailing_bytes 0

loop:
    read 32
    read 32
    set selected 8 pair bits
    write 8
    jmp loop
```

The earlier `prefetch true` two-instruction shape (`write8/read32`, `read32/jmp`) filled the 4096B output row and timed out waiting for loopback EOF, both with downstream and upstream EOF configs. Moving to explicit `read32/read32/write8` fixed EOF.

## Test Configuration

- Board: ESP32-P4 on COM23
- Build: `-O3`
- Input: random 16-bit sample-major data
- Real hbprobe block size: 32256 bytes
- Groups per block: 4032
- Samples per block: 16128
- Test duration model: 1 second at 40 MHz
- Frame count: 2481 blocks
- Passes per block: 8
- Total loopback transactions: 19848
- BitScrambler attach: `GPSPI2` loopback

## Serial Result

Key UART lines:

```text
la_encoder_p4_bs_loopback_pair_major8 duration_us=1000000 frame_count=2481 block_bytes=32256 groups=4032 samples=16128 speed_opt=1 input=random16 seed=0x12345678 route=bs_loopback_pair_major8 passes=8 sample_major_in=1 pair_major_out=1 loopback_input_bytes=32264 guard_bytes=8 row_stride=4096 row_valid=4032 row_slack=64 output_bytes=32768
bs_pair_major8_last_bytes_written p0=4033 p1=4033 p2=4033 p3=4033 p4=4033 p5=4033 p6=4033 p7=4033 row_stride=4096 valid_row_bytes=4032 row_slack=64
bs_pair_major8_phase_us load=212967 run=2252151 total=2498244
run_done name=bs_loopback_pair_major8 err=0x0
result name=bs_loopback_pair_major8 duration_us=1000000 ring_bytes=31457280 frames=2481 wraps=0 bytes=80027136 loads=19848 total_us=2498244 ppa_us=212967 encode_us=0 dma_us=2252151 total_mib_s=30.549 checksum=0xf8107c33 verify=ok
complete=ok verify=0 avg_ns_per_block=1006950 avg_run_ns_per_pass=113469 avg_load_ns_per_pass=10729
```

## Conclusion

The route is functionally correct but not useful as the main 40 MHz path.

- Repack time: about `1007 us/block`.
- 40 MHz block budget: about `403 us/block`.
- The output is the desired time-continuous pair-major format.
- The cost is too high because each of 8 passes rereads the full 32256B input block.
- Per pass run time is about `113 us`, close to the previous single-pass tile benchmark, so the bottleneck is the required 8 passes, not the bit packing logic.

This confirms that "pure BitScrambler full pair-major by 8 passes" should not be the next main route. A single-pass BitScrambler tile route remains much faster, but it keeps group-major layout and still needs either encoder-side strided reads or another reorder mechanism.
