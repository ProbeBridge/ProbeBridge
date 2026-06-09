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
H750_CORE_HZ = 480_000_000
SWO_CODR = 0x5C003010
SWO_SPPR = 0x5C0030F0
SWO_LAR = 0x5C003FB0
CORESIGHT_UNLOCK = 0xC5ACCE55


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


def set_h750_swo_baud(args, baud, reset):
    prescaler = max(0, (H750_CORE_HZ // baud) - 1)
    if prescaler > 0x1FFF:
        prescaler = 0x1FFF
    reset_cmd = "reset run; sleep 500; " if reset else ""
    cmd = [
        args.openocd,
        "-s",
        args.openocd_scripts,
        "-f",
        "interface/cmsis-dap.cfg",
        "-c",
        "cmsis-dap backend usb_bulk; transport select swd; adapter speed 1000",
        "-f",
        "target/stm32h7x.cfg",
        "-c",
        (
            "init; "
            + reset_cmd
            + f"mww 0x{SWO_LAR:08X} 0x{CORESIGHT_UNLOCK:08X}; "
            + f"mww 0x{SWO_CODR:08X} 0x{prescaler:X}; "
            + f"mww 0x{SWO_SPPR:08X} 0x2; shutdown"
        ),
    ]
    subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return prescaler, H750_CORE_HZ / (prescaler + 1)


def read_swo(baud, seconds, chunk_size, timeout_ms):
    dev = find_usb()
    usb.util.claim_interface(dev, INTERFACE_DAP)
    total = 0
    nonzero_reads = 0
    reads = 0
    sample = bytearray()
    try:
        dev.ctrl_transfer(CTRL_OUT, REQ_SET_MODE, MODE_IDLE, 0, None)
        dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWO_SYNTHETIC, 0, 0, None)
        dap_xfer(dev, [ID_DAP_SWO_TRANSPORT, 1], timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_MODE, DAP_SWO_UART], timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_BAUDRATE] + list(struct.pack("<I", baud)), timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, DAP_SWO_CAPTURE_ACTIVE], timeout_ms)
        req_len = min(chunk_size, 508)
        req = [ID_DAP_SWO_DATA] + list(struct.pack("<H", req_len))
        deadline = time.perf_counter() + seconds
        start = time.perf_counter()
        while time.perf_counter() < deadline:
            resp = dap_xfer(dev, req, timeout_ms)
            if not resp or resp[0] != ID_DAP_SWO_DATA:
                raise RuntimeError(f"bad SWO_Data response: {resp[:8].hex()}")
            count = resp[2] | (resp[3] << 8)
            data = resp[4:4 + count]
            total += count
            reads += 1
            if count:
                nonzero_reads += 1
                if len(sample) < 96:
                    sample.extend(data[:96 - len(sample)])
        elapsed = time.perf_counter() - start
        debug = read_swo_debug_status(dev, timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, 0], timeout_ms)
    finally:
        usb.util.release_interface(dev, INTERFACE_DAP)
        usb.util.dispose_resources(dev)
    return {
        "requested_baud": baud,
        "reads": reads,
        "nonzero_reads": nonzero_reads,
        "bytes": total,
        "seconds": elapsed,
        "mb_per_s": total / elapsed / 1_000_000 if elapsed else 0.0,
        "sample_hex": bytes(sample).hex(),
        "sample_ascii": "".join(chr(b) if b in (9, 10, 13) or 32 <= b <= 126 else "." for b in sample),
        "debug": debug,
    }


def le32(data, offset):
    if offset + 4 > len(data):
        return None
    return struct.unpack_from("<I", data, offset)[0]


def read_swo_debug_status(dev, timeout_ms):
    resp = dap_xfer(dev, [ID_DAP_SWO_EXTENDED_STATUS, 0x83], timeout_ms)
    if not resp or resp[0] != ID_DAP_SWO_EXTENDED_STATUS:
        return {"error": f"bad extended status response: {resp[:8].hex()}"}
    data = resp[1:]
    out = {}
    if len(data) >= 5:
        out["status"] = data[0]
        out["buffered_count"] = le32(data, 1)
    if len(data) >= 62:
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
        first = out.get("rmt_first_symbol")
        if first is not None:
            out["rmt_first_duration0"] = first & 0x7FFF
            out["rmt_first_level0"] = (first >> 15) & 0x1
            out["rmt_first_duration1"] = (first >> 16) & 0x7FFF
            out["rmt_first_level1"] = (first >> 31) & 0x1
    else:
        out["raw_hex"] = data.hex()
    return out


def main():
    parser = argparse.ArgumentParser(description="Sweep H750 CoreSight SWO baud and read through HBProbe DAP_SWO_Data.")
    parser.add_argument("--rates", default="58594,115200,500000,1000000,2000000,5000000")
    parser.add_argument("-t", "--seconds", type=float, default=5.0)
    parser.add_argument("--chunk-size", type=int, default=508)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--openocd", required=True)
    parser.add_argument("--openocd-scripts", required=True)
    parser.add_argument("--out", default="skill/swo_rate_sweep_results.json")
    parser.add_argument("--no-reset", action="store_true")
    args = parser.parse_args()

    results = []
    for index, rate_text in enumerate(args.rates.split(",")):
        rate = int(rate_text.strip())
        prescaler, actual = set_h750_swo_baud(args, rate, reset=(index == 0 and not args.no_reset))
        time.sleep(0.2)
        result = read_swo(round(actual), args.seconds, args.chunk_size, args.timeout_ms)
        result["prescaler"] = prescaler
        result["actual_baud"] = actual
        result["stable_pass"] = result["bytes"] > 0 and result["nonzero_reads"] > (result["reads"] // 2)
        print(json.dumps(result, ensure_ascii=False), flush=True)
        results.append(result)

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(results, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
