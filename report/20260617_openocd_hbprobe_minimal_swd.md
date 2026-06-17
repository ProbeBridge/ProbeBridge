# OpenOCD HBProbe Minimal SWD Driver Progress

Date: 2026-06-17

## Scope

Continue `G:\daplink_hs\openocd-hb` `adapter driver hbprobe` work.

Goal for this step was not performance. The goal was to move the adapter from
USB-only probe/ping to a minimal SWD-capable OpenOCD driver that can use the
HBProbe CMSIS-DAP v2 bulk interface.

## Changes

- Added HBProbe USB open/ping path using OpenOCD `libusb_helper`.
- Selects the HBProbe CMSIS-DAP v2 vendor bulk interface by interface string.
- Reads EP0 `GET_STATS` as a sanity ping.
- Added minimal CMSIS-DAP command bridge in `hbprobe.c`:
  - `DAP_Connect(SWD)`
  - `DAP_SWJ_Clock`
  - `DAP_TransferConfigure`
  - `DAP_SWD_Configure`
  - `DAP_SWJ_Sequence`
  - single-transfer synchronous `DAP_Transfer`
- Fixed an early crash:
  - OpenOCD can call SWD init during transport auto-select before adapter USB
    init.
  - The first implementation touched libusb with a null handle in that phase.
  - SWD link initialization is now deferred until `adapter.init()` opens USB.

Patch exported for replay:

```text
skill/patches/openocd_hbprobe_minimal_cmsis_swd.patch
```

## Validation

Build:

```text
cd /g/daplink_hs/openocd-hb
export PATH=/mingw64/bin:$PATH
make -j4
```

Result: build passed.

No-target adapter init:

```text
G:\daplink_hs\openocd-hb\src\openocd.exe -d2 ^
  -s G:\daplink_hs\openocd-hb\tcl ^
  -f G:\daplink_hs\openocd-hb\tcl\interface\hbprobe.cfg ^
  -c "adapter speed 2000" -c "init" -c "shutdown"
```

Result: passed. Key log:

```text
Info : HBProbe opened VID:PID=0x0d28:0x0205 product='HB Probe Basic' interface=2 ep_out=0x01 ep_in=0x81 packet=512
Info : HBProbe ping ok: stats_version=1 mode=0 usb_speed=2 rx=0 tx=40
Info : HBProbe CMSIS-DAP SWD bridge initialized
Info : clock speed 2000 kHz
```

Initial STM32L452 target init with HBProbe:

```text
... -f interface/hbprobe.cfg -f target/stm32l4x.cfg -c "adapter speed 2000" -c "init" -c "shutdown"
```

Initial result: failed at DP connect:

```text
Error: Error connecting DP: cannot read IDR
```

Control comparison with OpenOCD native `cmsis-dap` on the same HBProbe and same
STM32L452 target also failed:

```text
Info : Using CMSIS-DAPv2 interface with VID:PID=0x0d28:0x0205, serial=0001A0000000
Info : CMSIS-DAP: Interface Initialised (SWD)
Error: Error connecting DP: cannot read IDR
```

The same target path failed with OpenOCD's native CMSIS-DAP driver, so the
failure was not evidence of an `hbprobe` driver protocol bug.

Follow-up: the target NRST line was low. After releasing reset, both native
CMSIS-DAP and the new HBProbe adapter driver succeeded.

Native CMSIS-DAP comparison after NRST release:

```text
Info : SWD DPIDR 0x2ba01477
Info : [stm32l4x.cpu] Cortex-M4 r0p1 processor detected
Info : [stm32l4x.cpu] Examination succeed
```

HBProbe adapter after NRST release:

```text
Info : HBProbe opened VID:PID=0x0d28:0x0205 product='HB Probe Basic' interface=2 ep_out=0x01 ep_in=0x81 packet=512
Info : HBProbe ping ok: stats_version=1 mode=0 usb_speed=2 rx=0 tx=562
Info : HBProbe CMSIS-DAP SWD bridge initialized
Info : SWD DPIDR 0x2ba01477
Info : [stm32l4x.cpu] Cortex-M4 r0p1 processor detected
Info : [stm32l4x.cpu] Examination succeed
```

Conclusion: minimal OpenOCD `adapter driver hbprobe` SWD functionality is now
validated against STM32L452 at 2 MHz through the standard CMSIS-DAP bulk command
path.

## Known Limits

- Current `hbprobe` SWD path is synchronous and sends one `DAP_Transfer` per
  OpenOCD read/write callback.
- No multi-transfer queueing yet.
- No HBProbe custom high-speed bulk SWD command path yet.
- AP posted-read behavior is implemented minimally to match OpenOCD's CMSIS-DAP
  driver behavior.

## Next Steps

1. Add queued `DAP_Transfer` batching in `hbprobe.c`.
2. Replace standard CMSIS-DAP transfer backend with HBProbe vendor bulk SWD queue
   once functional parity is established.
3. Add OpenOCD-side benchmark commands for RAM read/write throughput.
4. Retest at higher adapter speeds after confirming NRST release behavior is stable.
