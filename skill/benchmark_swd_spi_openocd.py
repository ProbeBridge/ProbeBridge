#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import re
import shutil
import struct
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
REQ_GET_SWD_SPI_STATUS = 0x09
REQ_SET_SWD_IO_MODE = 0x0A
REQ_GET_DAP_QUEUE_STATUS = 0x0D
REQ_GET_DAP_PROFILE_STATUS = 0x1A

DEFAULT_OPENOCD = Path(r"G:\daplink_hs\openocd-hb\install\bin\openocd.exe")
DEFAULT_SCRIPTS = Path(r"G:\daplink_hs\openocd-hb\install\share\openocd\scripts")

IO_MODES = {
    "gpio": 0,
    "spi-split": 1,
    "spi-req": 2,
    "spi-rx32": 3,
    "spi-byte": 4,
    "dedicated": 5,
    "spi-data32": 6,
    "dedic-spi-data32": 7,
    "dedic-spi-data33": 8,
    "dedic-spi-data34": 9,
}

SPI_STATUS_FIELDS = [
    "magic",
    "enabled",
    "requested_hz",
    "actual_khz",
    "init_err",
    "last_err",
    "sequence_calls",
    "sequence_ok",
    "sequence_fail",
    "sequence_skip",
    "request_calls",
    "write_data_calls",
    "swj_sequence_calls",
    "swclk_out_sel",
    "swdio_out_sel",
    "read_bits_calls",
    "read_bits_ok",
    "read_bits_fail",
    "read_3_calls",
    "read_33_calls",
    "last_read_count",
    "last_read_raw_lo",
    "last_read_raw_hi",
    "last_read_value_lo",
    "last_read_value_hi",
    "read_actual_khz",
    "io_mode",
    "read_32_calls",
    "write_32_calls",
    "byte_data_fail",
    "last_read_transform",
]

QUEUE_STATUS_FIELDS = [
    "magic",
    "packet_count",
    "packet_size",
    "free_count",
    "send_count",
    "inflight_count",
    "used_count",
    "recv_idx",
    "send_idx",
    "execute_count",
    "execute_fail_count",
    "pop_count",
    "release_count",
    "max_send_count",
    "max_inflight_count",
    "max_used_count",
    "min_free_count",
]

PROFILE_STATUS_FIELDS = [
    "magic",
    "version",
    "enabled",
    "sample_div",
    "packet_count",
    "sampled_packet_count",
    "packet_inter_count",
    "packet_inter_min_cycles",
    "packet_inter_avg_cycles",
    "packet_inter_max_cycles",
    "packet_exec_count",
    "packet_exec_min_cycles",
    "packet_exec_avg_cycles",
    "packet_exec_max_cycles",
    "dap_cmd_count",
    "dap_cmd_min_cycles",
    "dap_cmd_avg_cycles",
    "dap_cmd_max_cycles",
    "swd_xfer_count",
    "swd_xfer_min_cycles",
    "swd_xfer_avg_cycles",
    "swd_xfer_max_cycles",
    "swd_gap_count",
    "swd_gap_min_cycles",
    "swd_gap_avg_cycles",
    "swd_gap_max_cycles",
    "drop_count",
    "text_enabled",
    "execute_commands_count",
    "execute_commands_min_subcmd",
    "execute_commands_avg_subcmd",
    "execute_commands_max_subcmd",
    "dap_transfer_count",
    "dap_transfer_min_req",
    "dap_transfer_avg_req",
    "dap_transfer_max_req",
    "dap_transfer_block_count",
    "dap_transfer_block_min_req",
    "dap_transfer_block_avg_req",
    "dap_transfer_block_max_req",
]

CUMULATIVE_SPI_FIELDS = [
    "sequence_calls",
    "sequence_ok",
    "sequence_fail",
    "sequence_skip",
    "request_calls",
    "write_data_calls",
    "swj_sequence_calls",
    "read_bits_calls",
    "read_bits_ok",
    "read_bits_fail",
    "read_3_calls",
    "read_33_calls",
    "read_32_calls",
    "write_32_calls",
    "byte_data_fail",
]

CUMULATIVE_QUEUE_FIELDS = [
    "execute_count",
    "execute_fail_count",
    "pop_count",
    "release_count",
]

CUMULATIVE_PROFILE_FIELDS = [
    "packet_count",
    "sampled_packet_count",
    "packet_inter_count",
    "packet_exec_count",
    "dap_cmd_count",
    "swd_xfer_count",
    "swd_gap_count",
    "drop_count",
]


def u32_to_i32(value: int) -> int:
    return value - 0x100000000 if value & 0x80000000 else value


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


def vendor_out(request: int, value: int, index: int, timeout_ms: int) -> None:
    dev = find_device()
    try:
        dev.ctrl_transfer(0x40, request, value, index, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def vendor_in_u32(request: int, fields: list[str], timeout_ms: int) -> dict[str, int]:
    dev = find_device()
    try:
        data = dev.ctrl_transfer(0xC0, request, 0, 0, len(fields) * 4, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)
    raw = bytes(data)
    values = struct.unpack("<" + "I" * len(fields), raw[: len(fields) * 4])
    result = dict(zip(fields, values))
    for signed_field in ("init_err", "last_err"):
        if signed_field in result:
            result[signed_field] = u32_to_i32(result[signed_field])
    return result


def set_swd_spi_accel(enabled: bool, clock_khz: int, timeout_ms: int) -> None:
    value = 0
    index = 0
    if enabled:
        if clock_khz < 0:
            raise SystemExit("clock_khz must be >= 0")
        value = 1 | ((clock_khz >> 16) << 1)
        index = clock_khz & 0xFFFF
    vendor_out(REQ_SET_SWD_SPI_ACCEL, value, index, timeout_ms)


def set_swd_io_mode(mode_name: str, clock_khz: int, timeout_ms: int) -> None:
    mode = IO_MODES[mode_name]
    if mode == IO_MODES["gpio"]:
        clock_khz = 0
    value = (mode & 0x0F) | ((clock_khz >> 16) << 4)
    index = clock_khz & 0xFFFF
    vendor_out(REQ_SET_SWD_IO_MODE, value, index, timeout_ms)


def set_dap_profile(enabled: bool, sample_div: int, timeout_ms: int) -> None:
    vendor_out(REQ_SET_DAP_PROFILE, 1 if enabled else 0, sample_div, timeout_ms)


def get_swd_spi_status(timeout_ms: int = 2000) -> dict[str, int]:
    return vendor_in_u32(REQ_GET_SWD_SPI_STATUS, SPI_STATUS_FIELDS, timeout_ms)


def get_dap_queue_status(timeout_ms: int = 2000) -> dict[str, int]:
    return vendor_in_u32(REQ_GET_DAP_QUEUE_STATUS, QUEUE_STATUS_FIELDS, timeout_ms)


def get_dap_profile_status(timeout_ms: int = 2000) -> dict[str, int]:
    return vendor_in_u32(REQ_GET_DAP_PROFILE_STATUS, PROFILE_STATUS_FIELDS, timeout_ms)


def delta_status(after: dict[str, int] | None, before: dict[str, int] | None,
                 fields: list[str]) -> dict[str, int] | None:
    if before is None or after is None:
        return None
    return {field: int(after.get(field, 0)) - int(before.get(field, 0)) for field in fields}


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
                adapter_khz: int, command: str, timeout: float,
                log_path: Path | None = None) -> dict[str, object]:
    cmd = [openocd]
    if scripts:
        cmd += ["-s", scripts]
    setup_cmd = ""
    if interface_cfg.endswith("cmsis-dap.cfg"):
        setup_cmd = (
            f"cmsis-dap backend usb_bulk; cmsis-dap vid_pid 0x{VID:04x} 0x{PID:04x}; "
            "transport select swd"
        )
    cmd += ["-f", interface_cfg]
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
        elapsed = time.perf_counter() - t0
        stdout = cp.stdout or ""
        stderr = cp.stderr or ""
        returncode = cp.returncode
    except subprocess.TimeoutExpired as exc:
        elapsed = time.perf_counter() - t0
        stdout = exc.stdout if isinstance(exc.stdout, str) else (exc.stdout or b"").decode(errors="replace")
        stderr = exc.stderr if isinstance(exc.stderr, str) else (exc.stderr or b"").decode(errors="replace")
        stderr += f"\nTIMEOUT after {timeout}s"
        returncode = -999

    text = stdout + "\n" + stderr
    if log_path:
        log_path.parent.mkdir(parents=True, exist_ok=True)
        log_path.write_text(text, encoding="utf-8", errors="replace")
    clock_match = re.search(r"clock speed\s+(\d+)\s+kHz", text)
    return {
        "returncode": returncode,
        "elapsed_s": elapsed,
        "actual_clock_khz": int(clock_match.group(1)) if clock_match else None,
        "stdout_tail": "\n".join(stdout.splitlines()[-30:]),
        "stderr_tail": "\n".join(stderr.splitlines()[-60:]),
        "output_text": text,
        "cmd": cmd,
        "log_path": str(log_path) if log_path else None,
    }


def measure_one(openocd: str, scripts: str | None, interface_cfg: str, adapter_khz: int, address: int,
                in_bin: Path, out_bin: Path, timeout: float, log_path: Path) -> dict[str, object]:
    size = in_bin.stat().st_size
    if out_bin.exists():
        out_bin.unlink()

    command = (
        "init; reset halt; "
        f'echo "HB_WRITE_TIME [time {{load_image "{tcl_path(in_bin)}" 0x{address:08X} bin}} 1]"; '
        f'echo "HB_READ_TIME [time {{dump_image "{tcl_path(out_bin)}" 0x{address:08X} {size}}} 1]"; '
        "shutdown"
    )
    run = run_openocd(openocd, scripts, interface_cfg, adapter_khz, command, timeout, log_path)
    text = str(run.get("output_text", ""))
    write_us_match = re.search(r"HB_WRITE_TIME\s+(\d+)\s+microseconds", text)
    read_us_match = re.search(r"HB_READ_TIME\s+(\d+)\s+microseconds", text)
    write_elapsed = int(write_us_match.group(1)) / 1_000_000 if write_us_match else float(run["elapsed_s"])
    read_elapsed = int(read_us_match.group(1)) / 1_000_000 if read_us_match else float(run["elapsed_s"])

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
        "openocd_log": run["log_path"],
    }


def parse_int_list(text: str) -> list[int]:
    values = [int(part.strip(), 0) for part in str(text).split(",") if part.strip()]
    if not values:
        raise SystemExit("empty integer list")
    return values


def parse_mode_list(args: argparse.Namespace) -> list[str]:
    if args.io_modes:
        modes = [part.strip() for part in args.io_modes.split(",") if part.strip()]
    elif args.io_mode:
        modes = [args.io_mode]
    elif args.spi_accel == "off":
        modes = ["gpio"]
    else:
        modes = ["spi-split"]
    unknown = [mode for mode in modes if mode not in IO_MODES]
    if unknown:
        raise SystemExit(f"unknown io mode(s): {', '.join(unknown)}")
    return modes


def mode_work_name(mode_name: str, spi_khz: int, adapter_khz: int) -> str:
    return f"{mode_name.replace('-', '_')}_spi{spi_khz}k_adapter{adapter_khz}k"


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Benchmark HB Probe SWD SRAM read/write across GPIO and SPI-assisted IO modes."
    )
    parser.add_argument("--adapter-khz", default="100,500,1000,1800,2500,4000,6000,8000")
    parser.add_argument("--spi-khz", default="1000",
                        help="Comma-separated SPI clock list in kHz for non-GPIO modes.")
    parser.add_argument("--spi-accel", choices=("on", "off"), default="on",
                        help="Backward-compatible shorthand: on=spi-split, off=gpio when --io-mode(s) is absent.")
    parser.add_argument("--io-mode", choices=tuple(IO_MODES), default=None)
    parser.add_argument("--io-modes", default=None,
                        help="Comma-separated modes: gpio,dedicated,spi-split,spi-req,spi-rx32,spi-byte.")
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

    modes = parse_mode_list(args)
    spi_khz_values = parse_int_list(args.spi_khz)
    adapter_khz_values = parse_int_list(args.adapter_khz)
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
        for mode_name in modes:
            clocks = [0] if mode_name in ("gpio", "dedicated") else spi_khz_values
            for spi_khz in clocks:
                set_swd_io_mode(mode_name, spi_khz, 2000)
                for adapter_khz in adapter_khz_values:
                    label = mode_work_name(mode_name, spi_khz, adapter_khz)
                    out_bin = work / f"{label}_readback.bin"
                    log_path = work / f"{label}.openocd.log"
                    print(
                        f"mode={mode_name} spi={spi_khz}kHz adapter={adapter_khz}kHz size={args.size}"
                    )

                    spi_before = get_swd_spi_status()
                    queue_before = get_dap_queue_status()
                    profile_before = get_dap_profile_status() if profile_enabled else None
                    item = measure_one(
                        openocd,
                        scripts,
                        interface_cfg,
                        adapter_khz,
                        args.address,
                        in_bin,
                        out_bin,
                        args.timeout,
                        log_path,
                    )
                    spi_after = get_swd_spi_status()
                    queue_after = get_dap_queue_status()
                    profile_after = get_dap_profile_status() if profile_enabled else None

                    item.update({
                        "io_mode": mode_name,
                        "spi_khz_requested": spi_khz,
                        "spi_status_before": spi_before,
                        "spi_status_after": spi_after,
                        "spi_status_delta": delta_status(spi_after, spi_before, CUMULATIVE_SPI_FIELDS),
                        "queue_status_before": queue_before,
                        "queue_status_after": queue_after,
                        "queue_status_delta": delta_status(queue_after, queue_before, CUMULATIVE_QUEUE_FIELDS),
                        "queue_max_used": queue_after.get("max_used_count"),
                        "profile_status_before": profile_before,
                        "profile_status_after": profile_after,
                        "profile_status_delta": delta_status(profile_after, profile_before, CUMULATIVE_PROFILE_FIELDS),
                    })
                    results.append(item)
                    print(json.dumps({
                        "mode": mode_name,
                        "spi_req_khz": spi_khz,
                        "spi_actual_khz": spi_after.get("actual_khz"),
                        "spi_read_actual_khz": spi_after.get("read_actual_khz"),
                        "adapter_khz": adapter_khz,
                        "actual_openocd_khz": item["actual_write_clock_khz"],
                        "write_MBps": round(float(item["write_MBps"]), 4),
                        "read_MBps": round(float(item["read_MBps"]), 4),
                        "verify_ok": item["verify_ok"],
                        "rc": item["write_returncode"],
                        "queue_delta": item["queue_status_delta"],
                        "queue_max_used": queue_after.get("max_used_count"),
                        "profile": profile_after,
                    }, ensure_ascii=False))

        payload = {
            "timestamp": datetime.now().isoformat(timespec="seconds"),
            "io_modes": modes,
            "spi_khz_values": spi_khz_values,
            "adapter_khz_values": adapter_khz_values,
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
