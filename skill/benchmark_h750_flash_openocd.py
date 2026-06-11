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


ROOT = Path(__file__).resolve().parents[1]
OPENOCD_DEFAULT = Path(
    r"G:\daplink_hs\openocd-hb\install\bin\openocd.exe"
)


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
            chunk = bytes((((offset + i) * 73 + ((offset + i) >> 8) * 19 + 0x5A) & 0xFF)
                          for i in range(chunk_len))
            fh.write(chunk)
            offset += chunk_len


def run_openocd(openocd: str, scripts: str | None, cfgs: list[str], command: str,
                timeout: float) -> dict[str, object]:
    cmd = [openocd]
    if scripts:
        cmd += ["-s", scripts]
    for cfg in cfgs:
        cmd += ["-f", cfg]
    for part in command.split(";"):
        part = part.strip()
        if part:
            cmd += ["-c", part]

    last: dict[str, object] | None = None
    for attempt in range(3):
        t0 = time.perf_counter()
        cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        elapsed = time.perf_counter() - t0
        text = (cp.stdout or "") + "\n" + (cp.stderr or "")
        speed_matches = re.findall(r"(?:clock speed|adapter speed:)\s+(\d+)\s+kHz", text)
        last = {
            "returncode": cp.returncode,
            "elapsed_s": elapsed,
            "clock_khz": int(speed_matches[-1]) if speed_matches else None,
            "stdout_tail": "\n".join((cp.stdout or "").splitlines()[-20:]),
            "stderr_tail": "\n".join((cp.stderr or "").splitlines()[-60:]),
            "cmd": cmd,
            "attempt": attempt + 1,
        }
        if cp.returncode == 0:
            return last
        if "cannot read IDR" not in text:
            return last
        time.sleep(0.2)
    assert last is not None
    return last


def benchmark_region(openocd: str, scripts: str | None, cfgs: list[str], setup_cmd: str,
                     name: str, address: int, size: int, timeout: float,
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
        base + f'dump_image "{tcl_path(backup)}" 0x{address:08X} {size}; shutdown',
        timeout,
    )

    program_res = run_openocd(
        openocd, scripts, cfgs,
        base + f'flash write_image erase "{tcl_path(pattern)}" 0x{address:08X} bin; shutdown',
        timeout,
    )

    verify_res = run_openocd(
        openocd, scripts, cfgs,
        base + f'verify_image "{tcl_path(pattern)}" 0x{address:08X} bin; shutdown',
        timeout,
    )

    readback_res = run_openocd(
        openocd, scripts, cfgs,
        base + f'dump_image "{tcl_path(readback)}" 0x{address:08X} {size}; shutdown',
        timeout,
    )

    restore_res = None
    if backup_res["returncode"] == 0 and backup.exists():
        restore_res = run_openocd(
            openocd, scripts, cfgs,
            base + f'flash write_image erase "{tcl_path(backup)}" 0x{address:08X} bin; shutdown',
            timeout,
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
        "backup": backup_res,
        "program": program_res,
        "verify": verify_res,
        "readback": readback_res,
        "restore": restore_res,
        "program_MBps": size / program_res["elapsed_s"] / 1_000_000 if program_res["elapsed_s"] else 0.0,
        "readback_MBps": size / readback_res["elapsed_s"] / 1_000_000 if readback_res["elapsed_s"] else 0.0,
        "verify_ok": verify_res["returncode"] == 0,
        "readback_ok": readback_ok,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Benchmark H750 internal flash and external QSPI through OpenOCD.")
    parser.add_argument("--internal-size", type=lambda x: int(x, 0), default=0x20000)
    parser.add_argument("--external-size", type=lambda x: int(x, 0), default=0x100000)
    parser.add_argument("--internal-address", type=lambda x: int(x, 0), default=0x08000000)
    parser.add_argument("--external-address", type=lambda x: int(x, 0), default=0x90000000)
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--adapter-khz", type=int, default=24000)
    parser.add_argument("--openocd", default=None)
    parser.add_argument("--scripts", default=None)
    parser.add_argument("--skip-internal", action="store_true")
    parser.add_argument("--skip-external", action="store_true")
    parser.add_argument("--work-dir", default=r"skill\h750_flash_benchmark")
    parser.add_argument("--out", default=r"skill\h750_flash_benchmark_results.json")
    args = parser.parse_args()

    openocd, scripts = resolve_openocd(args.openocd, args.scripts)
    work_dir = ROOT / args.work_dir
    work_dir.mkdir(parents=True, exist_ok=True)

    internal_cfgs = ["interface/cmsis-dap.cfg", "target/stm32h7x.cfg"]
    external_cfgs = [str((ROOT / "skill" / "h750_qspi_openocd.cfg").resolve())]

    results = {
        "timestamp": datetime.now().isoformat(timespec="seconds"),
        "openocd": openocd,
        "openocd_scripts": scripts,
        "adapter_khz": args.adapter_khz,
    }
    if not args.skip_internal:
        results["internal"] = benchmark_region(
            openocd,
            scripts,
            internal_cfgs,
            f"cmsis-dap backend usb_bulk; cmsis-dap vid_pid 0x0d28 0x0205; transport select swd; adapter speed {args.adapter_khz};",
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
            "",
            "external_qspi",
            args.external_address,
            args.external_size,
            args.timeout,
            work_dir,
            reset_command="reset init",
            post_reset_cmd=f"adapter speed {args.adapter_khz}; adapter speed;",
        )

    out = ROOT / args.out
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
