#!/usr/bin/env python3
from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None


VID = 0x0D28
PID = 0x0205
INTERFACE_DAP = 2
REQ_SET_SWD_SPI_ACCEL = 0x07
REQ_SET_SWD_IO_MODE = 0x0A
REQ_SET_SWD_DELAY = 0x0B

IO_MODES = {
    "gpio": 0,
    "spi-split": 1,
    "spi-req": 2,
    "spi-rx32": 3,
    "spi-byte": 4,
    "spi-data32": 6,
    "dedic-spi-data32": 7,
    "dedic-spi-data33": 8,
    "dedic-spi-data34": 9,
    "spi-reqack-dummy": 10,
    "spi-reqack-rx": 11,
    "spi-reqack-split": 12,
}

DELAY_SELECTORS = {
    "clear": 0,
    "line": 1,
    "write": 2,
    "read": 3,
    "cycle": 4,
    "all": 5,
}


def find_device():
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise SystemExit(f"USB device {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


def set_swd_spi_accel(enabled: bool, clock_khz: int, timeout_ms: int) -> None:
    dev = find_device()
    try:
        dev.ctrl_transfer(0x40, REQ_SET_SWD_SPI_ACCEL, 1 if enabled else 0, clock_khz, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def set_swd_io_mode(mode: str, clock_khz: int, timeout_ms: int) -> None:
    mode_value = IO_MODES[mode]
    value = (mode_value & 0x0F) | ((clock_khz >> 16) << 4)
    index = clock_khz & 0xFFFF
    dev = find_device()
    try:
        dev.ctrl_transfer(0x40, REQ_SET_SWD_IO_MODE, value, index, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def set_swd_delay(selector: str, delay: int, timeout_ms: int) -> None:
    value = (DELAY_SELECTORS[selector] & 0x0F) | ((delay >> 16) << 4)
    index = delay & 0xFFFF
    dev = find_device()
    try:
        dev.ctrl_transfer(0x40, REQ_SET_SWD_DELAY, value, index, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def openocd_scripts_dir() -> str | None:
    exe = shutil.which("openocd")
    if not exe:
        return None
    path = Path(exe).resolve()
    for parent in path.parents:
        candidate = parent / "openocd" / "scripts"
        if (candidate / "interface" / "cmsis-dap.cfg").exists():
            return str(candidate)
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description="Set HB Probe SWD SPI mode and run one OpenOCD SWD transaction.")
    parser.add_argument("--spi-accel", choices=("on", "off"), default="off")
    parser.add_argument("--io-mode", choices=tuple(IO_MODES), default=None,
                        help="Explicit SWD I/O mode. Overrides --spi-accel when set.")
    parser.add_argument("--spi-khz", type=int, default=1000)
    parser.add_argument("--adapter-khz", type=int, default=100)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--clear-delay", action="store_true")
    parser.add_argument("--all-delay", type=int)
    parser.add_argument("--line-delay", type=int)
    parser.add_argument("--write-delay", type=int)
    parser.add_argument("--read-delay", type=int)
    parser.add_argument("--cycle-delay", type=int)
    parser.add_argument("--log", type=Path, help="Optional path to write combined OpenOCD stdout/stderr.")
    args = parser.parse_args()

    if args.io_mode is not None:
        set_swd_io_mode(args.io_mode, args.spi_khz, args.timeout_ms)
    else:
        set_swd_spi_accel(args.spi_accel == "on", args.spi_khz, args.timeout_ms)

    if args.clear_delay:
        set_swd_delay("clear", 0, args.timeout_ms)
    if args.all_delay is not None:
        set_swd_delay("all", args.all_delay, args.timeout_ms)
    for selector in ("line", "write", "read", "cycle"):
        delay = getattr(args, f"{selector}_delay")
        if delay is not None:
            set_swd_delay(selector, delay, args.timeout_ms)

    cmd = ["openocd"]
    scripts = openocd_scripts_dir()
    if scripts:
        cmd += ["-s", scripts]
    cmd += [
        "-f", "interface/cmsis-dap.cfg",
        "-c", "cmsis-dap backend usb_bulk; transport select swd",
        "-f", "target/stm32h7x.cfg",
        "-c", f"adapter speed {args.adapter_khz}",
        "-c", "init; dap info; shutdown",
    ]
    result = subprocess.run(cmd, check=False, capture_output=args.log is not None, text=True)
    if args.log is not None:
        combined = (result.stdout or "") + (result.stderr or "")
        args.log.parent.mkdir(parents=True, exist_ok=True)
        args.log.write_text(combined, encoding="utf-8")
        if result.stdout:
            print(result.stdout, end="")
        if result.stderr:
            print(result.stderr, end="", file=sys.stderr)
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
