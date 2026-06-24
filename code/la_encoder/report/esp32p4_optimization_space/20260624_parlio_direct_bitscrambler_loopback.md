# PARLIO direct DMA RAM + Bitscrambler loopback analysis

Date: 2026-06-24

## Updated premise

Instead of using the RX Bitscrambler in the live PARLIO path, live capture can write 16-bit sample-major data directly into DMA-capable RAM. A RAM-to-RAM Bitscrambler loopback stage can then process the completed block while PARLIO captures the next block.

This avoids the earlier objection that the live PARLIO RX Bitscrambler cannot be reprogrammed repeatedly during capture.

## Feasibility

This is feasible as a benchmark route:

```text
block N+1: PARLIO direct DMA capture, no RX Bitscrambler
block N:   Bitscrambler loopback RAM-to-RAM transform
block N-1: CPU encoder
```

ESP-IDF provides `bitscrambler_loopback_run()`. It claims TX+RX Bitscrambler channels and uses GDMA, but it can attach to an unused peripheral such as GPSPI2, leaving PARLIO direct DMA as the live capture input path.

The current hbprobe raw-direct mode is not exactly this route: it still starts the RX Bitscrambler before `parlio_rx_unit_receive()`. A new benchmark route should explicitly test PARLIO direct without RX Bitscrambler, then loopback Bitscrambler after each completed block.

## Constraint

At 40 MHz:

```text
32256 bytes/block = 16128 samples = 403.2 us/block
```

For steady-state live capture, each stage must stay below about `403 us/block`, or the pipeline will accumulate backlog.

## Compression concern

The loopback stage should not create independent tile-compression boundaries. To preserve compression ratio:

```text
tile = transport/reorder unit only
pair = compression state unit
```

The encoder must keep persistent state per pair across all tiles in the block:

```text
pair_state[8] = {current, run_len, pending_raw, output_offset, ...}
```

Then tile boundaries do not terminate RUN tokens and do not force RAW flushes.

## Useful loopback output target

If Bitscrambler loopback only reproduces the current RX Bitscrambler output:

```text
group0: pair0..pair7
group1: pair0..pair7
```

then it adds cost without solving the gather problem.

The valuable target is a micro-tile layout:

```text
tile0: pair0 group0..k, pair1 group0..k, ... pair7 group0..k
tile1: pair0 group(k+1).., pair1 group(k+1).., ...
```

The tile size depends on how much input lookahead the Bitscrambler instruction model can handle. This must be tested.

## Next benchmark

Add a new independent route:

```text
main/bs_loopback_tile/
```

Test stages:

1. Feed generated 16-bit sample-major counter/random data in RAM.
2. Run Bitscrambler loopback to transform sample-major to candidate tile-major layout.
3. Verify output against expected pair/time mapping.
4. Measure loopback time per `32256`-byte block.
5. If under `403 us/block`, connect a per-pair streaming token encoder that carries state across tiles.

## Conclusion

PARLIO direct DMA RAM plus Bitscrambler RAM-to-RAM is a valid and important route to test. It only helps if the loopback program can produce a tile layout that preserves pair time continuity enough for a streaming per-pair encoder. It should be benchmarked before more PPA layout experiments.
