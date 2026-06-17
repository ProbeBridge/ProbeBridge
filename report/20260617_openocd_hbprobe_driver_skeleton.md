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

Completed after locating the original build environment:

```text
C:\msys64\usr\bin\bash.exe -lc "export MSYSTEM=MINGW64; export PATH=/mingw64/bin:/usr/bin:$PATH; cd /g/daplink_hs/openocd-hb && gcc -DHAVE_CONFIG_H -DBUILD_HBPROBE=1 -I. -Isrc -Ijimtcl -Isrc/jtag -Isrc/helper -Isrc/target -fsyntax-only src/jtag/drivers/hbprobe.c"
```

Result:

```text
OK
```

So the new `hbprobe.c` skeleton is syntactically valid with the same MinGW64 GCC toolchain previously used to build this OpenOCD tree.

Full `make` attempted but not completed:

```text
C:\msys64\usr\bin\bash.exe -lc "export MSYSTEM=MINGW64; export PATH=/mingw64/bin:/usr/bin:$PATH; cd /g/daplink_hs/openocd-hb && make -j4"
```

Failed with:

```text
CDPATH="${ZSH_VERSION+.}:" && cd . && /bin/sh '/g/daplink_hs/openocd-lf/build-aux/missing' aclocal-1.18
/bin/sh: /g/daplink_hs/openocd-lf/build-aux/missing: No such file or directory
```

Root cause:

- The existing generated `Makefile` was produced before the directory was renamed from `openocd-lf` to `openocd-hb`.
- It still contains absolute references to `/g/daplink_hs/openocd-lf/...`.
- Because `configure.ac`/`Makefile.am` changed, `make` tries to regenerate autotools files through that stale path.

Also attempted earlier:

```text
./bootstrap
```

using the wrong shell environment. That failed with a CRLF/autotools diagnostic. The correct original toolchain is MSYS2 MinGW64 (`/mingw64/bin/gcc`), as shown by `config.log`.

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

- Use MSYS2 MinGW64:
  - `MSYSTEM=MINGW64`
  - `PATH=/mingw64/bin:/usr/bin:$PATH`
- Regenerate the autotools files in the `openocd-hb` path so generated files no longer reference `openocd-lf`.
- Avoid committing large generated-file churn unless we intentionally want the fork to carry regenerated `configure`/`Makefile.in`.
- Run:

```text
./bootstrap
./configure --enable-hbprobe --enable-cmsis-dap-v2 --enable-jlink ...
make
```

## Recommended Next Step

Implement only USB discovery and an `hbprobe info`/ping command first. That proves OpenOCD can open the HBProbe vendor interface before any SWD bitstream protocol is added.
