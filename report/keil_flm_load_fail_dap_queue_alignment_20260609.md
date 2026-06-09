# Keil FLM Load Failure Investigation and DAP Queue Alignment

Date: 2026-06-09

## Problem

Current P4 DAPLink firmware, when used from `G:\agent_test_project\h750tb_keil`, can trigger a Keil error while loading the flash algorithm:

- `C:\Users\dev\AppData\Local\Arm\Packs\Keil\STM32H7xx_DFP\2.5.0\CMSIS\Flash\STM32H7x_128k.FLM`

After that failure, the P4 DAPLink device disappears and only re-enumerates after power-cycle.

## Verified Facts

### Keil pack and FLM file are present

The referenced FLM file exists locally:

- `C:\Users\dev\AppData\Local\Arm\Packs\Keil\STM32H7xx_DFP\2.5.0\CMSIS\Flash\STM32H7x_128k.FLM`

So this is not a missing-pack problem.

### Keil project flash setup is reasonable

`h750tb_keil.uvoptx` and `h750tb_keil.uvprojx` show:

- target: `STM32H750VBTx`
- flash algorithm: `STM32H7x_128k.FLM`
- flash range: `0x08000000`, length `0x020000`
- loader/work RAM: `0x20000000`
- device IRAM window includes `0x20000000-0x2001FFFF`

So the algorithm load target address is not obviously invalid.

### Internal H750 flash programming works through OpenOCD

Previous benchmark already proved that the same probe can program and verify H750 internal flash through OpenOCD `stm32h7x` flash driver.

That means:

- H750 internal flash itself is not the blocker
- SWD electrical path is good enough to complete flash operations
- the Keil failure is more likely in probe-side CMSIS-DAP transport behavior than in target flash geometry

## Root-Cause Judgment

The old P4 implementation claimed `DAP_PACKET_COUNT=8`, but the actual transport path was effectively single-buffered:

- one DAP RX buffer
- one DAP response buffer
- one in-flight response state
- DAP OUT re-armed only after the previous DAP IN completed

This does not match official DAPLink v2 bulk behavior.

Keil FLM loading is bursty: it pushes repeated AP writes/reads while downloading the flash algorithm into RAM and then controlling it. Under that traffic pattern, the old path had two structural problems:

1. It advertised multi-packet capability to the host but did not implement a real response queue.
2. It serialized OUT re-submission behind IN completion, creating avoidable stalls and a fragile endpoint state machine.

Given the user symptom "Keil reports FLM load failure and then the probe itself disappears until power-cycle", the most likely probe-side trigger was this non-DAPLink queue behavior under Keil's loader traffic.

## Change Made

Aligned the P4 CMSIS-DAP bulk path with official DAPLink queue semantics instead of the custom single-response path.

### New files

- `code/hbprobe/main/cmsis_dap/DAP_queue.h`
- `code/hbprobe/main/cmsis_dap/DAP_queue.c`

These are adapted from the official DAPLink `DAP_queue` design:

- queue of `DAP_PACKET_COUNT x DAP_PACKET_SIZE`
- execute request into queue-owned storage
- send responses in FIFO order

### Main path changes

Updated `code/hbprobe/main/main.c` to:

- remove the old single `s_dap_resp_buf` / worker-task response handoff
- initialize and reset a `DAP_queue`
- execute DAP requests directly into queued response storage
- send queued responses in order on DAP IN completion
- keep DAP OUT continuously re-armed instead of waiting for the previous response to finish

This makes the USB DAP path behave much closer to official DAPLink v2 bulk transport.

## Build and Flash Result

Build:

- `code/hbprobe`: success with ESP-IDF 6.0

Flashed to P4 on:

- `COM23`

After flashing, the device enumerates correctly again as:

- `CMSIS-DAP v2`
- `USB 串行设备 (COM26)`

So this change did not break enumeration.

## Remaining Work

This change fixes the most obvious transport mismatch with official DAPLink, but it is not yet proof that Keil FLM download is fully stable. Next verification should be:

1. Re-test Keil download from `h750tb_keil`.
2. If failure remains, capture exact timing around DAP bulk traffic and reset handling.
3. Compare against official DAPLink handling of abort/reset/status requests during flash algorithm load.

## Conclusion

The FLM file itself is present and valid. The main issue was much more likely the probe-side CMSIS-DAP bulk transport not matching official DAPLink queue behavior. The P4 implementation has now been moved closer to the official DAPLink v2 model, which is the correct base for full-feature DAPLink compatibility.
