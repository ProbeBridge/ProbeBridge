#!/usr/bin/env python3
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OPENOCD = Path(r"G:\daplink_hs\openocd-hb\src\openocd.exe")
DEFAULT_SCRIPTS = Path(r"G:\daplink_hs\openocd-hb\tcl")
DEFAULT_INTERFACE = r"G:\daplink_hs\openocd-hb\tcl\interface\hbprobe.cfg"
DEFAULT_TARGET = r"G:\daplink_hs\openocd-hb\tcl\target\stm32l4x.cfg"
DEFAULT_TEST_ADDR = 0x20000000
DEFAULT_TEST_LEN = 0x8000


def parse_int(value: str) -> int:
    return int(value, 0)


def tcl_path(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def mbps(size: int, seconds: float | None) -> float | None:
    if seconds is None or seconds <= 0:
        return None
    return size / seconds / 1_000_000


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
            chunk_len = min(64 * 1024, size - offset)
            data = bytearray(chunk_len)
            for i in range(chunk_len):
                x = offset + i
                data[i] = (x * 73 + (x >> 8) * 19 + (x >> 16) * 7 + 0x5A) & 0xFF
            fh.write(data)
            offset += chunk_len


def compare_files(expected: Path, actual: Path) -> tuple[bool, int | None]:
    with expected.open("rb") as left, actual.open("rb") as right:
        offset = 0
        while True:
            lbuf = left.read(1024 * 1024)
            rbuf = right.read(1024 * 1024)
            if lbuf != rbuf:
                limit = min(len(lbuf), len(rbuf))
                for i in range(limit):
                    if lbuf[i] != rbuf[i]:
                        return False, offset + i
                return False, offset + limit
            if not lbuf:
                return True, None
            offset += len(lbuf)


def resolve_path(arg: str | None, default: Path, which_name: str | None = None) -> str:
    if arg:
        return str(Path(arg).resolve())
    if default.exists():
        return str(default)
    if which_name:
        found = shutil.which(which_name)
        if found:
            return found
    raise SystemExit(f"path not found: {default}")


def openocd_cmd(openocd: str, scripts: str, interface: str, target: str,
                swd_khz: int, commands: list[str]) -> list[str]:
    cmd = [
        openocd,
        "-d2",
        "-s", scripts,
        "-f", interface,
        "-f", target,
        "-c", "reset_config srst_only srst_nogate",
        "-c", f"adapter speed {swd_khz}",
    ]
    for command in commands:
        cmd += ["-c", command]
    return cmd


def l452_clock_init_tcl() -> str:
    return r"""
proc hb_mrw {addr} {
    mem2array v 32 $addr 1
    return $v(0)
}
proc hb_wait_mask {addr mask expect timeout_ms} {
    set deadline [expr {[clock milliseconds] + $timeout_ms}]
    while {[clock milliseconds] < $deadline} {
        set value [hb_mrw $addr]
        if {($value & $mask) == $expect} {
            return $value
        }
        sleep 1
    }
    set value [hb_mrw $addr]
    error [format "timeout waiting 0x%08x mask=0x%08x expect=0x%08x got=0x%08x" $addr $mask $expect $value]
}
set FLASH_ACR 0x40022000
set RCC_CR 0x40021000
set RCC_CFGR 0x40021008
set RCC_PLLCFGR 0x4002100c
mww $FLASH_ACR 0x00000704
hb_wait_mask $FLASH_ACR 0x00000007 0x00000004 100
set cr [hb_mrw $RCC_CR]
mww $RCC_CR [expr {$cr | 0x00000100}]
set cr [hb_wait_mask $RCC_CR 0x00000400 0x00000400 100]
if {($cr & 0x01000000) != 0} {
    set cfgr [hb_mrw $RCC_CFGR]
    mww $RCC_CFGR [expr {($cfgr & ~0x3) | 0x1}]
    hb_wait_mask $RCC_CFGR 0x0000000c 0x00000004 100
    mww $RCC_CR [expr {$cr & ~0x01000000}]
    hb_wait_mask $RCC_CR 0x02000000 0x00000000 100
}
mww $RCC_PLLCFGR 0x01000a02
set cr [hb_mrw $RCC_CR]
mww $RCC_CR [expr {$cr | 0x01000000}]
hb_wait_mask $RCC_CR 0x02000000 0x02000000 100
set cfgr [hb_mrw $RCC_CFGR]
mww $RCC_CFGR [expr {($cfgr & ~0x3) | 0x3}]
hb_wait_mask $RCC_CFGR 0x0000000c 0x0000000c 100
echo [format "HB_L452_CLOCK rcc_cr=0x%08x rcc_cfgr=0x%08x pllcfgr=0x%08x flash_acr=0x%08x" [hb_mrw $RCC_CR] [hb_mrw $RCC_CFGR] [hb_mrw $RCC_PLLCFGR] [hb_mrw $FLASH_ACR]]
"""


def run_openocd(cmd: list[str], timeout_s: float, log_path: Path) -> dict[str, object]:
    t0 = time.perf_counter()
    try:
        cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s)
        stdout = cp.stdout or ""
        stderr = cp.stderr or ""
        returncode = cp.returncode
    except subprocess.TimeoutExpired as exc:
        stdout = exc.stdout if isinstance(exc.stdout, str) else (exc.stdout or b"").decode(errors="replace")
        stderr = exc.stderr if isinstance(exc.stderr, str) else (exc.stderr or b"").decode(errors="replace")
        stderr += f"\nTIMEOUT after {timeout_s:.1f}s"
        returncode = -999
    elapsed_s = time.perf_counter() - t0

    text = stdout + "\n" + stderr
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log_path.write_text(text, encoding="utf-8", errors="replace")

    speed_matches = re.findall(r"(?:clock speed|adapter speed:)\s+(\d+)\s+kHz", text)
    dpidr_matches = re.findall(r"SWD DPIDR\s+0x([0-9a-fA-F]+)", text)
    return {
        "returncode": returncode,
        "elapsed_s": elapsed_s,
        "actual_openocd_khz": int(speed_matches[-1]) if speed_matches else None,
        "dpidr": f"0x{dpidr_matches[-1].lower()}" if dpidr_matches else None,
        "log_path": str(log_path),
        "cmd": cmd,
        "output": text,
        "stderr_tail": "\n".join(stderr.splitlines()[-80:]),
    }


def parse_time_us(output: str, tag: str) -> float | None:
    match = re.search(rf"{re.escape(tag)}\s+(\d+)\s+microseconds", output)
    if not match:
        return None
    return int(match.group(1)) / 1_000_000


def main() -> int:
    parser = argparse.ArgumentParser(description="OpenOCD SRAM write/read benchmark for STM32L452 through HBProbe.")
    parser.add_argument("swd_khz", type=int, help="SWD adapter speed in kHz.")
    parser.add_argument("--address", type=parse_int, default=DEFAULT_TEST_ADDR)
    parser.add_argument("--length", type=parse_int, default=DEFAULT_TEST_LEN)
    parser.add_argument("--openocd")
    parser.add_argument("--scripts")
    parser.add_argument("--interface", default=str(DEFAULT_INTERFACE))
    parser.add_argument("--target", default=str(DEFAULT_TARGET))
    parser.add_argument("--work-dir", type=Path)
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--clock-init", action="store_true", help="Initialize L452 HSI16+PLL to 80 MHz before benchmark.")
    parser.add_argument("--no-reset", action="store_true", help="Use halt instead of reset halt.")
    args = parser.parse_args()

    if args.swd_khz <= 0:
        raise SystemExit("swd_khz must be > 0")
    if args.length <= 0:
        raise SystemExit("length must be > 0")

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    work_dir = args.work_dir or (ROOT / "skill" / f"l452_ram_rw_{args.swd_khz}k_{timestamp}")
    work_dir.mkdir(parents=True, exist_ok=True)
    pattern = work_dir / "ram_pattern.bin"
    readback = work_dir / "ram_readback.bin"
    result_json = work_dir / "result.json"
    log_path = work_dir / "openocd_ram_rw.log"

    make_pattern(pattern, args.length)
    if readback.exists():
        readback.unlink()

    openocd = resolve_path(args.openocd, DEFAULT_OPENOCD, "openocd")
    scripts = resolve_path(args.scripts, DEFAULT_SCRIPTS)
    reset_cmd = "halt" if args.no_reset else "reset halt"
    commands = ["init", reset_cmd]
    if args.clock_init:
        commands.append(l452_clock_init_tcl())
    commands += [
        f'echo "HB_RAM_WRITE_TIME [time {{load_image "{tcl_path(pattern)}" 0x{args.address:08X} bin}} 1]"',
        f'echo "HB_RAM_READ_TIME [time {{dump_image "{tcl_path(readback)}" 0x{args.address:08X} {args.length}}} 1]"',
        "shutdown",
    ]

    cmd = openocd_cmd(openocd, scripts, args.interface, args.target, args.swd_khz, commands)
    run = run_openocd(cmd, args.timeout, log_path)
    write_s = parse_time_us(str(run["output"]), "HB_RAM_WRITE_TIME")
    read_s = parse_time_us(str(run["output"]), "HB_RAM_READ_TIME")

    readback_exists = readback.exists() and readback.stat().st_size == args.length
    verify_ok = False
    first_mismatch = None
    if readback_exists:
        verify_ok, first_mismatch = compare_files(pattern, readback)

    result = {
        "timestamp": timestamp,
        "target": "stm32l452",
        "swd_khz_requested": args.swd_khz,
        "openocd_actual_khz": run["actual_openocd_khz"],
        "dpidr": run["dpidr"],
        "address": f"0x{args.address:08X}",
        "length": args.length,
        "length_hex": f"0x{args.length:X}",
        "clock_init": args.clock_init,
        "pattern": str(pattern),
        "readback": str(readback),
        "pattern_sha256": sha256(pattern),
        "readback_sha256": sha256(readback) if readback_exists else None,
        "write_s": write_s,
        "read_s": read_s,
        "write_MBps": mbps(args.length, write_s),
        "read_MBps": mbps(args.length, read_s),
        "verify_ok": verify_ok,
        "first_mismatch": first_mismatch,
        "returncode": run["returncode"],
        "log_path": str(log_path),
        "cmd": run["cmd"],
        "stderr_tail": run["stderr_tail"],
    }
    result_json.write_text(json.dumps(result, indent=2), encoding="utf-8")

    print(f"swd_khz={args.swd_khz}")
    print(f"address=0x{args.address:08X} length=0x{args.length:X} ({args.length} bytes)")
    print(f"work_dir={work_dir}")
    print(f"openocd_returncode={run['returncode']} actual_khz={run['actual_openocd_khz']} dpidr={run['dpidr']}")
    print(f"clock_init={args.clock_init}")
    print(f"write_s={write_s:.6f} write_MBps={mbps(args.length, write_s):.3f}" if write_s is not None else "write_s=unparsed")
    print(f"read_s={read_s:.6f} read_MBps={mbps(args.length, read_s):.3f}" if read_s is not None else "read_s=unparsed")
    print(f"verify_ok={verify_ok}")
    if first_mismatch is not None:
        print(f"first_mismatch=0x{first_mismatch:X}")
    print(f"result_json={result_json}")
    print(f"log={log_path}")

    if run["returncode"] != 0:
        return int(run["returncode"]) if isinstance(run["returncode"], int) else 1
    return 0 if verify_ok else 2


if __name__ == "__main__":
    raise SystemExit(main())
