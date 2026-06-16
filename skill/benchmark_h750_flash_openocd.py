#!/usr/bin/env python3
from __future__ import annotations

import argparse
import hashlib
import json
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


ROOT = Path(__file__).resolve().parents[1]
OPENOCD_DEFAULT = Path(r"G:\daplink_hs\openocd-hb\install\bin\openocd.exe")
VID = 0x0D28
PID = 0x0205
REQ_SET_SWD_IO_MODE = 0x0A
IO_MODES = {
    "gpio": 0,
    "spi-split": 1,
    "spi-req": 2,
    "spi-rx32": 3,
    "spi-byte": 4,
    "spi-reqack-dummy": 10,
    "spi-reqack-rx": 11,
}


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


def set_swd_io_mode(mode_name: str, clock_khz: int, timeout_ms: int = 2000) -> None:
    mode = IO_MODES[mode_name]
    if mode == IO_MODES["gpio"]:
        clock_khz = 0
    dev = find_device()
    try:
        value = (mode & 0x0F) | ((clock_khz >> 16) << 4)
        index = clock_khz & 0xFFFF
        dev.ctrl_transfer(0x40, REQ_SET_SWD_IO_MODE, value, index, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def resolve_openocd(openocd_arg: str | None, scripts_arg: str | None) -> tuple[str, str | None]:
    exe = openocd_arg
    if not exe and OPENOCD_DEFAULT.exists():
        exe = str(OPENOCD_DEFAULT)
    if not exe:
        exe = shutil.which("openocd")
    if not exe:
        raise SystemExit("openocd not found")
    path = Path(exe).resolve()
    if scripts_arg:
        scripts = Path(scripts_arg).resolve()
        if not scripts.exists():
            raise SystemExit(f"OpenOCD scripts path not found: {scripts}")
        return str(path), str(scripts)
    for parent in path.parents:
        scripts = parent / "openocd" / "scripts"
        if (scripts / "target" / "stm32h7x.cfg").exists():
            return str(path), str(scripts)
    scripts = path.parent.parent / "share" / "openocd" / "scripts"
    if (scripts / "target" / "stm32h7x.cfg").exists():
        return str(path), str(scripts)
    return str(path), None


def tcl_path(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(1024 * 1024)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def make_pattern(path: Path, size: int) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as fh:
        offset = 0
        while offset < size:
            chunk_len = min(4096, size - offset)
            chunk = bytes(
                (((offset + i) * 73 + ((offset + i) >> 8) * 19 + 0x5A) & 0xFF)
                for i in range(chunk_len)
            )
            fh.write(chunk)
            offset += chunk_len


def parse_time_s(text: str, label: str, fallback_s: float) -> float:
    match = re.search(rf"{re.escape(label)}\s+(\d+)\s+microseconds", text)
    if match:
        return int(match.group(1)) / 1_000_000
    return fallback_s


def command_parts(command: str) -> list[str]:
    return [part.strip() for part in command.split(";") if part.strip()]


def compact_run(run: dict[str, object]) -> dict[str, object]:
    return {key: value for key, value in run.items() if key != "output_text"}


def run_openocd(openocd: str, scripts: str | None, cfgs: list[str], command: str,
                timeout: float, pre_cfg_commands: list[str] | None = None,
                log_path: Path | None = None) -> dict[str, object]:
    cmd = [openocd]
    if scripts:
        cmd += ["-s", scripts]
    for part in pre_cfg_commands or []:
        cmd += ["-c", part]
    for cfg in cfgs:
        cmd += ["-f", cfg]
    for part in command_parts(command):
        cmd += ["-c", part]

    last: dict[str, object] | None = None
    for attempt in range(3):
        t0 = time.perf_counter()
        try:
            cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
            stdout = cp.stdout or ""
            stderr = cp.stderr or ""
            returncode = cp.returncode
        except subprocess.TimeoutExpired as exc:
            stdout = exc.stdout if isinstance(exc.stdout, str) else (exc.stdout or b"").decode(errors="replace")
            stderr = exc.stderr if isinstance(exc.stderr, str) else (exc.stderr or b"").decode(errors="replace")
            stderr += f"\nTIMEOUT after {timeout}s"
            returncode = -999
        elapsed = time.perf_counter() - t0
        text = stdout + "\n" + stderr
        if log_path:
            log_path.parent.mkdir(parents=True, exist_ok=True)
            suffix = "" if attempt == 0 else f".attempt{attempt + 1}"
            Path(str(log_path) + suffix).write_text(text, encoding="utf-8", errors="replace")
        speed_matches = re.findall(r"(?:clock speed|adapter speed:)\s+(\d+)\s+kHz", text)
        last = {
            "returncode": returncode,
            "elapsed_s": elapsed,
            "clock_khz": int(speed_matches[-1]) if speed_matches else None,
            "stdout_tail": "\n".join(stdout.splitlines()[-20:]),
            "stderr_tail": "\n".join(stderr.splitlines()[-60:]),
            "cmd": cmd,
            "attempt": attempt + 1,
            "log_path": str(log_path) if log_path else None,
            "output_text": text,
        }
        if returncode == 0:
            return last
        if "cannot read IDR" not in text:
            return last
        time.sleep(0.2)
    assert last is not None
    return last


def timed_operation(run: dict[str, object], label: str, size: int) -> dict[str, object]:
    text = str(run.get("output_text", ""))
    elapsed_s = parse_time_s(text, label, float(run["elapsed_s"]))
    return {
        **compact_run(run),
        "operation_elapsed_s": elapsed_s,
        "operation_MBps": size / elapsed_s / 1_000_000 if elapsed_s > 0 else 0.0,
    }


def benchmark_region(openocd: str, scripts: str | None, cfgs: list[str], pre_cfg_commands: list[str],
                     setup_cmd: str, name: str, address: int, size: int, timeout: float,
                     work_dir: Path, reset_command: str = "reset halt",
                     post_reset_cmd: str = "") -> dict[str, object]:
    pattern = work_dir / f"{name}_pattern.bin"
    backup = work_dir / f"{name}_backup.bin"
    readback = work_dir / f"{name}_readback.bin"
    make_pattern(pattern, size)
    if backup.exists():
        backup.unlink()
    if readback.exists():
        readback.unlink()

    base = setup_cmd + f" init; {reset_command}; " + post_reset_cmd
    backup_res = run_openocd(
        openocd, scripts, cfgs,
        base + f'echo "HB_BACKUP_TIME [time {{dump_image "{tcl_path(backup)}" 0x{address:08X} {size}}} 1]"; shutdown',
        timeout,
        pre_cfg_commands=pre_cfg_commands,
        log_path=work_dir / f"{name}_backup.openocd.log",
    )

    program_res = run_openocd(
        openocd, scripts, cfgs,
        base + f'echo "HB_PROGRAM_TIME [time {{flash write_image erase "{tcl_path(pattern)}" 0x{address:08X} bin}} 1]"; shutdown',
        timeout,
        pre_cfg_commands=pre_cfg_commands,
        log_path=work_dir / f"{name}_program.openocd.log",
    )

    verify_res = run_openocd(
        openocd, scripts, cfgs,
        base + f'echo "HB_VERIFY_TIME [time {{verify_image "{tcl_path(pattern)}" 0x{address:08X} bin}} 1]"; shutdown',
        timeout,
        pre_cfg_commands=pre_cfg_commands,
        log_path=work_dir / f"{name}_verify.openocd.log",
    )

    readback_res = run_openocd(
        openocd, scripts, cfgs,
        base + f'echo "HB_READBACK_TIME [time {{dump_image "{tcl_path(readback)}" 0x{address:08X} {size}}} 1]"; shutdown',
        timeout,
        pre_cfg_commands=pre_cfg_commands,
        log_path=work_dir / f"{name}_readback.openocd.log",
    )

    restore_res = None
    if backup_res["returncode"] == 0 and backup.exists():
        restore_res = run_openocd(
            openocd, scripts, cfgs,
            base + f'echo "HB_RESTORE_TIME [time {{flash write_image erase "{tcl_path(backup)}" 0x{address:08X} bin}} 1]"; shutdown',
            timeout,
            pre_cfg_commands=pre_cfg_commands,
            log_path=work_dir / f"{name}_restore.openocd.log",
        )

    readback_ok = (
        readback_res["returncode"] == 0
        and readback.exists()
        and readback.stat().st_size == size
        and sha256(readback) == sha256(pattern)
    )

    return {
        "name": name,
        "address": address,
        "size_bytes": size,
        "pattern_sha256": sha256(pattern),
        "backup_sha256": sha256(backup) if backup.exists() else None,
        "readback_sha256": sha256(readback) if readback.exists() else None,
        "backup": timed_operation(backup_res, "HB_BACKUP_TIME", size),
        "program": timed_operation(program_res, "HB_PROGRAM_TIME", size),
        "verify": timed_operation(verify_res, "HB_VERIFY_TIME", size),
        "readback": timed_operation(readback_res, "HB_READBACK_TIME", size),
        "restore": timed_operation(restore_res, "HB_RESTORE_TIME", size) if restore_res else None,
        "program_MBps": timed_operation(program_res, "HB_PROGRAM_TIME", size)["operation_MBps"],
        "verify_MBps": timed_operation(verify_res, "HB_VERIFY_TIME", size)["operation_MBps"],
        "readback_MBps": timed_operation(readback_res, "HB_READBACK_TIME", size)["operation_MBps"],
        "verify_ok": verify_res["returncode"] == 0,
        "readback_ok": readback_ok,
        "restored": bool(restore_res and restore_res["returncode"] == 0),
    }


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Benchmark H750 internal flash and external QSPI through OpenOCD RAM work-area loaders."
    )
    parser.add_argument("--internal-size", type=lambda x: int(x, 0), default=0x20000)
    parser.add_argument("--external-size", type=lambda x: int(x, 0), default=0x100000)
    parser.add_argument("--internal-address", type=lambda x: int(x, 0), default=0x08000000)
    parser.add_argument("--external-address", type=lambda x: int(x, 0), default=0x90000000)
    parser.add_argument("--workarea-size", type=lambda x: int(x, 0), default=0x40000)
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--adapter-khz", type=int, default=24000)
    parser.add_argument("--openocd", default=None)
    parser.add_argument("--scripts", default=None)
    parser.add_argument("--skip-internal", action="store_true")
    parser.add_argument("--skip-external", action="store_true")
    parser.add_argument("--swd-io-mode", choices=("unchanged", *IO_MODES.keys()), default="gpio")
    parser.add_argument("--swd-spi-khz", type=int, default=80000)
    parser.add_argument("--work-dir", default=r"skill\h750_flash_benchmark")
    parser.add_argument("--out", default=r"skill\h750_flash_benchmark_results.json")
    args = parser.parse_args()

    if args.swd_io_mode != "unchanged":
        set_swd_io_mode(args.swd_io_mode, args.swd_spi_khz)

    openocd, scripts = resolve_openocd(args.openocd, args.scripts)
    work_dir = ROOT / args.work_dir
    work_dir.mkdir(parents=True, exist_ok=True)
    workarea_hex = f"0x{args.workarea_size:X}"

    internal_cfgs = ["interface/cmsis-dap.cfg", "target/stm32h7x.cfg"]
    external_cfgs = [str((ROOT / "skill" / "h750_qspi_openocd.cfg").resolve())]
    pre_cfg_commands = [f"set WORKAREASIZE {workarea_hex}"]

    results = {
        "timestamp": datetime.now().isoformat(timespec="seconds"),
        "openocd": openocd,
        "openocd_scripts": scripts,
        "adapter_khz": args.adapter_khz,
        "swd_io_mode": args.swd_io_mode,
        "swd_spi_khz": args.swd_spi_khz if args.swd_io_mode != "gpio" else 0,
        "workarea_size": args.workarea_size,
        "ram_loader_path": {
            "internal_flash": "OpenOCD stm32h7x flash driver uses target working area for write_algorithm/source buffer.",
            "external_qspi": "OpenOCD stmqspi flash driver uses target working area and async read/write loader.",
        },
    }
    if not args.skip_internal:
        results["internal"] = benchmark_region(
            openocd,
            scripts,
            internal_cfgs,
            pre_cfg_commands,
            f"cmsis-dap backend usb_bulk; cmsis-dap vid_pid 0x{VID:04x} 0x{PID:04x}; "
            f"transport select swd; adapter speed {args.adapter_khz}; adapter speed;",
            "internal_flash",
            args.internal_address,
            args.internal_size,
            args.timeout,
            work_dir,
        )
    if not args.skip_external:
        results["external"] = benchmark_region(
            openocd,
            scripts,
            external_cfgs,
            pre_cfg_commands,
            "",
            "external_qspi",
            args.external_address,
            args.external_size,
            args.timeout,
            work_dir,
            reset_command="reset init",
            post_reset_cmd=f"adapter speed {args.adapter_khz}; adapter speed; flash probe 0;",
        )

    out = ROOT / args.out
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
