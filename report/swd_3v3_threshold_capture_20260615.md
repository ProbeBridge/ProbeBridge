# SWD 3.3V Threshold Capture - 2026-06-15

## Capture Setup

- Logic analyzer: Kingst LA5016 via sigrok
- Channels: CH8 SWDIO, CH9 SWCLK, CH11 NRST
- Trigger: CH9 falling edge
- Samplerate: 500 MHz
- Samples requested: 5,000,000
- Stimulus: OpenOCD CMSIS-DAP bulk, adapter speed 10000 kHz

## Threshold Selection

The sigrok Kingst driver rejects arbitrary `1.65V` threshold. Supported values reported by `sigrok-cli --show`:

`0.4-0.4, 0.6-0.6, 0.9-0.9, 1.2-1.2, 1.4-1.4, 2.0-2.0, 2.5-2.5, 4.0-4.0`

For 3.3V logic, the nearest available threshold to the 1.65V midpoint is `1.4-1.4`, so this capture used:

`voltage_threshold=1.4-1.4`

## Results

- OpenOCD completed successfully.
- OpenOCD clock speed: `10000 kHz`
- DPIDR: `0x6ba02477`
- SWDIO stable around SWCLK rising: `9816/9841`, `99.7%`
- Decoder found OK packets, for example `DP R A=0x0 ACK=OK`.
- SWCLK burst median from sigrok analysis: about `9.09 MHz`.

## Files

- SR: `skill/captures/swd_dedic_openocd_10m_3v3_thr1v4_20260615_152417.sr`
- DSView: `skill/captures/swd_dedic_openocd_10m_3v3_thr1v4_20260615_152417.dsl`
- OpenOCD log: `skill/captures/openocd_swd_10000k_3v3_thr1v4_stimulus.log`

## Note

An attempted `voltage_threshold=1.65-1.65` capture failed because the Kingst sigrok driver returned `invalid argument`.
