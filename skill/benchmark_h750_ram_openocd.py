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
DEFAULT_OPENOCD = Path(r"G:\daplink_hs\openocd-hb\install\bin\openocd.exe")
DEFAULT_SCRIPTS = Path(r"G:\daplink_hs\openocd-hb\install\share\openocd\scripts")
DEFAULT_INTERFACE = "interface/daplink-bulk.cfg"
DEFAULT_TARGET = "target/stm32h7x.cfg"
DEFAULT_LOADER_ADDR = 0x20000000
DEFAULT_TEST_ADDR = 0x24000000
DEFAULT_TEST_LEN = 0x80000

RCC_BASE = 0x58024400
FLASH_BASE = 0x52002000
PWR_BASE = 0x58024800
SYSCFG_BASE = 0x58000400

H750_CLOCK_REGS = {
    "RCC_CR": RCC_BASE + 0x00,
    "RCC_CFGR": RCC_BASE + 0x10,
    "RCC_D1CFGR": RCC_BASE + 0x18,
    "RCC_D2CFGR": RCC_BASE + 0x1C,
    "RCC_D3CFGR": RCC_BASE + 0x20,
    "RCC_PLLCKSELR": RCC_BASE + 0x28,
    "RCC_PLLCFGR": RCC_BASE + 0x2C,
    "RCC_PLL1DIVR": RCC_BASE + 0x30,
    "RCC_PLL1FRACR": RCC_BASE + 0x34,
    "RCC_APB4ENR": RCC_BASE + 0xF4,
    "FLASH_ACR": FLASH_BASE + 0x00,
    "PWR_CR3": PWR_BASE + 0x0C,
    "PWR_D3CR": PWR_BASE + 0x18,
    "SYSCFG_PWRCR": SYSCFG_BASE + 0x2C,
}


def parse_int(value: str) -> int:
    return int(value, 0)


def tcl_path(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def mbps(size: int, seconds: float) -> float:
    if seconds <= 0:
        return 0.0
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


def resolve_openocd(openocd_arg: str | None, scripts_arg: str | None) -> tuple[str, str | None]:
    if openocd_arg:
        exe = Path(openocd_arg).resolve()
        if not exe.exists():
            raise SystemExit(f"openocd not found: {exe}")
    elif DEFAULT_OPENOCD.exists():
        exe = DEFAULT_OPENOCD
    else:
        found = shutil.which("openocd")
        if not found:
            raise SystemExit("openocd not found; pass --openocd")
        exe = Path(found).resolve()

    if scripts_arg:
        scripts = Path(scripts_arg).resolve()
        if not scripts.exists():
            raise SystemExit(f"OpenOCD scripts directory not found: {scripts}")
        return str(exe), str(scripts)

    if DEFAULT_SCRIPTS.exists():
        return str(exe), str(DEFAULT_SCRIPTS)

    candidates = [
        exe.parent.parent / "share" / "openocd" / "scripts",
        exe.parent.parent / "openocd" / "scripts",
    ]
    for candidate in candidates:
        if (candidate / "target" / "stm32h7x.cfg").exists():
            return str(exe), str(candidate)
    return str(exe), None


def openocd_cmd(openocd: str, scripts: str | None, interface: str, target: str,
                swd_khz: int, commands: list[str]) -> list[str]:
    cmd = [openocd]
    if scripts:
        cmd += ["-s", scripts]
    cmd += ["-f", interface, "-f", target, "-c", f"adapter speed {swd_khz}"]
    for command in commands:
        cmd += ["-c", command]
    return cmd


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
        "stdout_tail": "\n".join(stdout.splitlines()[-20:]),
        "stderr_tail": "\n".join(stderr.splitlines()[-80:]),
        "log_path": str(log_path),
        "cmd": cmd,
        "output": text,
    }


def parse_mdw(text: str) -> dict[int, int]:
    values: dict[int, int] = {}
    for match in re.finditer(r"0x([0-9a-fA-F]{8})\s*:\s*((?:[0-9a-fA-F]{8}\s*)+)", text):
        base = int(match.group(1), 16)
        for index, word in enumerate(match.group(2).split()):
            values[base + index * 4] = int(word, 16)
    return values


def h750_480mhz_openocd_commands() -> list[str]:
    # Mirrors code/h750tb/Core/Src/main.c SystemClock_Config():
    # HSE=25MHz, PLL1 M=5 N=192 P=2 Q=15 R=2, SYSCLK=PLL1P=480MHz.
    return [
        'echo "HB_H750_CLOCK_INIT direct-480 begin"',
        # FLASH_ACR: WRHIGHFREQ=0b11, LATENCY=4WS, matching Cube readback 0x34.
        "mww 0x52002000 0x00000034",
        # PWR_LDO_SUPPLY. On H750 Scale0 also needs VOS1 + SYSCFG_PWRCR.ODEN.
        "mww 0x5802480C 0x00000002",
        "mww 0x580244F4 0x00000002",
        "mww 0x58024818 0x0000C000",
        "sleep 5",
        "mww 0x5800042C 0x00000001",
        "sleep 5",
        # Keep bus prescalers in safe final state before switching SYSCLK.
        "mww 0x58024418 0x00000048",
        "mww 0x5802441C 0x00000440",
        "mww 0x58024420 0x00000040",
        # PLL1 config observed from the Cube-generated firmware.
        "mww 0x58024428 0x02020052",
        "mww 0x5802442C 0x01FF0009",
        "mww 0x58024430 0x010E02BF",
        "mww 0x58024434 0x00000000",
        # Enable HSE, then PLL1, then switch SW=PLL1.
        "mww 0x58024400 0x00010001",
        "sleep 20",
        "mdw 0x58024400 1",
        "mww 0x58024400 0x01010001",
        "sleep 20",
        "mdw 0x58024400 1",
        "mww 0x58024410 0x00000003",
        "sleep 10",
        'echo "HB_H750_CLOCK_INIT direct-480 done"',
    ]


def h750_clock_probe_commands() -> list[str]:
    return [f"mdw 0x{addr:08X} 1" for addr in H750_CLOCK_REGS.values()]


def summarize_h750_clock(output: str) -> dict[str, object]:
    mdw = parse_mdw(output)
    regs = {name: mdw.get(addr) for name, addr in H750_CLOCK_REGS.items()}
    missing = [name for name, value in regs.items() if value is None]
    summary: dict[str, object] = {
        "registers": {name: (f"0x{value:08X}" if value is not None else None)
                      for name, value in regs.items()},
        "missing_registers": missing,
    }
    if missing:
        return summary

    pllckselr = int(regs["RCC_PLLCKSELR"])
    pllcfgr = int(regs["RCC_PLLCFGR"])
    pll1divr = int(regs["RCC_PLL1DIVR"])
    cfgr = int(regs["RCC_CFGR"])
    d1cfgr = int(regs["RCC_D1CFGR"])
    pwr_d3cr = int(regs["PWR_D3CR"])
    divm1 = (pllckselr >> 4) & 0x3F
    n1 = (pll1divr & 0x1FF) + 1
    p1 = ((pll1divr >> 9) & 0x7F) + 1
    q1 = ((pll1divr >> 16) & 0x7F) + 1
    r1 = ((pll1divr >> 24) & 0x7F) + 1
    source = pllckselr & 0x3
    pll_src_hz = 25_000_000 if source == 2 else None
    pll1_p_hz = None
    if pll_src_hz is not None and divm1:
        pll1_p_hz = (pll_src_hz / divm1) * n1 / p1
    hpre_field = d1cfgr & 0xF
    hpre_div = 1 if hpre_field < 8 else {8: 2, 9: 4, 10: 8, 11: 16, 12: 64, 13: 128, 14: 256, 15: 512}[hpre_field]
    sysclk_hz = pll1_p_hz if ((cfgr >> 3) & 0x7) == 3 else None
    summary.update({
        "sysclk_source_status": "PLL1" if ((cfgr >> 3) & 0x7) == 3 else f"not_pll1({(cfgr >> 3) & 0x7})",
        "pll1": {
            "source": "HSE" if source == 2 else f"source({source})",
            "m": divm1,
            "n": n1,
            "p": p1,
            "q": q1,
            "r": r1,
            "frac_en": bool(pllcfgr & 1),
            "p_mhz": (pll1_p_hz / 1_000_000.0) if pll1_p_hz is not None else None,
        },
        "computed": {
            "sysclk_mhz": (sysclk_hz / 1_000_000.0) if sysclk_hz is not None else None,
            "hclk_mhz": (sysclk_hz / hpre_div / 1_000_000.0) if sysclk_hz is not None else None,
        },
        "flash_latency_ws": int(regs["FLASH_ACR"]) & 0xF,
        "pwr": {
            "vos": (pwr_d3cr >> 14) & 0x3,
            "vos_ready": bool(pwr_d3cr & (1 << 13)),
            "ldo_enabled": bool(int(regs["PWR_CR3"]) & (1 << 1)),
            "syscfg_clock_enabled": bool(int(regs["RCC_APB4ENR"]) & (1 << 1)),
            "overdrive_enabled": bool(int(regs["SYSCFG_PWRCR"]) & 1),
        },
    })
    return summary


def parse_time_us(output: str, tag: str) -> float | None:
    match = re.search(rf"{re.escape(tag)}\s+(\d+)\s+microseconds", output)
    if not match:
        return None
    return int(match.group(1)) / 1_000_000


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


def main() -> int:
    parser = argparse.ArgumentParser(
        description="OpenOCD SRAM write/read benchmark for STM32H750 through HB Probe CMSIS-DAP."
    )
    parser.add_argument("swd_khz", type=int, help="SWD adapter speed in kHz, e.g. 10000.")
    parser.add_argument("--loader-addr", type=parse_int, default=DEFAULT_LOADER_ADDR,
                        help="RAM loader base address. Default 0x20000000.")
    parser.add_argument("--address", type=parse_int, default=None,
                        help="RAM test base address. Default 0x24000000 when loader is at 0x20000000.")
    parser.add_argument("--length", type=parse_int, default=None,
                        help="RAM test length. Default 0x80000 when loader is at 0x20000000.")
    parser.add_argument("--openocd", help="Path to openocd executable.")
    parser.add_argument("--scripts", help="Path to OpenOCD scripts directory.")
    parser.add_argument("--interface", default=DEFAULT_INTERFACE, help=f"OpenOCD interface cfg. Default {DEFAULT_INTERFACE}.")
    parser.add_argument("--target", default=DEFAULT_TARGET, help=f"OpenOCD target cfg. Default {DEFAULT_TARGET}.")
    parser.add_argument("--work-dir", type=Path, default=None, help="Directory for pattern/readback/log/result files.")
    parser.add_argument("--timeout", type=float, default=120.0, help="OpenOCD timeout in seconds.")
    parser.add_argument("--no-reset", action="store_true", help="Use halt instead of reset halt before the RAM test.")
    parser.add_argument("--h750-clock-init", choices=["direct-480", "reset-run-480", "none"], default="direct-480",
                        help="Prepare STM32H750 target clock before RAM test. Default direct-480.")
    parser.add_argument("--reset-run-ms", type=int, default=500,
                        help="Run time in ms for --h750-clock-init reset-run-480. Default 500.")
    args = parser.parse_args()

    if args.swd_khz <= 0:
        raise SystemExit("swd_khz must be > 0")

    address = args.address
    length = args.length
    if address is None:
        address = DEFAULT_TEST_ADDR if args.loader_addr == DEFAULT_LOADER_ADDR else DEFAULT_TEST_ADDR
    if length is None:
        length = DEFAULT_TEST_LEN if args.loader_addr == DEFAULT_LOADER_ADDR else DEFAULT_TEST_LEN
    if length <= 0:
        raise SystemExit("length must be > 0")

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    work_dir = args.work_dir or (ROOT / "skill" / f"h750_ram_rw_{args.swd_khz}k_{timestamp}")
    work_dir.mkdir(parents=True, exist_ok=True)
    pattern = work_dir / "ram_pattern.bin"
    readback = work_dir / "ram_readback.bin"
    result_json = work_dir / "result.json"
    log_path = work_dir / "openocd_ram_rw.log"

    make_pattern(pattern, length)
    if readback.exists():
        readback.unlink()

    openocd, scripts = resolve_openocd(args.openocd, args.scripts)
    reset_cmd = "halt" if args.no_reset else "reset halt"
    commands = ["init"]
    if args.h750_clock_init == "reset-run-480":
        if args.no_reset:
            commands += ["halt"]
        else:
            commands += ["reset run", f"sleep {max(0, args.reset_run_ms)}", "halt"]
    else:
        commands.append(reset_cmd)
        if args.h750_clock_init == "direct-480":
            commands += h750_480mhz_openocd_commands()

    commands += h750_clock_probe_commands()
    commands += [
        f'echo "HB_RAM_WRITE_TIME [time {{load_image "{tcl_path(pattern)}" 0x{address:08X} bin}} 1]"',
    ]
    commands += [
        f'echo "HB_RAM_READ_TIME [time {{dump_image "{tcl_path(readback)}" 0x{address:08X} {length}}} 1]"',
        "shutdown",
    ]

    cmd = openocd_cmd(openocd, scripts, args.interface, args.target, args.swd_khz, commands)
    run = run_openocd(cmd, args.timeout, log_path)
    write_s = parse_time_us(str(run["output"]), "HB_RAM_WRITE_TIME")
    read_s = parse_time_us(str(run["output"]), "HB_RAM_READ_TIME")

    readback_exists = readback.exists() and readback.stat().st_size == length
    verify_ok = False
    first_mismatch = None
    if readback_exists:
        verify_ok, first_mismatch = compare_files(pattern, readback)

    result = {
        "timestamp": timestamp,
        "swd_khz_requested": args.swd_khz,
        "openocd_actual_khz": run["actual_openocd_khz"],
        "dpidr": run["dpidr"],
        "h750_clock_init": args.h750_clock_init,
        "h750_clock_summary": summarize_h750_clock(str(run["output"])),
        "loader_addr": f"0x{args.loader_addr:08X}",
        "address": f"0x{address:08X}",
        "length": length,
        "length_hex": f"0x{length:X}",
        "pattern": str(pattern),
        "readback": str(readback),
        "pattern_sha256": sha256(pattern),
        "readback_sha256": sha256(readback) if readback_exists else None,
        "write_s": write_s,
        "read_s": read_s,
        "write_MBps": mbps(length, write_s) if write_s is not None else None,
        "read_MBps": mbps(length, read_s) if read_s is not None else None,
        "verify_ok": verify_ok,
        "first_mismatch": first_mismatch,
        "returncode": run["returncode"],
        "log_path": str(log_path),
        "cmd": run["cmd"],
        "stderr_tail": run["stderr_tail"],
    }
    result_json.write_text(json.dumps(result, indent=2), encoding="utf-8")

    print(f"swd_khz={args.swd_khz}")
    print(f"address=0x{address:08X} length=0x{length:X} ({length} bytes)")
    print(f"work_dir={work_dir}")
    print(f"openocd_returncode={run['returncode']} actual_khz={run['actual_openocd_khz']} dpidr={run['dpidr']}")
    clock_summary = result["h750_clock_summary"]
    computed = clock_summary.get("computed", {}) if isinstance(clock_summary, dict) else {}
    pwr = clock_summary.get("pwr", {}) if isinstance(clock_summary, dict) else {}
    print(
        "h750_clock="
        f"init={args.h750_clock_init} "
        f"source={clock_summary.get('sysclk_source_status') if isinstance(clock_summary, dict) else None} "
        f"sysclk_mhz={computed.get('sysclk_mhz')} hclk_mhz={computed.get('hclk_mhz')} "
        f"vos={pwr.get('vos')} vos_ready={pwr.get('vos_ready')} "
        f"ldo={pwr.get('ldo_enabled')} overdrive={pwr.get('overdrive_enabled')}"
    )
    if write_s is not None:
        print(f"write_s={write_s:.6f} write_MBps={mbps(length, write_s):.3f}")
    else:
        print("write_s=unparsed")
    if read_s is not None:
        print(f"read_s={read_s:.6f} read_MBps={mbps(length, read_s):.3f}")
    else:
        print("read_s=unparsed")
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
