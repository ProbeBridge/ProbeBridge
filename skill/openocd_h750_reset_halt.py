#!/usr/bin/env python3
from pathlib import Path
import subprocess


OPENOCD = Path(r"C:\Users\dev\AppData\Local\Microsoft\WinGet\Packages\xpack-dev-tools.openocd-xpack_Microsoft.Winget.Source_8wekyb3d8bbwe\xpack-openocd-0.12.0-7\bin\openocd.exe")
SCRIPTS = Path(r"C:\Users\dev\AppData\Local\Microsoft\WinGet\Packages\xpack-dev-tools.openocd-xpack_Microsoft.Winget.Source_8wekyb3d8bbwe\xpack-openocd-0.12.0-7\openocd\scripts")


def main() -> int:
    cmd = [
        str(OPENOCD),
        "-s", str(SCRIPTS),
        "-f", "interface/cmsis-dap.cfg",
        "-c", "cmsis-dap backend usb_bulk; transport select swd",
        "-f", "target/stm32h7x.cfg",
        "-c", "adapter speed 100; init; reset halt; shutdown",
    ]
    return subprocess.run(cmd).returncode


if __name__ == "__main__":
    raise SystemExit(main())
