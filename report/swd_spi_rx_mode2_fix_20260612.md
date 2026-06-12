# SWD GP-SPI RX Mode 2 Fix

Date: 2026-06-12

## Problem

The experimental GP-SPI SWD read path could read DPIDR in some cases, but later AP/DP transactions failed. External waveforms decoded as valid SWD, while the P4 GP-SPI RX value showed a fixed one-bit phase error.

## DAPLink bitbang reference

Upstream DAPLink `G:\daplink_hs\daplink\source\daplink\cmsis-dap\SW_DP.c` implements `SW_READ_BIT` as:

```c
PIN_SWCLK_CLR();
PIN_DELAY();
bit = PIN_SWDIO_IN();
PIN_SWCLK_SET();
PIN_DELAY();
```

The local HB Probe copy uses the same sequence in `code\hbprobe\main\cmsis_dap\SW_DP.c`.

This means the read sample point is in the SWCLK-low window after the falling edge, before the next rising edge. With idle-high SWCLK, the GP-SPI RX equivalent is CPOL=1 / CPHA=0, i.e. SPI mode 2.

For request/write output, upstream DAPLink presents SWDIO before the clock low-high cycle. On this H750 target, the existing GP-SPI TX mode 3 is the proven-good request/write mapping; switching TX to mode 2 broke DPIDR reads.

## Implemented fix

File: `code\hbprobe\main\hbprobe_dap.c`

- Keep GP-SPI TX/request/write device at SPI mode 3.
- Change GP-SPI RX/read-data device to SPI mode 2.
- Remove the temporary `value << 1 | carry` software phase compensation in `hbprobe_swd_spi_data32_in()`.
- Add code comments documenting the mapping from upstream DAPLink bitbang timing.

## Verification

Build and flash:

```text
cmd /c "G:\esp32-s3\esp-idf\export.bat >nul && idf.py -C code\hbprobe -p COM23 build flash"
Result: PASS
```

Negative control:

```text
TX mode 2 + RX mode 2, spi-req @100 kHz:
Result: FAIL, OpenOCD cannot read DP IDR.
```

Final configuration tests:

```text
gpio      @100 kHz: PASS, OpenOCD H750 CPU examination succeeds.
spi-req   @100 kHz: PASS, DPIDR 0x6ba02477, CPU examination succeeds.
spi-rx32  @100 kHz: PASS, DPIDR 0x6ba02477, CPU examination succeeds.
spi-byte  @100 kHz: PASS, DPIDR 0x6ba02477, CPU examination succeeds.
spi-rx32 @1000 kHz requested : PASS.
spi-rx32 @5000 kHz requested : PASS.
spi-rx32 @10000 kHz requested: PASS.
```

OpenOCD still reports `clock speed 1800 kHz` for these runs. That is the existing DAP clock reporting/adapter speed path and remains separate from this GP-SPI RX sampling fix.

## Waveform evidence

Capture command path:

```text
python skill\capture_h750_swd.py --name swd_spi_rx32_mode2_100k_500m --output-dir skill\captures --samplerate "500 MHz" --samples 100000000 --threshold 0.9-0.9 --channels CH8,CH9,CH10,CH11 --trigger CH9=r --arm-delay 1.0 --capture-timeout 90 --stimulus "python skill\swd_openocd_stimulus.py --io-mode spi-rx32 --spi-khz 100 --adapter-khz 100"
```

Saved waveform files:

```text
skill\captures\swd_spi_rx32_mode2_100k_500m_20260612_104355.sr
skill\captures\swd_spi_rx32_mode2_100k_500m_20260612_104355.dsl
skill\captures\swd_spi_rx32_mode2_100k_500m_20260612_104355.analysis.txt
```

Capture setup:

```text
CH8  = SWDIO
CH9  = SWCLK
CH10 = SWO
CH11 = NRST
sample rate = 500 MHz
samples = 100000000
threshold = 0.9 V
trigger = CH9 rising
```

Analysis summary:

```text
samples=100000155 samplerate=500.000 MHz
edges: CH9=20464 CH8=3957 CH10=1
SWCLK burst: avg=103.840 kHz median=99.980 kHz period=9.630 us samples=1138
SWDIO around SWCLK rising: stable=1200/1200 (100.0%)
OpenOCD stimulus: PASS, DPIDR 0x6ba02477, H750 CPU examination succeeds.
```

The capture includes the fixed `spi-rx32` mode running against the H750 target. The DSView `.dsl` copy is kept for manual inspection.

## Conclusion

The SWD RX failure was caused by using a GP-SPI RX sample point equivalent to mode 3, which sampled too close to or after the target's next-bit transition. Matching DAPLink's read sample point requires RX mode 2. The write/request side must remain mode 3 on the current ESP32-P4 GP-SPI implementation because it is the verified mapping for target-visible request timing.
