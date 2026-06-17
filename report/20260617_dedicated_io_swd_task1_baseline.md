# Dedicated IO SWD Task 1 Baseline - 2026-06-17

## Scope

Task 1 from `report/20260617_dedicated_io_swd_development_plan.md`: reconfirm current `main` dedicated IO SWD at OpenOCD adapter speed `10000 kHz`.

Per the gated plan, stop after this task and wait for user confirmation before Task 2.

## Build And Flash

Initial build failed at link time because internal BSS overflowed after the latest LA work from `origin/main`.

Failure signature:

```text
ld.exe: error: --enable-non-contiguous-regions discards section `.bss.s_prle_static_direct_payload'
ld.exe: error: Total discarded sections size is 246514 bytes
```

Minimal fix applied:

- Enabled `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y`.
- Moved only the LA/PRLE static benchmark work buffers to external BSS with `EXT_RAM_BSS_ATTR`:
  - `s_prle_static_direct_payload`
  - `s_prle_static_frame`
  - `s_prle_static_psram_stages`

This does not change the PRLE algorithm flow; it only prevents these LA benchmark work buffers from consuming internal DRAM needed by the full DAP/USB/LA firmware image.

Rebuild and flash result:

- `idf.py -C code\hbprobe -p COM23 flash`: PASS
- `hbprobe.bin`: `0x91e30` bytes
- App partition free: `0x6e1d0` bytes, 43%
- Flash verified by esptool on `COM23`.

## OpenOCD RAM Baseline

Command:

```text
python skill\benchmark_h750_ram_openocd.py 10000 --length 0x1000 --work-dir skill\h750_ram_rw_10000k_dedicated_task1_20260617
```

Result:

- Requested SWD clock: `10000 kHz`
- OpenOCD actual clock: `10000 kHz`
- DPIDR: `0x6ba02477`
- Test address: `0x24000000`
- Test length: `0x1000`
- Write: `0.390 MB/s`
- Read: `0.688 MB/s`
- Verify: PASS
- Result JSON: `skill/h750_ram_rw_10000k_dedicated_task1_20260617/result.json`

Capture stimulus repeated the same test:

- Work dir: `skill/h750_ram_rw_10000k_dedicated_task1_capture_20260617`
- Write: `0.390 MB/s`
- Read: `0.695 MB/s`
- Verify: PASS
- Result JSON: `skill/h750_ram_rw_10000k_dedicated_task1_capture_20260617/result.json`

## Logic Analyzer Capture

Capture command used explicit driver because auto scan did not recognize the device when `sigrok-cli --scan` first reported access errors:

```text
python skill\capture_h750_swd.py --driver kingst-la2016:conn=1.20 --name swd_dedicated_10m_task1_20260617 --output-dir skill\captures --samplerate 80MHz --samples 2000000 --threshold 1.4-1.4 --channels CH8,CH9,CH11 --trigger CH9=r --arm-delay 1.0 --capture-timeout 120 --stimulus "python skill\benchmark_h750_ram_openocd.py 10000 --length 0x1000 --work-dir skill\h750_ram_rw_10000k_dedicated_task1_capture_20260617" --allow-stimulus-fail
```

Artifacts:

- SR: `skill/captures/swd_dedicated_10m_task1_20260617_20260617_095546.sr`
- DSView: `skill/captures/swd_dedicated_10m_task1_20260617_20260617_095546.dsl`
- SWD decode text: `skill/captures/swd_dedicated_10m_task1_20260617_20260617_095546.swd.txt`

Selected decode evidence:

```text
45216-45337 swd-1: read: IDCODE
45356-45380 swd-1: ack: OK
45401-45794 swd-1: data: 0x6ba02477
...
1406085-1406191 swd-1: read: R CTRL/STAT
1406214-1406238 swd-1: ack: OK
1406261-1406616 swd-1: data: 0xf8000040
```

Automated timing script output:

```text
SWCLK burst: avg=6978.160 kHz median=7272.727 kHz period=0.143 us samples=13979
SWCLK duty: high=1.201 us low=0.058 us duty=95.4%
SWDIO around SWCLK rising: stable=13430/14346 (93.6%)
SWD packets: FAULT=10 OK=250 WAIT=72 invalid_000=54 invalid_011=5 invalid_101=17 invalid_110=7 invalid_111=4
```

Interpretation:

- OpenOCD successfully completed the same RAM test while this capture was armed, so functional 10 MHz baseline passed.
- Sigrok SWD decoder did identify many valid SWD packets, including IDCODE `0x6ba02477`.
- The 80 MHz LA sample rate is only 8 samples per nominal 10 MHz SWCLK period. With the current narrow-low SWCLK waveform, the edge/timing script underestimates burst frequency and reports a poor duty estimate.
- The invalid ACK counts in the automated timing summary are not enough to declare waveform-level timing pass. They may be decoder/sample-rate artifacts, but this capture is not a clean timing proof.

## Task 1 Status

Functional baseline:

- PASS: build after minimal external-BSS fix.
- PASS: flash to `COM23`.
- PASS: OpenOCD `10000 kHz`, DPIDR `0x6ba02477`.
- PASS: short RAM write/read/verify at `0x24000000`.

Waveform/timing evidence:

- PARTIAL: waveform files are preserved and SWD decode contains valid packets.
- NOT FULLY PASSED: automated 80 MHz timing analysis did not prove actual SWCLK close to 10 MHz and produced invalid ACK classes.

## Recommendation Before Task 2

Before adding more benchmark code, capture one more baseline waveform with a sampling rate high enough to measure the existing narrow-low SWCLK duty cleanly, for example 200 MHz or 500 MHz, while still using CH9 trigger and the same OpenOCD 10 MHz short RAM stimulus.

If the higher-rate capture confirms the previous known behavior from `report/swd_timing_optimization_20260615.md` (about 9.26 MHz burst with valid decode), proceed to Task 2. If it confirms the narrow-low duty is real, Task 2 should start by measuring the dedicated read/write/clock-cycle phase paths before attempting frequency sweep.
