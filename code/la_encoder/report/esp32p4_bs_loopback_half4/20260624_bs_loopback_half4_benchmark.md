# ESP32-P4 BitScrambler half4 benchmark

Date: 2026-06-24

## Goal

Test a sub-3-pass BitScrambler RAM-to-RAM layout that reduces CPU pair extraction cost without requiring full pair-major output.

The target layout splits 8 pairs into two 4-pair streams:

```text
half0:
  group0: pair0 pair1 pair2 pair3
  group1: pair0 pair1 pair2 pair3
  ...

half1:
  group0: pair4 pair5 pair6 pair7
  group1: pair4 pair5 pair6 pair7
  ...
```

This still is not full pair-major, but CPU can load 8 groups at once and produce four `u64` pair words from 8 contiguous `u32` group words.

The hbprobe firmware code was not modified.

## Route

New route directory:

- `code/la_encoder/esp32p4_pair_word_bench/main/bs_loopback_half4/`

Implementation:

- `bs_half0_16ch_4s_half4.bsasm`: extracts pair0..pair3.
- `bs_half1_16ch_4s_half4.bsasm`: extracts pair4..pair7.
- `bs_loopback_half4_benchmark.c`: runs three tests:
  - serial 2-pass BitScrambler repack
  - CPU half4 load-only
  - dual-core pipeline: BitScrambler repack task + CPU load-only task

Layout sizes:

- Input block: `32256B`
- Input guard: `8B`
- Half valid bytes: `16128B`
- Half stride: `16192B`
- Output block storage: `32384B`

## EOF Note

Exact `32256B` input with `prefetch false` wrote only `16125B` for half0. Adding an 8-byte input guard made each pass write `16129B`; the first `16128B` are valid and verified. This matches the earlier loopback behavior where a small guard/slack is needed for clean transaction termination.

## Serial Result

Key UART lines:

```text
la_encoder_p4_bs_loopback_half4 duration_us=1000000 frame_count=2481 block_bytes=32256 groups=4032 samples=16128 speed_opt=1 input=random16 seed=0x12345678 route=bs_loopback_half4 passes=2 input_bytes=32264 input_guard=8 half_valid=16128 half_stride=16192 block_out=32384

half4_repack_last_bytes h0=16129 h1=16129 stride=16192 valid=16128
half4_repack_phase_us program=53349 run=590298 total=652340
complete_repack=ok verify=0 avg_ns_per_block=262934 avg_run_ns_per_pass=118963 avg_program_ns_per_pass=10751

complete_load=ok avg_ns_per_block=318330 avg_ns_per_half_word_batch=315

half4_pipeline_producer frames=2481 program_us=53316 run_us=594014 last_buf=0 last_block=2 h0=16129 h1=16129 status=0x0
half4_pipeline_consumer frames=2481 load_us=794039 status=0x0
complete_pipeline=ok verify=0 avg_ns_per_block=325774 avg_bs_run_ns_per_pass=119712 avg_load_ns_per_block=320047
```

## Interpretation

The half4 route is functionally correct and confirms that repack and CPU extraction can overlap:

- Serial repack: about `263 us/block`
- CPU load-only: about `318 us/block`
- Pipeline repack + load-only: about `326 us/block`
- 40 MHz block budget: about `403 us/block`

This is materially better than the 8-pass pair-major route (`~1007 us/block`) and avoids the old full 8-pair group-major extraction cost. However, the CPU side still spends about `318 us/block` just forming `u64` pair words. That leaves only about `77 us/block` for token/RLE encode and PSRAM write if targeting 40 MHz on one CPU encoder path.

## Next Step

The next useful test is not more BitScrambler layout work; it is to attach token/mix encode to this half4 loader and measure the real CPU budget. If it misses 403 us/block, optimize the half4 loader/encoder together so token generation consumes the four loaded `u64` values directly without extra per-pair passes or intermediate stores.
