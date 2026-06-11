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
REQ_SET_DAP_PROFILE = 0x08
DEFAULT_OPENOCD = Path(r"G:\daplink_hs\openocd-hb\install\bin\openocd.exe")
DEFAULT_SCRIPTS = Path(r"G:\daplink_hs\openocd-hb\install\share\openocd\scripts")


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
    value = 0
    index = 0
    if enabled:
        if clock_khz < 0:
            raise SystemExit("clock_khz must be >= 0")
        value = 1 | ((clock_khz >> 16) << 1)
        index = clock_khz & 0xFFFF
    try:
        dev.ctrl_transfer(0x40, REQ_SET_SWD_SPI_ACCEL, value, index, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def set_dap_profile(enabled: bool, sample_div: int, timeout_ms: int) -> None:
    dev = find_device()
    try:
        dev.ctrl_transfer(0x40, REQ_SET_DAP_PROFILE, 1 if enabled else 0, sample_div, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def resolve_openocd(openocd_arg: str | None, scripts_arg: str | None) -> tuple[str, str | None]:
    if openocd_arg:
        path = Path(openocd_arg).resolve()
        if not path.exists():
            raise SystemExit(f"openocd not found: {path}")
        scripts = Path(scripts_arg).resolve() if scripts_arg else None
        if scripts and not scripts.exists():
            raise SystemExit(f"OpenOCD scripts path not found: {scripts}")
        return str(path), str(scripts) if scripts else None

    if DEFAULT_OPENOCD.exists():
        scripts = DEFAULT_SCRIPTS if DEFAULT_SCRIPTS.exists() else None
        return str(DEFAULT_OPENOCD), str(scripts) if scripts else None

    exe = shutil.which("openocd")
    if not exe:
        raise SystemExit("openocd not found in PATH")
    path = Path(exe).resolve()
    for parent in path.parents:
        scripts = parent / "openocd" / "scripts"
        if (scripts / "interface" / "cmsis-dap.cfg").exists():
            return str(path), str(scripts)
    return str(path), None


def resolve_interface_cfg(scripts: str | None, requested: str | None) -> str:
    if requested:
        return requested
    if scripts and (Path(scripts) / "interface" / "daplink-bulk.cfg").exists():
        return "interface/daplink-bulk.cfg"
    return "interface/cmsis-dap.cfg"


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


def run_openocd(openocd: str, scripts: str | None, interface_cfg: str,
                adapter_khz: int, command: str, timeout: float) -> dict[str, object]:
    cmd = [openocd]
    if scripts:
        cmd += ["-s", scripts]
    setup_cmd = ""
    if interface_cfg.endswith("cmsis-dap.cfg"):
        setup_cmd = f"cmsis-dap backend usb_bulk; cmsis-dap vid_pid 0x{VID:04x} 0x{PID:04x}; transport select swd"
    cmd += [
        "-f", interface_cfg,
    ]
    if setup_cmd:
        cmd += ["-c", setup_cmd]
    cmd += [
        "-f", "target/stm32h7x.cfg",
        "-c", f"adapter speed {adapter_khz}",
        "-c", command,
    ]
    t0 = time.perf_counter()
    try:
        cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        elapsed = time.perf_counter() - t0
        stdout = exc.stdout if isinstance(exc.stdout, str) else (exc.stdout or b"").decode(errors="replace")
        stderr = exc.stderr if isinstance(exc.stderr, str) else (exc.stderr or b"").decode(errors="replace")
        return {
            "returncode": -999,
            "elapsed_s": elapsed,
            "actual_clock_khz": None,
            "stdout_tail": "\n".join(stdout.splitlines()[-30:]),
            "stderr_tail": "\n".join((stderr + f"\nTIMEOUT after {timeout}s").splitlines()[-60:]),
            "output_text": stdout + "\n" + stderr,
            "cmd": cmd,
        }
    elapsed = time.perf_counter() - t0
    text = (cp.stdout or "") + "\n" + (cp.stderr or "")
    clock_match = re.search(r"clock speed\s+(\d+)\s+kHz", text)
    return {
        "returncode": cp.returncode,
        "elapsed_s": elapsed,
        "actual_clock_khz": int(clock_match.group(1)) if clock_match else None,
        "stdout_tail": "\n".join((cp.stdout or "").splitlines()[-30:]),
        "stderr_tail": "\n".join((cp.stderr or "").splitlines()[-60:]),
        "output_text": text,
        "cmd": cmd,
    }


def measure_one(openocd: str, scripts: str | None, interface_cfg: str, adapter_khz: int, address: int,
                in_bin: Path, out_bin: Path, timeout: float) -> dict[str, object]:
    size = in_bin.stat().st_size
    if out_bin.exists():
        out_bin.unlink()

    command = (
        "init; reset halt; "
        f'echo "HB_WRITE_TIME [time {{load_image "{tcl_path(in_bin)}" 0x{address:08X} bin}} 1]"; '
        f'echo "HB_READ_TIME [time {{dump_image "{tcl_path(out_bin)}" 0x{address:08X} {size}}} 1]"; '
        "shutdown"
    )
    run = run_openocd(openocd, scripts, interface_cfg, adapter_khz, command, timeout)
    text = str(run.get("output_text", ""))
    write_us_match = re.search(r"HB_WRITE_TIME\s+(\d+)\s+microseconds", text)
    read_us_match = re.search(r"HB_READ_TIME\s+(\d+)\s+microseconds", text)
    write_elapsed = int(write_us_match.group(1)) / 1_000_000 if write_us_match else run["elapsed_s"]
    read_elapsed = int(read_us_match.group(1)) / 1_000_000 if read_us_match else run["elapsed_s"]

    verify_ok = False
    if run["returncode"] == 0 and out_bin.exists() and out_bin.stat().st_size == size:
        verify_ok = in_bin.read_bytes() == out_bin.read_bytes()

    return {
        "adapter_khz": adapter_khz,
        "actual_write_clock_khz": run["actual_clock_khz"],
        "actual_read_clock_khz": run["actual_clock_khz"],
        "size_bytes": size,
        "write_elapsed_s": write_elapsed,
        "read_elapsed_s": read_elapsed,
        "write_MBps": size / write_elapsed / 1_000_000 if write_elapsed > 0 else 0,
        "read_MBps": size / read_elapsed / 1_000_000 if read_elapsed > 0 else 0,
        "verify_ok": verify_ok,
        "write_returncode": run["returncode"],
        "read_returncode": run["returncode"],
        "write_stderr_tail": run["stderr_tail"],
        "read_stderr_tail": run["stderr_tail"],
        "stdout_tail": run["stdout_tail"],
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
    parser.add_argument("--openocd", default=None)
    parser.add_argument("--scripts", default=None)
    parser.add_argument("--interface-cfg", default=None)
    parser.add_argument("--profile-div", type=int, default=0,
                        help="Enable UART0 DAP profiling with this packet sample divisor; 0 leaves profiling off.")
    args = parser.parse_args()

    set_swd_spi_accel(args.spi_accel == "on", args.spi_khz, 2000)
    profile_enabled = False
    try:
        if args.profile_div:
            set_dap_profile(True, args.profile_div, 2000)
            profile_enabled = True
        openocd, scripts = resolve_openocd(args.openocd, args.scripts)
        interface_cfg = resolve_interface_cfg(scripts, args.interface_cfg)
        print(f"openocd={openocd}")
        print(f"scripts={scripts}")
        print(f"interface_cfg={interface_cfg}")
        work = Path(args.work_dir)
        work.mkdir(parents=True, exist_ok=True)
        in_bin = work / "swd_rw_pattern.bin"
        make_pattern(in_bin, args.size)

        results: list[dict[str, object]] = []
        for adapter_khz in parse_int_list(args.adapter_khz):
            out_bin = work / f"swd_rw_readback_{adapter_khz}.bin"
            print(f"adapter={adapter_khz}kHz spi={args.spi_accel}@{args.spi_khz}kHz size={args.size}")
            item = measure_one(openocd, scripts, interface_cfg, adapter_khz, args.address, in_bin, out_bin, args.timeout)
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
            "interface_cfg": interface_cfg,
            "results": results,
        }
        out = Path(args.out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(payload, indent=2), encoding="utf-8")
        print(f"results={out}")
    finally:
        if profile_enabled:
            set_dap_profile(False, 0, 2000)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
