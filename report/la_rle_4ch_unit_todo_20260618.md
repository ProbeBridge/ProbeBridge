# LA RLE 4ch Unit TODO, 2026-06-18

## Idea

Evaluate a 4-channel RLE unit for the 16ch/4s BitScrambler layout.

Current realtime PRLE candidate uses 2-channel pair units:

- one pair unit covers `2ch * 4 samples = 8 bits = 1 byte`
- eight pair bytes are gathered into one `u64` RLE compare/emission unit
- 16 channels become 8 independent pair streams

The proposed variant groups 4 channels:

- one 4ch unit covers `4ch * 4 samples = 16 bits = 2 bytes`
- four 4ch units can be gathered into one `u64`
- 16 channels become 4 independent 4ch streams

This should roughly halve the RLE stream count and loop/control overhead
compared with 8 pair streams.

## Expected Tradeoff

Pros:

- Fewer logical streams: 4 instead of 8.
- Fewer per-stream headers and policy decisions.
- Fewer inner-loop iterations for the same raw block.
- Potentially lower per-block encode latency than 2ch pair RLE.

Cons:

- Compression ratio can drop when unrelated high-entropy and low-entropy
  signals are grouped into the same 4ch unit.
- RAW fallback becomes coarser: one bad lane can force a larger unit raw.
- Host decoder and PRLE frame metadata need a new unit-layout flag.

## Product-Level Mitigation

This can be made useful by adding a physical-channel to logical-channel table:

- `phy_ch -> logic_ch` remap in P4 firmware
- grouping policy chosen by expected signal entropy
- put related/high-toggle signals together
- keep low-entropy or sparse signals together
- avoid mixing always-dense clocks with sparse protocol/data lines unless
  the user profile explicitly chooses that tradeoff

The table can be profile-driven. For known probes or protocol modes, the P4 can
select a layout that improves compression before RLE runs.

## Proposed Benchmark

Add benchmark-only `la-word-rle-bench` paths first, without changing production
streaming:

1. `quad-word-direct`
   - 4ch unit, single-core.
2. `quad-word-direct-dual-entropy`
   - 4ch unit, two-core split over 4 unit streams.
3. Compare against existing:
   - `pair-word-direct`
   - `pair-word-direct-dual-entropy`

Use the same block and patterns:

- raw block: `32320 B`
- sample rate: `40 MHz`
- active channels: `16`
- dense SPI-like: `10 MHz`, `64B` burst, `8-bit` gap
- sparse SPI-like: `1 MHz`, `16B` burst, `128-bit` gap
- current hardware loopback/counter pattern if wiring is available

Report:

- avg/max encode time
- frame size
- compression ratio
- realtime margin against `404 us/block`
- RLE/RAW forced unit count

## Acceptance Criteria

This direction is worth moving toward production only if:

- latency improves meaningfully over 2ch pair RLE, ideally below `200 us/block`
  in the isolated benchmark;
- compression loss is acceptable on realistic signal groupings;
- the channel remap table can recover most lost compression for known LA use
  cases.

## Deferred

Do not implement this in the current live PRLE path today. First validate it as
a pure benchmark and then decide whether the PRLE frame format should gain a
4ch-unit layout flag.

