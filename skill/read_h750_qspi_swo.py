#!/usr/bin/env python3
import argparse
import struct
import time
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
EP_DAP_OUT = 0x01
EP_DAP_IN = 0x81

CTRL_OUT = 0x40
REQ_SET_MODE = 0x01
REQ_SET_SWO_SYNTHETIC = 0x05
MODE_IDLE = 0

ID_DAP_SWO_TRANSPORT = 0x17
ID_DAP_SWO_MODE = 0x18
ID_DAP_SWO_BAUDRATE = 0x19
ID_DAP_SWO_CONTROL = 0x1A
ID_DAP_SWO_DATA = 0x1C
ID_DAP_RESET_TARGET = 0x0A

DAP_SWO_UART = 1
DAP_SWO_CAPTURE_ACTIVE = 1


def find_usb():
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise RuntimeError(f"USB device {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


def dap_xfer(dev, payload, timeout_ms):
    dev.write(EP_DAP_OUT, bytes(payload), timeout=timeout_ms)
    return bytes(dev.read(EP_DAP_IN, 512, timeout=timeout_ms))


def enable_swo(dev, baud, timeout_ms):
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_MODE, MODE_IDLE, 0, None)
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWO_SYNTHETIC, 0, 0, None)
    dap_xfer(dev, [ID_DAP_SWO_TRANSPORT, 1], timeout_ms)
    dap_xfer(dev, [ID_DAP_SWO_MODE, DAP_SWO_UART], timeout_ms)
    dap_xfer(dev, [ID_DAP_SWO_BAUDRATE] + list(struct.pack("<I", baud)), timeout_ms)
    dap_xfer(dev, [ID_DAP_SWO_CONTROL, DAP_SWO_CAPTURE_ACTIVE], timeout_ms)


def disable_swo(dev, timeout_ms):
    try:
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, 0], timeout_ms)
    except usb.core.USBError:
        pass


def read_swo_chunk(dev, request_len, timeout_ms):
    req = [ID_DAP_SWO_DATA] + list(struct.pack("<H", request_len))
    resp = dap_xfer(dev, req, timeout_ms)
    if not resp or resp[0] != ID_DAP_SWO_DATA:
        raise RuntimeError(f"bad SWO_Data response: {resp[:8].hex()}")
    count = resp[2] | (resp[3] << 8)
    return resp[4:4 + count]


def ascii_view(data):
    out = []
    for value in data:
        if value in (9, 10, 13) or 32 <= value <= 126:
            out.append(chr(value))
    return "".join(out)


def main():
    parser = argparse.ArgumentParser(description="Read H750 QSPI scan text from HBProbe CMSIS-DAP SWO.")
    parser.add_argument("-t", "--seconds", type=float, default=12.0)
    parser.add_argument("--swo-baud", type=int, default=5000000)
    parser.add_argument("--chunk-size", type=int, default=508)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--no-reset", action="store_true", help="Do not send DAP_ResetTarget before reading.")
    parser.add_argument("--out", default="skill/h750_qspi_swo_scan.txt")
    args = parser.parse_args()

    dev = find_usb()
    usb.util.claim_interface(dev, INTERFACE_DAP)
    raw = bytearray()
    text = ""
    try:
        enable_swo(dev, args.swo_baud, args.timeout_ms)
        if not args.no_reset:
            dap_xfer(dev, [ID_DAP_RESET_TARGET], args.timeout_ms)
        deadline = time.perf_counter() + args.seconds
        while time.perf_counter() < deadline:
            chunk = read_swo_chunk(dev, min(args.chunk_size, 508), args.timeout_ms)
            if chunk:
                raw.extend(chunk)
                text = ascii_view(raw)
                print(ascii_view(chunk), end="", flush=True)
                if "QSCAN END" in text:
                    # Keep reading briefly in case a full repeated report is in flight.
                    time.sleep(0.2)
                    break
    finally:
        disable_swo(dev, args.timeout_ms)
        usb.util.release_interface(dev, INTERFACE_DAP)
        usb.util.dispose_resources(dev)

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text, encoding="utf-8")
    raw_out = out.with_suffix(out.suffix + ".bin")
    raw_out.write_bytes(bytes(raw))
    print(f"\n\nwrote {out} and {raw_out}")


if __name__ == "__main__":
    main()
