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
- OpenOCD fork commit containing the skeleton:
  - `9cdb6b03b adapter: add hbprobe driver skeleton`

Completed after locating the original build environment:

```text
C:\msys64\usr\bin\bash.exe -lc "export MSYSTEM=MINGW64; export PATH=/mingw64/bin:/usr/bin:$PATH; cd /g/daplink_hs/openocd-hb && gcc -DHAVE_CONFIG_H -DBUILD_HBPROBE=1 -I. -Isrc -Ijimtcl -Isrc/jtag -Isrc/helper -Isrc/target -fsyntax-only src/jtag/drivers/hbprobe.c"
```

Result:

```text
OK
```

So the new `hbprobe.c` skeleton is syntactically valid with the same MinGW64 GCC toolchain previously used to build this OpenOCD tree.

Full configure and build now pass after regenerating in the renamed `openocd-hb` directory:

```text
C:\msys64\usr\bin\bash.exe -lc 'export MSYSTEM=MINGW64; export PATH=/mingw64/bin:/usr/bin:$PATH; cd /g/daplink_hs/openocd-hb && CC=gcc.exe CXX=g++.exe CC_FOR_BUILD=gcc.exe ./configure --enable-hbprobe=yes --enable-stlink=yes --enable-cmsis-dap=yes --enable-cmsis-dap-v2=yes --enable-dummy=yes --enable-ftdi=no --enable-ftdi-cjtag=no --enable-ch347=no --enable-ti-icdi=no --enable-ulink=no --enable-usb-blaster-2=no --enable-ft232r=no --enable-vsllink=no --enable-xds110=no --enable-osbdm=no --enable-opendous=no --enable-rlink=no --enable-usbprog=no --enable-esp-usb-jtag=no --enable-nulink=no --enable-kitprog=no --enable-usb-blaster=no --enable-presto=no --enable-openjtag=no --enable-remote-bitbang=no --enable-buspirate=no --enable-jlink=no --enable-cmsis-dap-tcp=no --enable-xvc=no --enable-angie=no --enable-armjtagew=no --enable-vdebug=no --enable-jtag-dpi=no --enable-jtag-vpi=no --enable-internal-jimtcl --disable-werror --prefix=/g/daplink_hs/openocd-hb/install'
C:\msys64\usr\bin\bash.exe -lc 'export MSYSTEM=MINGW64; export PATH=/mingw64/bin:/usr/bin:$PATH; cd /g/daplink_hs/openocd-hb && make -j4'
```

Important configure result:

```text
HBProbe vendor fast SWD adapter                  yes
```

Important build evidence:

```text
src/jtag/drivers/libocdjtagdrivers_la-hbprobe.o
src/openocd.exe
```

Runtime smoke checks:

```text
C:\msys64\usr\bin\bash.exe -lc 'export PATH=/mingw64/bin:/usr/bin:$PATH; cd /g/daplink_hs/openocd-hb && ./src/openocd.exe -v'
```

Result:

```text
Open On-Chip Debugger 0.12.0+dev-02493-g9cdb6b03b-dirty (2026-06-17-04:13)
```

Adapter config parse check:

```text
C:\msys64\usr\bin\bash.exe -lc 'export PATH=/mingw64/bin:/usr/bin:$PATH; cd /g/daplink_hs/openocd-hb && ./src/openocd.exe -s tcl -f tcl/interface/hbprobe.cfg -c "shutdown"'
```

Result:

```text
shutdown command invoked
```

`init; shutdown` is not treated as a pass criterion yet because the skeleton does not implement USB open or real SWD operations. The driver registration and config parsing path are verified.

Build issue found and fixed during validation:

```text
jimtcl/configure.gnu without explicit CC failed with:
Error: Could not find a C compiler. Tried: cc, gcc
```

Root cause:

- The build runs through MSYS2 MinGW64, but jimtcl's autosetup executable lookup is sensitive to the Windows executable name/path.
- `jimsh.exe` can execute `gcc --version`, but autosetup's compiler discovery failed when only `gcc` was provided.
- Passing `CC=gcc.exe CXX=g++.exe CC_FOR_BUILD=gcc.exe` makes jimtcl configure deterministic.
- `./bootstrap` was also required because the existing generated `Makefile` still referenced the old `/g/daplink_hs/openocd-lf/...` path after the directory was renamed to `openocd-hb`.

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
- Pass explicit compiler names for jimtcl/autosetup:
  - `CC=gcc.exe`
  - `CXX=g++.exe`
  - `CC_FOR_BUILD=gcc.exe`
- Regenerate the autotools files in the `openocd-hb` path if generated files still reference `openocd-lf`.
- Avoid committing generated-file churn unless we intentionally want the fork to carry regenerated `configure`/`Makefile.in`.
- Run:

```text
./bootstrap
CC=gcc.exe CXX=g++.exe CC_FOR_BUILD=gcc.exe ./configure --enable-hbprobe --enable-cmsis-dap-v2 ...
make
```

## Recommended Next Step

Implement only USB discovery and an `hbprobe info`/ping command first. That proves OpenOCD can open the HBProbe vendor interface before any SWD bitstream protocol is added.
