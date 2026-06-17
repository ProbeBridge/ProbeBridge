# Full SPI SWD Archive, 2026-06-17

This branch preserves the local ESP32-P4 full-SPI/SPI-assisted SWD research state
before returning `main` to the GitHub version that contains the newer HB LA work.

## Purpose

The experiment tried to move more SWD phases onto ESP32-P4 GP-SPI:

- request phase through SPI TX
- turnaround + ACK through SPI RX
- read data/parity through SPI RX33/RX34
- write turnaround + data/parity through SPI TX

The useful outcome is negative: a full SPI SWD implementation is not a good
high-frequency path. At high SWCLK, using GP-SPI for both directions compresses
the SWD setup/hold timing window; the target-side timing margin is effectively
reduced compared with the DAPLink bitbang sequence. The dedicated-IO SWD path is
the better continuation point.

## Code Entry Points

- `code/hbprobe/main/hbprobe_dap.c`
  - `hbprobe_swd_spi_reqack_transfer_fast()`
  - `hbprobe_swd_spi_direct_tx_words()`
  - `hbprobe_swd_spi_direct_rx()`
  - `hbprobe_swd_spi_prepare_fast_regs()`
- `skill/swd_openocd_stimulus.py`
  - vendor mode selector for `spi-reqack-split`

The final local change disables combined request+ACK by default:

```c
#define HBPROBE_SWD_SPI_ALLOW_COMBINED_REQACK 0
```

With that setting, `spi-reqack-dummy` and `spi-reqack-rx` fall back to the safer
split sequence:

1. TX8 request using SPI TX mode.
2. RX4 turnaround + ACK using SPI RX mode.
3. CPU decodes ACK.
4. On ACK OK, perform RX33/RX34 or TX33 data phase.

## DAPLink Timing Reference

Official DAPLink `SW_DP.c` bitbang shape:

```c
SW_WRITE_BIT(bit):
  PIN_SWDIO_OUT(bit);
  PIN_SWCLK_CLR();
  PIN_DELAY();
  PIN_SWCLK_SET();
  PIN_DELAY();

SW_READ_BIT(bit):
  PIN_SWCLK_CLR();
  PIN_DELAY();
  bit = PIN_SWDIO_IN();
  PIN_SWCLK_SET();
  PIN_DELAY();
```

This means host TX and host RX are not equivalent SPI phases:

- host TX must present SWDIO before the rising SWCLK sample point
- host RX samples SWDIO during the low phase after SWCLK falls

The combined single-transaction request+ACK path cannot satisfy both phase
requirements on GP-SPI, so decoded ACK errors must not be considered pass.

## Reproduction Commands

Build and flash:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'
. G:\esp32-s3\esp-idf\export.ps1
idf.py -C code\hbprobe build
idf.py -C code\hbprobe -p COM23 flash
```

Run OpenOCD stimulus at 10 MHz split mode:

```powershell
python skill\swd_openocd_stimulus.py `
  --io-mode spi-reqack-split `
  --spi-khz 10000 `
  --adapter-khz 10000 `
  --log skill\captures\openocd_swd_reqack_split_10m_modefix.log
```

Expected communication check:

```text
Info : SWD DPIDR 0x6ba02477
```

Capture with Kingst/DSView tooling when the analyzer is available:

```powershell
python skill\capture_h750_swd.py `
  --name swd_reqack_split_10m_modefix `
  --output-dir skill\captures `
  --samplerate 80MHz `
  --samples 2000000 `
  --threshold 1.4-1.4 `
  --channels CH8,CH9,CH3,CH4 `
  --trigger CH9=r `
  --arm-delay 1.0 `
  --capture-timeout 60 `
  --stimulus "python skill\swd_openocd_stimulus.py --io-mode spi-reqack-split --spi-khz 10000 --adapter-khz 10000 --log skill\captures\openocd_swd_reqack_split_10m_modefix.log" `
  --allow-stimulus-fail
```

## Important Negative Evidence

The following old captures are preserved as research evidence, not pass results:

- `skill/captures/swd_openocd_80m_clockinit_4k_20260616_175902.dsl`
  - User review found the visible SWCLK was about 8 MHz, not 80 MHz.
- `skill/captures/swd_reqack_rx_40m_pass_500m_setfirst_20260616_175122.dsl`
  - SWD decode shows ACK ERROR, so this was not a valid pass.

The conclusion is therefore:

- OpenOCD communication can work in low-speed split mode.
- The high-frequency full-SPI SWD approach is not accepted as complete.
- Future work should continue from dedicated-IO SWD, not from full SPI SWD.

## Branch Intent

This branch is intentionally an archive/repro branch. Do not merge it into the
main HB LA implementation branch without cherry-picking only explicitly useful
scripts or reports.
