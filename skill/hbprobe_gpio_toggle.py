#!/usr/bin/env python3
from __future__ import annotations

import argparse

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None


VID = 0x0D28
PID = 0x0205
REQ_GPIO_TOGGLE_BENCH = 0x0E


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


def main() -> int:
    parser = argparse.ArgumentParser(description="Run HB Probe GPIO32/GPIO48 raw toggle benchmark.")
    parser.add_argument("--loops", type=int, default=10000)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    args = parser.parse_args()

    loops = max(0, min(args.loops, 0xFFFFFFFF))
    dev = find_device()
    try:
        dev.ctrl_transfer(0x40, REQ_GPIO_TOGGLE_BENCH,
                          (loops >> 16) & 0xFFFF, loops & 0xFFFF,
                          None, timeout=args.timeout_ms)
    finally:
        usb.util.dispose_resources(dev)
    print(f"gpio_toggle_loops={loops}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
