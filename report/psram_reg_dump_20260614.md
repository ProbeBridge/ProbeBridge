# PSRAM / Flash Register Dump

Date: 2026-06-14

## Purpose

Add a firmware-side register dump and host command to verify whether ESP32-P4 CPU, PSRAM, flash, and cache runtime settings match `code/hbprobe/sdkconfig`.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Command

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-reg-dump
```

The command uses a CMSIS-DAP vendor control request and returns SDK compile-time values, runtime clock values, PSRAM/flash divider registers, decoded PSRAM mode bits, and raw register snapshots.

## sdkconfig Reference

Relevant `sdkconfig` values:

- `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=360`
- `CONFIG_SPIRAM=y`
- `CONFIG_SPIRAM_MODE_HEX=y`
- `CONFIG_SPIRAM_SPEED=200`
- `CONFIG_ESPTOOLPY_FLASHMODE_DIO=y`
- `CONFIG_ESPTOOLPY_FLASHFREQ_VAL=40`
- `CONFIG_CACHE_L2_CACHE_SIZE=0x20000`
- `CONFIG_CACHE_L2_CACHE_LINE_SIZE=64`

## Runtime Dump Summary

Observed values:

- CPU: 360 MHz
- XTAL: 40 MHz
- APB: 90 MHz
- CPLL: 360 MHz
- SPLL: 480 MHz
- MPLL: 400 MHz
- L2 cache: 128 KiB
- cache line: 64 B

PSRAM:

- PSRAM clock source: MPLL, 400 MHz
- PSRAM core divider: 1, core clock 400 MHz
- MSPI2 SRAM bus divider: 2, bus clock 200 MHz
- MSPI3 bus divider: 2, bus clock 200 MHz
- DDR enabled: yes
- HEX data enabled: yes
- octal command/address enabled: yes
- AXI request enabled: yes
- read splice enabled: yes
- write splice enabled: yes
- read dummy cycles: 26
- write dummy cycles: 12
- address bits: 32
- PSRAM error interrupt bits: 0

Flash:

- flash clock source: SPLL, 480 MHz
- flash core divider: 6, core clock 80 MHz
- flash bus divider: 2, bus clock 40 MHz
- flash mode bits: `0x00802000`

Raw register snapshot:

```text
hp_peri=0x0000d05d
mspi2_clk=0x00010001
mspi3_clk=0x00010001
cache_sctrl=0x02f7c679
sram_cmd=0x8cfc0000
smem_ddr=0x00003023
flash_clock=0x00010001
flash_ctrl=0x00ac200c
```

## Consistency Check

The runtime PSRAM settings match `sdkconfig`:

- `CONFIG_SPIRAM_MODE_HEX=y` is reflected by `hex_data=1`.
- `CONFIG_SPIRAM_SPEED=200` is reflected by 400 MHz MPLL source divided to a 200 MHz MSPI bus.
- DDR mode is enabled, so the physical data strobe rate is consistent with a 200 MHz DDR PSRAM configuration.
- PSRAM command/address is octal while data is HEX, matching the ESP32-P4 AP memory controller mode being used here.

The runtime flash settings also match `sdkconfig`:

- `CONFIG_ESPTOOLPY_FLASHMODE_DIO=y` is reflected by the flash mode bits.
- `CONFIG_ESPTOOLPY_FLASHFREQ_VAL=40` is reflected by 480 MHz SPLL / 6 / 2 = 40 MHz flash bus.

CPU and cache settings match `sdkconfig`:

- CPU is running at 360 MHz.
- L2 cache is 128 KiB with 64 B cache lines.

## Build / Test

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: passed
- `idf.py build`: passed
- `code/hbprobe/tools/hbprobe_bulk.py psram-reg-dump`: passed

## Conclusion

The dumped runtime registers are consistent with `sdkconfig`: ESP32-P4 is running CPU at 360 MHz, PSRAM as 200 MHz DDR HEX data mode, and SPI flash as 40 MHz DIO. The low measured PSRAM bandwidth is therefore not explained by an accidental 80 MHz/SDR/narrow-mode PSRAM configuration.

Next useful diagnostic is to dump these registers while or immediately after high-rate direct-PSRAM DMA capture, to check whether PSRAM error/status bits or clocks change under LA workload.
