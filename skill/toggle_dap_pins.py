#!/usr/bin/env python3
from __future__ import annotations

import argparse
import time

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None


VID = 0x0D28
PID = 0x0205
INTERFACE_DAP = 2
EP_DAP_OUT = 0x01
EP_DAP_IN = 0x81

ID_DAP_CONNECT = 0x02
ID_DAP_DISCONNECT = 0x03
ID_DAP_SWJ_PINS = 0x10
DAP_PORT_SWD = 1

PIN_SWCLK = 1 << 0
PIN_SWDIO = 1 << 1


def find_device():
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise SystemExit(f"USB device {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    usb.util.claim_interface(dev, INTERFACE_DAP)
    return dev


def dap_xfer(dev, payload: list[int], timeout_ms: int) -> bytes:
    dev.write(EP_DAP_OUT, bytes(payload), timeout=timeout_ms)
    return bytes(dev.read(EP_DAP_IN, 512, timeout=timeout_ms))


def set_pins(dev, swclk: int, swdio: int, timeout_ms: int) -> int:
    value = (PIN_SWCLK if swclk else 0) | (PIN_SWDIO if swdio else 0)
    select = PIN_SWCLK | PIN_SWDIO
    resp = dap_xfer(dev, [ID_DAP_SWJ_PINS, value, select, 0, 0, 0, 0], timeout_ms)
    if len(resp) < 2 or resp[0] != ID_DAP_SWJ_PINS:
        raise RuntimeError(f"DAP_SWJ_Pins failed: {resp[:16].hex()}")
    return resp[1]


def main() -> int:
    parser = argparse.ArgumentParser(description="Slowly toggle CMSIS-DAP SWCLK/SWDIO pins for LA path checks.")
    parser.add_argument("--rate", type=float, default=100.0, help="Toggle rate in Hz.")
    parser.add_argument("--duration", type=float, default=5.0)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    args = parser.parse_args()

    dev = find_device()
    try:
        resp = dap_xfer(dev, [ID_DAP_CONNECT, DAP_PORT_SWD], args.timeout_ms)
        if len(resp) < 2 or resp[0] != ID_DAP_CONNECT or resp[1] != DAP_PORT_SWD:
            raise RuntimeError(f"DAP_Connect failed: {resp[:16].hex()}")

        half_period = 0.5 / args.rate
        end = time.monotonic() + args.duration
        count = 0
        last_read = 0
        while time.monotonic() < end:
            last_read = set_pins(dev, 1, 0, args.timeout_ms)
            time.sleep(half_period)
            last_read = set_pins(dev, 0, 1, args.timeout_ms)
            time.sleep(half_period)
            count += 1
        set_pins(dev, 1, 1, args.timeout_ms)
        print(f"cycles={count} last_read=0x{last_read:02x}")
    finally:
        try:
            dap_xfer(dev, [ID_DAP_DISCONNECT], args.timeout_ms)
        except Exception:
            pass
        try:
            usb.util.release_interface(dev, INTERFACE_DAP)
        finally:
            usb.util.dispose_resources(dev)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
