# OpenOCD HBProbe Driver Skeleton

Date: 2026-06-17

## Goal

Start the upstream-friendly OpenOCD path for HBProbe fast SWD:

- Do not modify the standard CMSIS-DAP backend.
- Add a separate `adapter driver hbprobe`.
- Keep the future vendor fast-SWD protocol isolated behind OpenOCD's normal `swd_driver` interface.

This follows the J-Link model in OpenOCD: the driver owns a private queued SWD transport instead of forcing private behavior into `cmsis_dap.c`.

## Changes Applied In `G:\daplink_hs\openocd-hb`

Files changed:

- `configure.ac`
  - Added `hbprobe` to `USB1_ADAPTERS` as `BUILD_HBPROBE`.
- `src/jtag/drivers/hbprobe.c`
  - Added first skeleton adapter driver.
  - Provides OpenOCD SWD hooks:
    - `init`
    - `switch_seq`
    - `read_reg`
    - `write_reg`
    - `run`
  - Current SWD methods deliberately return `ERROR_FAIL` with a clear "not implemented yet" log.
- `src/jtag/drivers/Makefile.am`
  - Builds `hbprobe.c` when `HBPROBE` is enabled.
- `src/jtag/interface.h`
  - Declares `hbprobe_adapter_driver`.
- `src/jtag/interfaces.c`
  - Registers `hbprobe_adapter_driver` under `BUILD_HBPROBE`.
- `tcl/interface/hbprobe.cfg`
  - Adds minimal interface config:
    - `adapter driver hbprobe`
    - `transport select swd`
- `doc/openocd.texi`
  - Adds a short `hbprobe` interface-driver entry.

Patch record in this repo:

- `skill/patches/openocd_hbprobe_skeleton.patch`
- `skill/patches/openocd_hbprobe_skeleton_fix_tail.patch`

## Validation

Completed:

- `git apply --check` passed for the skeleton patch before applying.
- Source inspection confirmed the adapter is registered in the same table as `jlink`, `cmsis_dap`, etc.
- `hbprobe.c` tail was manually checked after applying the fix patch.

Attempted but not completed:

```text
C:\msys64\usr\bin\bash.exe -lc "cd /g/daplink_hs/openocd-hb && ./bootstrap"
```

Failed with:

```text
configure.ac:775: error: '\r' is already registered with AC_CONFIG_FILES.
```

This appears to be an autotools/CRLF issue in the current checkout. I did not convert line endings globally because that would create large unrelated churn.

Also attempted:

```text
gcc -fsyntax-only src/jtag/drivers/hbprobe.c
```

but the MSYS2 environment currently has `make`, `autoreconf`, and `dos2unix`, but no `gcc`, `clang`, or `cc`.

## Current Limitation

The skeleton is not yet a functional adapter. It is only the correct OpenOCD integration shape.

Next functional work needs to add:

1. USB open/close for HBProbe VID/PID using libusb.
2. A vendor request or bulk command to select fast-SWD mode and set SWD frequency.
3. A queued SWD bitstream command equivalent to J-Link's `jaylink_swd_io()` path:
   - request bits
   - SWDIO direction bits
   - sampled input bits
   - ACK/data/parity decode
4. Error handling for WAIT/FAULT/JUNK ACK.
5. Benchmark command paths for SRAM read/write.

## Build Environment Needed

To continue cleanly:

- Install or enable MSYS2 GCC toolchain.
- Fix bootstrap CRLF handling without mass-changing unrelated files, or use a clean LF checkout.
- Run:

```text
./bootstrap
./configure --enable-hbprobe --enable-cmsis-dap-v2 --enable-jlink ...
make
```

## Recommended Next Step

Implement only USB discovery and an `hbprobe info`/ping command first. That proves OpenOCD can open the HBProbe vendor interface before any SWD bitstream protocol is added.
