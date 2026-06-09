#!/usr/bin/env python3
import argparse
import json
import struct
import subprocess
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
ID_DAP_SWO_EXTENDED_STATUS = 0x1E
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


def le32(data, offset):
    return struct.unpack_from("<I", data, offset)[0] if offset + 4 <= len(data) else None


def debug_status(dev, timeout_ms):
    resp = dap_xfer(dev, [ID_DAP_SWO_EXTENDED_STATUS, 0x83], timeout_ms)
    data = resp[1:]
    out = {"raw_hex": data.hex()}
    if len(data) >= 62:
        out["status"] = data[0]
        out["buffered_count"] = le32(data, 1)
        off = 5
        out["gpio_level"] = data[off]
        off += 1
        for name in (
            "gpio_edges",
            "uart_actual_baud",
            "uart_data_events",
            "uart_break_events",
            "uart_buffer_full_events",
            "uart_fifo_ovf_events",
            "uart_frame_err_events",
            "uart_parity_err_events",
            "rmt_init_err",
            "rmt_recv_err",
            "rmt_done_count",
            "rmt_symbol_count",
            "rmt_last_symbol_count",
            "rmt_first_symbol",
        ):
            out[name] = le32(data, off)
            off += 4
    return out


def read_data(dev, timeout_ms, seconds):
    raw = bytearray()
    req = [ID_DAP_SWO_DATA] + list(struct.pack("<H", 508))
    deadline = time.perf_counter() + seconds
    while time.perf_counter() < deadline:
        resp = dap_xfer(dev, req, timeout_ms)
        if resp and resp[0] == ID_DAP_SWO_DATA:
            count = resp[2] | (resp[3] << 8)
            raw.extend(resp[4:4 + count])
    return bytes(raw)


def main():
    parser = argparse.ArgumentParser(description="Start HBProbe SWO capture, run an external ITM stimulus, then read diagnostics.")
    parser.add_argument("--baud", type=int, default=2_000_000)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--read-seconds", type=float, default=1.0)
    parser.add_argument("--stimulus", default=r"skill\run_h750_manual_swo_itm.cmd")
    parser.add_argument("--out", default="")
    args = parser.parse_args()

    dev = find_usb()
    usb.util.claim_interface(dev, INTERFACE_DAP)
    try:
        dev.ctrl_transfer(CTRL_OUT, REQ_SET_MODE, MODE_IDLE, 0, None)
        dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWO_SYNTHETIC, 0, 0, None)
        dap_xfer(dev, [ID_DAP_SWO_TRANSPORT, 1], args.timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_MODE, DAP_SWO_UART], args.timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_BAUDRATE] + list(struct.pack("<I", args.baud)), args.timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, DAP_SWO_CAPTURE_ACTIVE], args.timeout_ms)
    finally:
        usb.util.release_interface(dev, INTERFACE_DAP)
        usb.util.dispose_resources(dev)

    stimulus_cp = subprocess.run(args.stimulus, shell=True, check=False,
                                 capture_output=True, text=True)
    time.sleep(0.1)

    dev = find_usb()
    usb.util.claim_interface(dev, INTERFACE_DAP)
    try:
        before_data = debug_status(dev, args.timeout_ms)
        raw = read_data(dev, args.timeout_ms, args.read_seconds)
        after_data = debug_status(dev, args.timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, 0], args.timeout_ms)
    finally:
        usb.util.release_interface(dev, INTERFACE_DAP)
        usb.util.dispose_resources(dev)

    result = {
        "before_read": before_data,
        "bytes": len(raw),
        "sample_hex": raw[:96].hex(),
        "after_read": after_data,
        "stimulus_returncode": stimulus_cp.returncode,
    }
    text = json.dumps(result, indent=2)
    if args.out:
        Path(args.out).write_text(text + "\n", encoding="utf-8")
    print(text)


if __name__ == "__main__":
    main()
