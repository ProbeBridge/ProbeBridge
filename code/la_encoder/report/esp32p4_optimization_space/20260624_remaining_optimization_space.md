# ESP32-P4 LA encoder remaining optimization space

Date: 2026-06-24

## Baseline facts from current reports

- PPA-only RGB565 narrow, `groups_per_row=2`: about `525 us/block` after removing redundant output clear/cache sync.
- PPA-only RGB565 wider, `groups_per_row=63`: about `371 us/block`.
- Full pipeline with wider PPA row/lane direct token encode gets slower because stream count grows:
  - `groups_per_row=8`: `row_lanes=64`, `frame_len=33200`, `encode_us=1429899`.
  - `groups_per_row=28`: `row_lanes=224`, `frame_len=35440`, `encode_us=1519742`.
  - `groups_per_row=63`: `row_lanes=504`, `frame_len=39360`, `encode_us=1651621`.
- PPA semaphore wait to poll wait saves only about `0.44 us/block`.
- Fast SRM via DMA2D enqueue is not faster than the public PPA route.
- DMA2D-only column gather is correct but only about `7.56 MiB/s`, about `4068 us/block`, because it needs 8 M2M transactions per block.

## Highest-value optimization candidates

1. Wider-pixel PPA layout with low stream count.

   RGB565 reduces the native `8-byte group` to four 16-bit pixels. A 32-bit pixel format route could pack four pair bytes per pixel, cutting pixel count by another 2x while keeping the encoded stream count low. The key requirement is that the PPA output byte order is stable and the host verifier/decoder can map byte lanes back to native raw. This should be tested as an independent route, for example `ppa_rgba8888_only` and then `ppa_rgba8888_pipeline`.

2. PPA-wide geometry plus grouped token stream.

   The `groups_per_row=63` PPA-only result proves the PPA engine is faster on wider images. The current full pipeline loses that gain because it creates one token stream per output row byte-lane. A better route is to keep wide PPA geometry but encode several row/lane streams under one stream header/state machine, or define a host-side decode layout that lets one token stream cover multiple lanes. This changes frame layout, not hardware input layout.

3. Native-layout token stream without reorder.

   Encode each native `8-byte group` as one contiguous 64-bit symbol. This eliminates PPA/reorder entirely and uses simple contiguous loads. It will likely reduce CPU cost sharply, but compression ratio can be worse because all 16 channels are mixed into one symbol. This route is valid only if frame format/host decode accepts native-layout token streams.

4. Descriptor/batch PPA direct path.

   The current fast SRM route still goes through DMA2D enqueue per block, and the public route still has per-transaction setup. A lower-level route with prebuilt descriptors and direct start could help only if it can be made functionally correct. Previous direct DMA2D LL start did not complete, so this is a higher-risk route.

5. Encoder-side loop cleanup after the layout is fixed.

   Once the reorder/layout path is chosen, optimize the hot token encoder:
   - split high-entropy RAW-span copying from RUN-span detection more aggressively;
   - specialize no-RUN/high-entropy blocks to a single RAW token when the frame format allows it;
   - reduce per-stream pair header writes when grouped streams are used;
   - keep hot load/put helpers in IRAM and inline only the small helpers.

## Not worth prioritizing

- More semaphore/poll wait work: measured saving is negligible.
- Cache sync micro-optimization: previously observed as under about `10 us/block` on markers.
- DMA2D column gather variants: current M2M route needs 8 transactions per block and is much slower than PPA.
- Wider PPA without changing encoder stream grouping: PPA-only improves, but end-to-end gets slower due to stream/header explosion.

## Suggested next experiment order

1. Test a 32-bit pixel PPA-only route, verifying byte-lane mapping first.
2. If PPA-only improves, add a matching pipeline route with low stream count.
3. In parallel, benchmark native-layout token stream with no reorder to establish a lower bound for CPU-only processing.
4. Only after a winning layout is selected, optimize token encoder internals.
