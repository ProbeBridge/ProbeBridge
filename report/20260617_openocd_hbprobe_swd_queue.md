# OpenOCD HBProbe SWD Queue Update

Date: 2026-06-17

## Scope

Continue `G:\daplink_hs\openocd-hb` `adapter driver hbprobe` work after the
minimal SWD bridge was validated.

Goal for this step:

- Stop sending one USB `DAP_Transfer` inside every OpenOCD `read_reg/write_reg`
  callback.
- Use OpenOCD's SWD queue model: enqueue in `read_reg/write_reg`, flush in
  `run()`.
- Keep the transport compatible with standard CMSIS-DAP v2 bulk commands before
  moving to HBProbe vendor fast SWD queues.

## Changes

External OpenOCD repo:

```text
G:\daplink_hs\openocd-hb\src\jtag\drivers\hbprobe.c
```

Implemented:

- Local pending SWD transfer queue.
- Packet size accounting for CMSIS-DAP `DAP_Transfer`.
- `DAP_TransferBlock` selection when queued operations use the same SWD command
  and transfer count is at least 4.
- Queue flush in `hbprobe_swd_run_queue()`.
- AP posted-read emulation retained from the previous minimal driver.
- Exit summary:
  - DAP packet count.
  - SWD transfer count.
  - `DAP_TransferBlock` packet count.

Patch exported:

```text
skill/patches/openocd_hbprobe_cmsis_swd_queue.patch
```

## Validation

Build command:

```text
C:\msys64\usr\bin\bash.exe -lc 'export PATH=/mingw64/bin:$PATH; cd /g/daplink_hs/openocd-hb && make -j4'
```

Result: PASS.

Basic L452 init and debug register read:

```text
openocd.exe -d2 -s G:\daplink_hs\openocd-hb\tcl ^
  -f G:\daplink_hs\openocd-hb\tcl\interface\hbprobe.cfg ^
  -f G:\daplink_hs\openocd-hb\tcl\target\stm32l4x.cfg ^
  -c "adapter speed 2000" ^
  -c "init" ^
  -c "mdw 0xE0042000 1" ^
  -c "shutdown"
```

Key log:

```text
Info : SWD DPIDR 0x2ba01477
Info : [stm32l4x.cpu] Cortex-M4 r0p1 processor detected
Info : [stm32l4x.cpu] Examination succeed
0xe0042000: 20016462
Info : HBProbe SWD summary: packets=45 transfers=99 block_packets=0
```

Continuous SRAM command used to confirm `DAP_TransferBlock` is reachable:

```text
openocd.exe -d2 -s G:\daplink_hs\openocd-hb\tcl ^
  -f G:\daplink_hs\openocd-hb\tcl\interface\hbprobe.cfg ^
  -f G:\daplink_hs\openocd-hb\tcl\target\stm32l4x.cfg ^
  -c "adapter speed 4000" ^
  -c "init" ^
  -c "mww 0x20000000 0x12345678 256" ^
  -c "mdw 0x20000000 256" ^
  -c "shutdown"
```

Key log:

```text
Info : SWD DPIDR 0x2ba01477
Info : [stm32l4x.cpu] Examination succeed
Info : HBProbe SWD summary: packets=50 transfers=611 block_packets=3
```

This proves the new hbprobe adapter can batch queued SWD operations into
standard CMSIS-DAP `DAP_TransferBlock` packets.

## Caveats

- The `mww/mdw` SRAM test read back zeros while the target was running. That is
  not being treated as data-integrity evidence.
- `reset halt` and `halt` attempts on the current STM32L452 setup timed out:

```text
Error: timed out while waiting for target halted
Info : [stm32l4x.cpu] external reset detected
```

This matches the recent hardware observation that NRST behavior on this setup
was unstable/floating. The queued SWD adapter path itself still reaches DPIDR
and completes target examination.

## Logs

Committed logs:

```text
skill/openocd_hbprobe_l452_queue_init_stats.log
skill/openocd_hbprobe_l452_queue_sram_256w.log
skill/openocd_hbprobe_l452_queue_sram_halt_16w.log
skill/openocd_hbprobe_l452_queue_sram_halt_1w.log
```

## Conclusion

The OpenOCD `hbprobe` adapter now uses the SWD queue boundary correctly and can
emit CMSIS-DAP `DAP_TransferBlock`. This is still the standard CMSIS-DAP v2
bulk command path, not the final HBProbe vendor fast SWD queue.

## Next Steps

1. Stabilize target halt/reset on the STM32L452 fixture or move benchmark back
   to the known-good H750 fixture.
2. Add a repeatable RAM read/write benchmark script around `load_image` /
   `dump_image`, with target halted before measurement.
3. Compare native `adapter driver cmsis-dap` versus `adapter driver hbprobe`
   packet counts and throughput on the same command stream.
4. After parity is established, add HBProbe vendor bulk SWD queue support in the
   OpenOCD adapter and route it to the P4 dedicated-IO SWD implementation.
