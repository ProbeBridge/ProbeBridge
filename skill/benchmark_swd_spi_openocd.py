#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import time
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
REQ_SET_SWD_SPI_ACCEL = 0x07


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


def resolve_openocd() -> tuple[str, str | None]:
    exe = shutil.which("openocd")
    if not exe:
        raise SystemExit("openocd not found in PATH")
    path = Path(exe).resolve()
    for parent in path.parents:
        scripts = parent / "openocd" / "scripts"
        if (scripts / "interface" / "cmsis-dap.cfg").exists():
            return str(path), str(scripts)
    return str(path), None


def make_pattern(path: Path, size: int) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    chunk = bytes(((i * 73 + 19) & 0xFF) for i in range(4096))
    with path.open("wb") as f:
        remaining = size
        while remaining:
            n = min(remaining, len(chunk))
            f.write(chunk[:n])
            remaining -= n


def tcl_path(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def run_openocd(openocd: str, scripts: str | None, adapter_khz: int, command: str, timeout: float) -> dict[str, object]:
    cmd = [openocd]
    if scripts:
        cmd += ["-s", scripts]
    cmd += [
        "-f", "interface/cmsis-dap.cfg",
        "-c", f"cmsis-dap backend usb_bulk; transport select swd; adapter speed {adapter_khz}",
        "-f", "target/stm32h7x.cfg",
        "-c", command,
    ]
    t0 = time.perf_counter()
    cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    elapsed = time.perf_counter() - t0
    text = (cp.stdout or "") + "\n" + (cp.stderr or "")
    clock_match = re.search(r"clock speed\s+(\d+)\s+kHz", text)
    return {
        "returncode": cp.returncode,
        "elapsed_s": elapsed,
        "actual_clock_khz": int(clock_match.group(1)) if clock_match else None,
        "stdout_tail": "\n".join((cp.stdout or "").splitlines()[-30:]),
        "stderr_tail": "\n".join((cp.stderr or "").splitlines()[-60:]),
        "cmd": cmd,
    }


def measure_one(openocd: str, scripts: str | None, adapter_khz: int, address: int,
                in_bin: Path, out_bin: Path, timeout: float) -> dict[str, object]:
    size = in_bin.stat().st_size
    if out_bin.exists():
        out_bin.unlink()

    common_init = "init; reset halt; "
    write_cmd = common_init + f'load_image "{tcl_path(in_bin)}" 0x{address:08X} bin; shutdown'
    write = run_openocd(openocd, scripts, adapter_khz, write_cmd, timeout)

    read_cmd = common_init + f'dump_image "{tcl_path(out_bin)}" 0x{address:08X} {size}; shutdown'
    read = run_openocd(openocd, scripts, adapter_khz, read_cmd, timeout)

    verify_ok = False
    if read["returncode"] == 0 and out_bin.exists() and out_bin.stat().st_size == size:
        verify_ok = in_bin.read_bytes() == out_bin.read_bytes()

    return {
        "adapter_khz": adapter_khz,
        "actual_write_clock_khz": write["actual_clock_khz"],
        "actual_read_clock_khz": read["actual_clock_khz"],
        "size_bytes": size,
        "write_elapsed_s": write["elapsed_s"],
        "read_elapsed_s": read["elapsed_s"],
        "write_MBps": size / write["elapsed_s"] / 1_000_000 if write["elapsed_s"] > 0 else 0,
        "read_MBps": size / read["elapsed_s"] / 1_000_000 if read["elapsed_s"] > 0 else 0,
        "verify_ok": verify_ok,
        "write_returncode": write["returncode"],
        "read_returncode": read["returncode"],
        "write_stderr_tail": write["stderr_tail"],
        "read_stderr_tail": read["stderr_tail"],
    }


def parse_int_list(text: str) -> list[int]:
    return [int(part.strip(), 0) for part in text.split(",") if part.strip()]


def main() -> int:
    parser = argparse.ArgumentParser(description="Benchmark HB Probe SWD SRAM read/write with SPI sequence mode toggled.")
    parser.add_argument("--adapter-khz", default="100,500,1000,1800,2500,4000,6000,8000")
    parser.add_argument("--spi-khz", type=int, default=1000)
    parser.add_argument("--spi-accel", choices=("on", "off"), default="on")
    parser.add_argument("--address", type=lambda x: int(x, 0), default=0x24000000)
    parser.add_argument("--size", type=lambda x: int(x, 0), default=256 * 1024)
    parser.add_argument("--out", default=r"skill\swd_spi_rw_benchmark_results.json")
    parser.add_argument("--work-dir", default=r"skill\swd_spi_rw_benchmark")
    parser.add_argument("--timeout", type=float, default=60.0)
    args = parser.parse_args()

    set_swd_spi_accel(args.spi_accel == "on", args.spi_khz, 2000)
    openocd, scripts = resolve_openocd()
    work = Path(args.work_dir)
    work.mkdir(parents=True, exist_ok=True)
    in_bin = work / "swd_rw_pattern.bin"
    make_pattern(in_bin, args.size)

    results: list[dict[str, object]] = []
    for adapter_khz in parse_int_list(args.adapter_khz):
        out_bin = work / f"swd_rw_readback_{adapter_khz}.bin"
        print(f"adapter={adapter_khz}kHz spi={args.spi_accel}@{args.spi_khz}kHz size={args.size}")
        item = measure_one(openocd, scripts, adapter_khz, args.address, in_bin, out_bin, args.timeout)
        results.append(item)
        print(json.dumps({
            "adapter_khz": adapter_khz,
            "actual_write_clock_khz": item["actual_write_clock_khz"],
            "actual_read_clock_khz": item["actual_read_clock_khz"],
            "write_MBps": round(float(item["write_MBps"]), 4),
            "read_MBps": round(float(item["read_MBps"]), 4),
            "verify_ok": item["verify_ok"],
            "write_rc": item["write_returncode"],
            "read_rc": item["read_returncode"],
        }, ensure_ascii=False))

    payload = {
        "timestamp": datetime.now().isoformat(timespec="seconds"),
        "spi_accel": args.spi_accel,
        "spi_khz": args.spi_khz,
        "address": args.address,
        "size_bytes": args.size,
        "openocd": openocd,
        "openocd_scripts": scripts,
        "results": results,
    }
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(payload, indent=2), encoding="utf-8")
    print(f"results={out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
