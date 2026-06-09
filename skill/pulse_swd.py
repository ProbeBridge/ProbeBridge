#!/usr/bin/env python3
from __future__ import annotations

import argparse
import struct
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

REQ_SET_SWD_SPI_ACCEL = 0x07

ID_DAP_CONNECT = 0x02
ID_DAP_DISCONNECT = 0x03
ID_DAP_SWJ_CLOCK = 0x11
ID_DAP_SWJ_SEQUENCE = 0x12
ID_DAP_SWD_SEQUENCE = 0x1D

DAP_PORT_SWD = 1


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


def set_swd_spi_accel(dev, enabled: bool, clock_khz: int, timeout_ms: int) -> None:
    dev.ctrl_transfer(0x40, REQ_SET_SWD_SPI_ACCEL, 1 if enabled else 0, clock_khz, None, timeout=timeout_ms)


def dap_xfer(dev, payload: bytes | list[int], timeout_ms: int) -> bytes:
    packet = bytes(payload)
    dev.write(EP_DAP_OUT, packet, timeout=timeout_ms)
    return bytes(dev.read(EP_DAP_IN, 512, timeout=timeout_ms))


def expect_ok(resp: bytes, command: int) -> None:
    if len(resp) < 2 or resp[0] != command or resp[1] != 0:
        raise RuntimeError(f"DAP command 0x{command:02x} failed: {resp[:16].hex()}")


def expect_connect(resp: bytes) -> None:
    if len(resp) < 2 or resp[0] != ID_DAP_CONNECT or resp[1] != DAP_PORT_SWD:
        raise RuntimeError(f"DAP_Connect failed: {resp[:16].hex()}")


def swj_sequence(dev, bit_count: int, fill: int, timeout_ms: int) -> None:
    encoded_count = bit_count & 0xFF
    byte_count = (bit_count + 7) // 8
    payload = [ID_DAP_SWJ_SEQUENCE, encoded_count] + [fill & 0xFF] * byte_count
    expect_ok(dap_xfer(dev, payload, timeout_ms), ID_DAP_SWJ_SEQUENCE)


def swd_sequence_out(dev, bit_count: int, fill: int, timeout_ms: int) -> None:
    encoded_count = bit_count & 0x3F
    byte_count = (bit_count + 7) // 8
    payload = [ID_DAP_SWD_SEQUENCE, 1, encoded_count] + [fill & 0xFF] * byte_count
    expect_ok(dap_xfer(dev, payload, timeout_ms), ID_DAP_SWD_SEQUENCE)


def main() -> int:
    parser = argparse.ArgumentParser(description="Emit deterministic SWD/SWJ clocks through HB Probe CMSIS-DAP.")
    parser.add_argument("--clock", type=int, default=100000)
    parser.add_argument("--loops", type=int, default=8)
    parser.add_argument("--bits", type=int, default=128)
    parser.add_argument("--fill", type=lambda x: int(x, 0), default=0xA5)
    parser.add_argument("--mode", choices=("swj", "swd"), default="swj")
    parser.add_argument("--spi-accel", choices=("keep", "on", "off"), default="keep",
                        help="Enable or disable the experimental SPI3 SWD output-sequence accelerator.")
    parser.add_argument("--spi-khz", type=int, default=1000,
                        help="SPI3 SWCLK target in kHz when --spi-accel on is used; firmware clamps to 100..80000.")
    parser.add_argument("--delay", type=float, default=0.02)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    args = parser.parse_args()

    dev = find_device()
    try:
        if args.spi_accel != "keep":
            set_swd_spi_accel(dev, args.spi_accel == "on", args.spi_khz, args.timeout_ms)
        expect_connect(dap_xfer(dev, [ID_DAP_CONNECT, DAP_PORT_SWD], args.timeout_ms))
        expect_ok(dap_xfer(dev, [ID_DAP_SWJ_CLOCK] + list(struct.pack("<I", args.clock)), args.timeout_ms),
                  ID_DAP_SWJ_CLOCK)
        for _ in range(args.loops):
            if args.mode == "swj":
                swj_sequence(dev, args.bits, args.fill, args.timeout_ms)
            else:
                swd_sequence_out(dev, args.bits, args.fill, args.timeout_ms)
            if args.delay:
                time.sleep(args.delay)
        dap_xfer(dev, [ID_DAP_DISCONNECT], args.timeout_ms)
    finally:
        try:
            usb.util.release_interface(dev, INTERFACE_DAP)
        finally:
            usb.util.dispose_resources(dev)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
