#!/usr/bin/env python3
import argparse
import json
import struct
import threading
import time
from pathlib import Path

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None
    list_ports = None

VID = 0x0D28
PID = 0x0205

INTERFACE_DAP = 2
EP_DAP_OUT = 0x01
EP_DAP_IN = 0x81

REQ_SET_MODE = 0x01
REQ_GET_STATS = 0x03
REQ_SET_CDC_MODE = 0x04
REQ_SET_SWO_SYNTHETIC = 0x05
MODE_IDLE = 0
CDC_MODE_UART = 0
CDC_MODE_SINK = 1
CDC_MODE_SOURCE = 2
CDC_MODE_ECHO = 3
CDC_MODE_BIDIR = 4

CTRL_OUT = 0x40
CTRL_IN = 0xC0
STATS_FMT = "<IHHQQQQQII"

ID_DAP_INFO = 0x00
ID_DAP_SWO_TRANSPORT = 0x17
ID_DAP_SWO_MODE = 0x18
ID_DAP_SWO_BAUDRATE = 0x19
ID_DAP_SWO_CONTROL = 0x1A
ID_DAP_SWO_DATA = 0x1C

DAP_ID_VENDOR = 1
DAP_ID_PRODUCT = 2
DAP_ID_SER_NUM = 3
DAP_ID_CAPABILITIES = 0xF0
DAP_ID_PACKET_SIZE = 0xFF
DAP_SWO_UART = 1
DAP_SWO_CAPTURE_ACTIVE = 1


def mbps(byte_count, elapsed):
    return byte_count / elapsed / 1_000_000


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


def claim_dap(dev):
    usb.util.claim_interface(dev, INTERFACE_DAP)


def release_dap(dev):
    try:
        usb.util.release_interface(dev, INTERFACE_DAP)
    except usb.core.USBError:
        pass


def set_idle(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_MODE, MODE_IDLE, 0, None)


def ctrl_out(request, value=0):
    dev = find_usb()
    try:
        dev.ctrl_transfer(CTRL_OUT, request, value, 0, None)
    finally:
        usb.util.dispose_resources(dev)


def dap_xfer(dev, payload, timeout_ms):
    packet = bytes(payload)
    dev.write(EP_DAP_OUT, packet, timeout=timeout_ms)
    return bytes(dev.read(EP_DAP_IN, 512, timeout=timeout_ms))


def dap_info(dev, info_id, timeout_ms):
    resp = dap_xfer(dev, [ID_DAP_INFO, info_id], timeout_ms)
    if resp[0] != ID_DAP_INFO:
        raise RuntimeError(f"bad DAP_Info response: {resp[:8].hex()}")
    length = resp[1]
    return resp[2:2 + length]


def run_dap_info(args):
    dev = find_usb()
    claim_dap(dev)
    try:
        set_idle(dev)
        fields = {
            "vendor": dap_info(dev, DAP_ID_VENDOR, args.timeout_ms).rstrip(b"\0").decode(errors="replace"),
            "product": dap_info(dev, DAP_ID_PRODUCT, args.timeout_ms).rstrip(b"\0").decode(errors="replace"),
            "serial": dap_info(dev, DAP_ID_SER_NUM, args.timeout_ms).rstrip(b"\0").decode(errors="replace"),
            "capabilities": dap_info(dev, DAP_ID_CAPABILITIES, args.timeout_ms).hex(),
            "packet_size": struct.unpack("<H", dap_info(dev, DAP_ID_PACKET_SIZE, args.timeout_ms))[0],
        }
    finally:
        release_dap(dev)
    return fields


def run_ep0(args):
    dev = find_usb()
    payload_len = struct.calcsize(STATS_FMT)
    total = 0
    count = 0
    deadline = time.perf_counter() + args.seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        raw = dev.ctrl_transfer(CTRL_IN, REQ_GET_STATS, 0, 0, payload_len, timeout=args.timeout_ms)
        total += len(raw)
        count += 1
    elapsed = time.perf_counter() - start
    return {
        "direction": "ep0_device_to_pc",
        "transfers": count,
        "bytes": total,
        "seconds": elapsed,
        "mb_per_s": mbps(total, elapsed),
    }


def run_swo(args):
    dev = find_usb()
    claim_dap(dev)
    total = 0
    reads = 0
    try:
        set_idle(dev)
        dap_xfer(dev, [ID_DAP_SWO_TRANSPORT, 1], args.timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_MODE, DAP_SWO_UART], args.timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_BAUDRATE] + list(struct.pack("<I", args.swo_baud)), args.timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, DAP_SWO_CAPTURE_ACTIVE], args.timeout_ms)
        request_len = min(args.chunk_size, 508)
        req = [ID_DAP_SWO_DATA] + list(struct.pack("<H", request_len))
        deadline = time.perf_counter() + args.seconds
        start = time.perf_counter()
        while time.perf_counter() < deadline:
            resp = dap_xfer(dev, req, args.timeout_ms)
            if resp[0] != ID_DAP_SWO_DATA:
                raise RuntimeError(f"bad SWO_Data response: {resp[:8].hex()}")
            count = resp[2] | (resp[3] << 8)
            if count > request_len:
                raise RuntimeError(f"bad SWO_Data count {count} > {request_len}: {resp[:8].hex()}")
            total += count
            reads += 1
        elapsed = time.perf_counter() - start
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, 0], args.timeout_ms)
    finally:
        release_dap(dev)
    return {
        "direction": "swo_uart_via_dap_swo_data",
        "baud": args.swo_baud,
        "reads": reads,
        "bytes": total,
        "seconds": elapsed,
        "mb_per_s": mbps(total, elapsed),
    }


def run_swo_usb(args):
    ctrl_out(REQ_SET_SWO_SYNTHETIC, 1)
    cleanup_warning = None
    try:
        args.swo_baud = 5000000
        result = run_swo(args)
        result["direction"] = "swo_synthetic_usb_transport"
    finally:
        try:
            ctrl_out(REQ_SET_SWO_SYNTHETIC, 0)
        except usb.core.USBError as exc:
            cleanup_warning = f"failed to disable synthetic SWO mode: {exc}"
    if cleanup_warning:
        result["cleanup_warning"] = cleanup_warning
    return result


def auto_cdc_port():
    if list_ports is None:
        raise RuntimeError("pyserial is required for CDC tests: python -m pip install pyserial")
    matches = []
    for port in list_ports.comports():
        if port.vid == VID and port.pid == PID:
            matches.append(port.device)
    if not matches:
        raise RuntimeError("CDC COM port not found; pass --port COMx")
    return matches[0]


def open_serial(args):
    if serial is None:
        raise RuntimeError("pyserial is required for CDC tests: python -m pip install pyserial")
    port = args.port or auto_cdc_port()
    ser = serial.Serial(port, args.cdc_baud, timeout=0, write_timeout=5)
    ser.dtr = True
    ser.rts = True
    ser.reset_input_buffer()
    ser.reset_output_buffer()
    return ser


def run_cdc_rx(args):
    ser = open_serial(args)
    total = 0
    deadline = time.perf_counter() + args.seconds
    start = time.perf_counter()
    try:
        while time.perf_counter() < deadline:
            data = ser.read(args.chunk_size)
            total += len(data)
    finally:
        port = ser.port
        ser.close()
    elapsed = time.perf_counter() - start
    return {
        "direction": "cdc_device_to_pc",
        "port": port,
        "baud": args.cdc_baud,
        "bytes": total,
        "seconds": elapsed,
        "mb_per_s": mbps(total, elapsed),
    }


def run_cdc_tx(args):
    ser = open_serial(args)
    payload = bytes((i & 0xFF for i in range(args.chunk_size)))
    total = 0
    deadline = time.perf_counter() + args.seconds
    start = time.perf_counter()
    try:
        while time.perf_counter() < deadline:
            total += ser.write(payload)
    finally:
        port = ser.port
        ser.close()
    elapsed = time.perf_counter() - start
    return {
        "direction": "cdc_pc_to_device",
        "port": port,
        "baud": args.cdc_baud,
        "bytes": total,
        "seconds": elapsed,
        "mb_per_s": mbps(total, elapsed),
    }


def run_cdc_bidir(args):
    ser = open_serial(args)
    payload = bytes((0xA5 ^ i) & 0xFF for i in range(args.chunk_size))
    rx_total = 0
    tx_total = 0
    stop = False

    def reader():
        nonlocal rx_total
        while not stop:
            rx_total += len(ser.read(args.chunk_size))

    thread = threading.Thread(target=reader)
    thread.start()
    deadline = time.perf_counter() + args.seconds
    start = time.perf_counter()
    try:
        while time.perf_counter() < deadline:
            tx_total += ser.write(payload)
    finally:
        stop = True
        thread.join(timeout=2)
        port = ser.port
        ser.close()
    elapsed = time.perf_counter() - start
    return {
        "direction": "cdc_bidirectional",
        "port": port,
        "baud": args.cdc_baud,
        "rx_bytes": rx_total,
        "tx_bytes": tx_total,
        "seconds": elapsed,
        "rx_mb_per_s": mbps(rx_total, elapsed),
        "tx_mb_per_s": mbps(tx_total, elapsed),
    }


def run_cdc_uart_rx(args):
    ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_UART)
    return run_cdc_rx(args)


def run_cdc_uart_tx(args):
    ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_UART)
    return run_cdc_tx(args)


def run_cdc_uart_bidir(args):
    ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_UART)
    return run_cdc_bidir(args)


def run_cdc_usb_rx(args):
    ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_SOURCE)
    try:
        result = run_cdc_rx(args)
        result["direction"] = "cdc_usb_device_to_pc"
    finally:
        ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_UART)
    return result


def run_cdc_usb_tx(args):
    ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_SINK)
    try:
        result = run_cdc_tx(args)
        result["direction"] = "cdc_usb_pc_to_device"
    finally:
        ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_UART)
    return result


def run_cdc_usb_bidir(args):
    ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_BIDIR)
    try:
        result = run_cdc_bidir(args)
        result["direction"] = "cdc_usb_bidirectional"
    finally:
        ctrl_out(REQ_SET_CDC_MODE, CDC_MODE_UART)
    return result


def main():
    parser = argparse.ArgumentParser(description="HBProbe DAPLink v2 / CDC / SWO benchmark")
    parser.add_argument("mode", choices=(
        "dap-info", "ep0", "swo", "swo-usb",
        "cdc-rx", "cdc-tx", "cdc-bidir",
        "cdc-usb-rx", "cdc-usb-tx", "cdc-usb-bidir",
    ))
    parser.add_argument("-t", "--seconds", type=float, default=3.0)
    parser.add_argument("-s", "--chunk-size", type=int, default=4096)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--port", help="CDC COM port, for example COM26")
    parser.add_argument("--cdc-baud", type=int, default=5000000)
    parser.add_argument("--swo-baud", type=int, default=5000000)
    parser.add_argument("--json-out", default="skill/dap_cdc_swo_benchmark_results.json")
    args = parser.parse_args()

    runners = {
        "dap-info": run_dap_info,
        "ep0": run_ep0,
        "swo": run_swo,
        "swo-usb": run_swo_usb,
        "cdc-rx": run_cdc_uart_rx,
        "cdc-tx": run_cdc_uart_tx,
        "cdc-bidir": run_cdc_uart_bidir,
        "cdc-usb-rx": run_cdc_usb_rx,
        "cdc-usb-tx": run_cdc_usb_tx,
        "cdc-usb-bidir": run_cdc_usb_bidir,
    }
    result = runners[args.mode](args)
    result["mode"] = args.mode
    result["timestamp"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    print(json.dumps(result, indent=2))
    out = Path(args.json_out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(result, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
