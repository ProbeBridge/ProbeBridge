# LA product byte-ring synthetic baseline - 2026-06-26

## Scope

Record the first gated baseline step after pulling `b97536a`.

This step verifies only the synthetic product path on the current Mac/old
hardware environment:

```text
fixed synthetic raw block -> encoder -> PSRAM worker byte ring -> dual USB IN
```

It does not verify real PARLIO RX input or RP2350 TX. The RP2350 TX setup is
currently available only in the Windows environment and is not connected to the
Mac test fixture.

## Build and flash

Build command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result:

- build passed;
- app version: `b97536a-dirty` because unrelated local files are dirty;
- `hbprobe.bin` size: `0x739a0`;
- smallest app partition free space: about 55%.

Flash command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result:

- flash passed on the current ESP32-P4 USB-Serial/JTAG connection;
- the helper still showed the known ROM `read-mem` reconnect failure after
  clearing force-download state;
- application `la-status` returned normally after flashing.

## 16 MiB synthetic product verification

Command:

```bash
python3 code/hbprobe/tools/la_product_usb_verify.py \
  --target-bytes $((16*1024*1024)) \
  --psram-bytes $((4*1024*1024)) \
  --max-seconds 8 \
  --timeout-ms 10000
```

Result:

- PASS;
- decoded blocks: 261;
- decoded frames: 521;
- frame sequence: 0..520;
- host bad headers, duplicates, invalid payload lengths, missing sequences,
  sorted sequence errors, short payloads, resync bytes, and pending reassembly:
  all zero;
- firmware overflows and USB failures: zero;
- firmware raw bytes encoded: 16,805,376;
- firmware bytes written: 16,847,088;
- firmware `last_raw_mask`: `0xff`;
- firmware `encode_avg_us/max_us`: 146 / 1214;
- firmware `dma2d_write_avg_us/max_us`: 109 / 503;
- firmware USB stream throughput: about 32.3 MB/s;
- host measured USB throughput: about 31.9 MB/s.

## 64 MiB synthetic product verification

Command:

```bash
python3 code/hbprobe/tools/la_product_usb_verify.py \
  --target-bytes $((64*1024*1024)) \
  --psram-bytes $((4*1024*1024)) \
  --max-seconds 15 \
  --timeout-ms 10000
```

Result:

- PASS;
- decoded blocks: 1041;
- decoded frames: 2081;
- frame sequence: 0..2080;
- host bad headers, duplicates, invalid payload lengths, missing sequences,
  sorted sequence errors, short payloads, resync bytes, and pending reassembly:
  all zero;
- firmware overflows and USB failures: zero;
- firmware raw bytes encoded: 67,124,736;
- firmware bytes written: 67,291,248;
- firmware `last_raw_mask`: `0xff`;
- firmware `encode_avg_us/max_us`: 144 / 1244;
- firmware `dma2d_write_avg_us/max_us`: 103 / 513;
- firmware USB stream throughput: about 36.4 MB/s;
- host measured USB throughput: about 36.3 MB/s.

## Pitfalls

- The product verifier prints its JSON only after host-side PRLE decode and
  payload comparison. 16 MiB firmware streaming finished in about 0.5 s, but
  the whole command took close to 30 s because PC-side validation is expensive.
  The 64 MiB run needs longer than one minute on this Mac and should not be
  interrupted only because no intermediate output appears.
- A first 64 MiB run was killed too early after about 100 s. Firmware status
  already showed the capture was complete with no raw/encode overflow, so this
  was a host-side patience/visibility issue, not evidence of firmware failure.
- The `before:` status printed by the verifier can contain stale counters from
  the previous run. The pass/fail decision must use the final JSON and final
  firmware status.

## Follow-up validation constraint

For the later real RP2350 TX validation step, the PC side should not use a
custom counter decoder as the primary pass/fail path. It should convert the
captured data to channel-major samples, emit a `.sr` file, run the sigrok
`parallel` decoder, and compare the decoder output with the TX expected stream.

The synthetic product verifier used in this baseline still uses its own PRLE
payload comparison because it validates the firmware byte-ring and USB transport
path before the real TX source is connected.

## Conclusion

The pulled `b97536a` baseline keeps the active split-module product
byte-ring-to-dual-USB path working for the synthetic all-pair-raw fast path.

This does not resolve the runtime BitScrambler pair pre-rotate question and
does not measure the expensive CPU gather paths. Those remain separate gated
plan items.
