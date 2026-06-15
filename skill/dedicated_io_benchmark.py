#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import struct
from datetime import datetime
from pathlib import Path

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None


VID = 0x0D28
PID = 0x0205
REQ_DEDIC_IO_BENCH = 0x18
INFO_FORMAT = "<IHHIIIIIIIIIIiIiIIIII"
INFO_FIELDS = [
    "magic",
    "version",
    "mode",
    "status",
    "iterations",
    "bits",
    "cpu_hz",
    "cycles",
    "cycles_per_bit_x1000",
    "swclk_khz",
    "checksum",
    "dedicated_out_mask",
    "dedicated_in_mask",
    "dedicated_init_err",
    "current_core",
    "dedicated_core",
    "swclk_out_sel",
    "swdio_out_sel",
    "swclk_output_enabled",
    "swdio_output_enabled",
    "bench_gpio",
]
INFO_SIZE = struct.calcsize(INFO_FORMAT)
MAGIC = 0x4442494F

MODES = {
    "toggle-setclr": 0,
    "toggle-writeall": 1,
    "read-setclr": 2,
    "read-writeall": 3,
    "write-writeall": 4,
    "write-setclr-track": 5,
    "gpio48-toggle-setclr": 6,
}
MODE_NAMES = {value: key for key, value in MODES.items()}


def find_device() -> usb.core.Device:
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise SystemExit(f"USB device {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


def run_mode(mode: int, iterations: int, timeout_ms: int) -> dict[str, int | float | str]:
    dev = find_device()
    try:
        data = dev.ctrl_transfer(
            0xC0,
            REQ_DEDIC_IO_BENCH,
            mode & 0xFFFF,
            iterations & 0xFFFF,
            INFO_SIZE,
            timeout=timeout_ms,
        )
    finally:
        usb.util.dispose_resources(dev)

    raw = bytes(data)
    if len(raw) < INFO_SIZE:
        raise SystemExit(f"short response: got {len(raw)} bytes, expected {INFO_SIZE}")
    values = struct.unpack(INFO_FORMAT, raw[:INFO_SIZE])
    result = dict(zip(INFO_FIELDS, values))
    if result["magic"] != MAGIC:
        raise SystemExit(f"bad magic: 0x{result['magic']:08x}")
    result["mode_name"] = MODE_NAMES.get(int(result["mode"]), f"mode-{result['mode']}")
    result["swclk_mhz"] = int(result["swclk_khz"]) / 1000.0
    result["cycles_per_bit"] = int(result["cycles_per_bit_x1000"]) / 1000.0
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description="Run ESP32-P4 HBProbe dedicated GPIO raw SWCLK/SWDIO benchmark.")
    parser.add_argument("--mode", choices=["all", *MODES.keys()], default="all")
    parser.add_argument("--iterations", type=int, default=4096,
                        help="Number of 32-bit groups; 0 lets firmware use its default.")
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("--json-out", default="")
    args = parser.parse_args()

    if args.iterations < 0:
        raise SystemExit("--iterations must be >= 0")
    iterations = min(args.iterations, 0xFFFF)
    mode_items = MODES.items() if args.mode == "all" else [(args.mode, MODES[args.mode])]

    results = []
    for name, mode in mode_items:
        result = run_mode(mode, iterations, args.timeout_ms)
        results.append(result)
        print(
            f"{name:20s} status=0x{result['status']:08x} "
            f"bits={result['bits']} cycles={result['cycles']} "
            f"cycles/bit={result['cycles_per_bit']:.3f} "
            f"swclk={result['swclk_mhz']:.3f}MHz "
            f"core={result['current_core']}/{result['dedicated_core']} "
            f"gpio={result['bench_gpio']} "
            f"oe={result['swclk_output_enabled']}/{result['swdio_output_enabled']} "
            f"checksum=0x{result['checksum']:08x}"
        )

    payload = {
        "timestamp": datetime.now().isoformat(timespec="seconds"),
        "vid": VID,
        "pid": PID,
        "iterations_requested": iterations,
        "results": results,
    }
    if args.json_out:
        out = Path(args.json_out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(payload, indent=2), encoding="utf-8")
        print(f"json={out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
