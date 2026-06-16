#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import time
from datetime import datetime
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OPENOCD = Path(r"G:\daplink_hs\openocd-hb\install\bin\openocd.exe")
DEFAULT_SCRIPTS = Path(r"G:\daplink_hs\openocd-hb\install\share\openocd\scripts")
DEFAULT_INTERFACE = "interface/daplink-bulk.cfg"
DEFAULT_TARGET = "target/stm32h7x.cfg"

RCC_BASE = 0x58024400
FLASH_BASE = 0x52002000
PWR_BASE = 0x58024800

REGS = {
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
    "SYSCFG_PWRCR": 0x5800042C,
}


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

    candidate = exe.parent.parent / "share" / "openocd" / "scripts"
    if (candidate / "target" / "stm32h7x.cfg").exists():
        return str(exe), str(candidate)
    return str(exe), None


def run_openocd(cmd: list[str], timeout_s: float, log_path: Path) -> tuple[int, str, float]:
    t0 = time.perf_counter()
    try:
        cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s)
        text = (cp.stdout or "") + "\n" + (cp.stderr or "")
        rc = cp.returncode
    except subprocess.TimeoutExpired as exc:
        stdout = exc.stdout if isinstance(exc.stdout, str) else (exc.stdout or b"").decode(errors="replace")
        stderr = exc.stderr if isinstance(exc.stderr, str) else (exc.stderr or b"").decode(errors="replace")
        text = stdout + "\n" + stderr + f"\nTIMEOUT after {timeout_s:.1f}s\n"
        rc = -999
    elapsed_s = time.perf_counter() - t0
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log_path.write_text(text, encoding="utf-8", errors="replace")
    return rc, text, elapsed_s


def parse_mdw(text: str) -> dict[int, int]:
    values: dict[int, int] = {}
    for match in re.finditer(r"0x([0-9a-fA-F]{8})\s*:\s*((?:[0-9a-fA-F]{8}\s*)+)", text):
        base = int(match.group(1), 16)
        words = match.group(2).split()
        for index, word in enumerate(words):
            values[base + index * 4] = int(word, 16)
    return values


def prescaler_div(field: int) -> int:
    if field < 8:
        return 1
    return {
        8: 2,
        9: 4,
        10: 8,
        11: 16,
        12: 64,
        13: 128,
        14: 256,
        15: 512,
    }[field]


def mhz(value_hz: float | None) -> float | None:
    if value_hz is None:
        return None
    return value_hz / 1_000_000.0


def decode_clock(reg: dict[str, int], hse_hz: int, hsi_hz: int, csi_hz: int) -> dict[str, object]:
    cr = reg["RCC_CR"]
    cfgr = reg["RCC_CFGR"]
    d1cfgr = reg["RCC_D1CFGR"]
    pllckselr = reg["RCC_PLLCKSELR"]
    pllcfgr = reg["RCC_PLLCFGR"]
    pll1divr = reg["RCC_PLL1DIVR"]
    pll1fracr = reg["RCC_PLL1FRACR"]
    flash_acr = reg["FLASH_ACR"]
    pwr_d3cr = reg["PWR_D3CR"]

    sws = (cfgr >> 3) & 0x7
    sws_name = {0: "HSI", 1: "CSI", 2: "HSE", 3: "PLL1"}.get(sws, f"reserved({sws})")
    pllsrc = pllckselr & 0x3
    pllsrc_name = {0: "HSI", 1: "CSI", 2: "HSE", 3: "none"}.get(pllsrc, f"reserved({pllsrc})")
    pll_src_hz = {0: hsi_hz, 1: csi_hz, 2: hse_hz}.get(pllsrc)

    divm1 = (pllckselr >> 4) & 0x3F
    n1 = (pll1divr & 0x1FF) + 1
    p1 = ((pll1divr >> 9) & 0x7F) + 1
    q1 = ((pll1divr >> 16) & 0x7F) + 1
    r1 = ((pll1divr >> 24) & 0x7F) + 1
    frac_en = pllcfgr & 0x1
    fracn1 = ((pll1fracr >> 3) & 0x1FFF) if frac_en else 0

    pll_vco_in_hz = None
    pll_vco_hz = None
    pll1_p_hz = None
    pll1_q_hz = None
    pll1_r_hz = None
    if pll_src_hz is not None and divm1:
        pll_vco_in_hz = pll_src_hz / divm1
        pll_vco_hz = pll_vco_in_hz * (n1 + fracn1 / 8192.0)
        pll1_p_hz = pll_vco_hz / p1
        pll1_q_hz = pll_vco_hz / q1
        pll1_r_hz = pll_vco_hz / r1

    if sws == 0:
        sysclk_hz = float(hsi_hz)
    elif sws == 1:
        sysclk_hz = float(csi_hz)
    elif sws == 2:
        sysclk_hz = float(hse_hz)
    elif sws == 3:
        # STM32H750 HAL uses PLL1P for RCC_SYSCLKSOURCE_PLLCLK.
        sysclk_hz = pll1_p_hz
    else:
        sysclk_hz = None

    d1cpre_field = (d1cfgr >> 8) & 0xF
    hpre_field = d1cfgr & 0xF
    d1cpre_div = prescaler_div(d1cpre_field)
    hpre_div = prescaler_div(hpre_field)
    d1cpre_hz = (sysclk_hz / d1cpre_div) if sysclk_hz is not None else None
    hclk_hz = (d1cpre_hz / hpre_div) if d1cpre_hz is not None else None

    return {
        "clock_ready": {
            "hse_on": bool(cr & (1 << 16)),
            "hse_ready": bool(cr & (1 << 17)),
            "pll1_on": bool(cr & (1 << 24)),
            "pll1_ready": bool(cr & (1 << 25)),
        },
        "sysclk_source_status": sws_name,
        "pll1": {
            "source": pllsrc_name,
            "source_hz": pll_src_hz,
            "m": divm1,
            "n": n1,
            "p": p1,
            "q": q1,
            "r": r1,
            "frac_en": bool(frac_en),
            "fracn": fracn1,
            "vco_in_mhz": mhz(pll_vco_in_hz),
            "vco_mhz": mhz(pll_vco_hz),
            "p_mhz": mhz(pll1_p_hz),
            "q_mhz": mhz(pll1_q_hz),
            "r_mhz": mhz(pll1_r_hz),
        },
        "prescalers": {
            "d1cpre_field": d1cpre_field,
            "d1cpre_div": d1cpre_div,
            "hpre_field": hpre_field,
            "hpre_div": hpre_div,
        },
        "computed": {
            "sysclk_mhz": mhz(sysclk_hz),
            "d1_core_mhz": mhz(d1cpre_hz),
            "hclk_mhz": mhz(hclk_hz),
        },
        "flash_latency_ws": flash_acr & 0xF,
        "pwr": {
            "vos": (pwr_d3cr >> 14) & 0x3,
            "vos_ready": bool(pwr_d3cr & (1 << 13)),
            "ldo_enabled": bool(reg["PWR_CR3"] & (1 << 1)),
            "syscfg_clock_enabled": bool(reg["RCC_APB4ENR"] & (1 << 1)),
            "overdrive_enabled": bool(reg["SYSCFG_PWRCR"] & 1),
        },
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Read and decode STM32H750 RCC clock registers through OpenOCD.")
    parser.add_argument("--adapter-khz", type=int, default=1000)
    parser.add_argument("--reset-run-ms", type=int, default=500, help="Run after reset before halting. Use 0 to skip reset-run.")
    parser.add_argument("--openocd")
    parser.add_argument("--scripts")
    parser.add_argument("--interface", default=DEFAULT_INTERFACE)
    parser.add_argument("--target", default=DEFAULT_TARGET)
    parser.add_argument("--hse-hz", type=int, default=25_000_000)
    parser.add_argument("--hsi-hz", type=int, default=64_000_000)
    parser.add_argument("--csi-hz", type=int, default=4_000_000)
    parser.add_argument("--timeout", type=float, default=20.0)
    parser.add_argument("--out-dir", type=Path, default=ROOT / "skill" / "captures")
    args = parser.parse_args()

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    log_path = args.out_dir / f"h750_clock_check_{timestamp}.log"
    json_path = args.out_dir / f"h750_clock_check_{timestamp}.json"

    openocd, scripts = resolve_openocd(args.openocd, args.scripts)
    commands = ["init"]
    if args.reset_run_ms > 0:
        commands += ["reset run", f"sleep {args.reset_run_ms}", "halt"]
    else:
        commands += ["halt"]
    commands += [f"mdw 0x{addr:08X} 1" for addr in REGS.values()]
    commands += ["reg pc", "reg msp", "shutdown"]

    cmd = [openocd]
    if scripts:
        cmd += ["-s", scripts]
    cmd += ["-f", args.interface, "-f", args.target, "-c", f"adapter speed {args.adapter_khz}"]
    for command in commands:
        cmd += ["-c", command]

    rc, output, elapsed_s = run_openocd(cmd, args.timeout, log_path)
    mdw = parse_mdw(output)
    reg = {name: mdw.get(addr) for name, addr in REGS.items()}
    missing = [name for name, value in reg.items() if value is None]
    decoded = None
    if not missing:
        decoded = decode_clock({name: int(value) for name, value in reg.items()}, args.hse_hz, args.hsi_hz, args.csi_hz)

    pc_match = re.findall(r"pc\s+\(/32\):\s+0x([0-9a-fA-F]+)", output)
    msp_match = re.findall(r"msp\s+\(/32\):\s+0x([0-9a-fA-F]+)", output)
    result = {
        "timestamp": timestamp,
        "returncode": rc,
        "elapsed_s": elapsed_s,
        "openocd_log": str(log_path),
        "cmd": cmd,
        "hse_hz_assumed": args.hse_hz,
        "registers": {name: (f"0x{value:08X}" if value is not None else None) for name, value in reg.items()},
        "missing_registers": missing,
        "decoded": decoded,
        "pc": f"0x{pc_match[-1]}" if pc_match else None,
        "msp": f"0x{msp_match[-1]}" if msp_match else None,
    }
    json_path.write_text(json.dumps(result, indent=2), encoding="utf-8")

    print(f"log={log_path}")
    print(f"json={json_path}")
    print(f"returncode={rc}")
    if missing:
        print(f"missing_registers={','.join(missing)}")
    if decoded:
        pll = decoded["pll1"]
        comp = decoded["computed"]
        print(f"sysclk_source={decoded['sysclk_source_status']}")
        print(
            "pll1="
            f"src={pll['source']} m={pll['m']} n={pll['n']} p={pll['p']} q={pll['q']} r={pll['r']} "
            f"vco_in={pll['vco_in_mhz']:.6g}MHz vco={pll['vco_mhz']:.6g}MHz "
            f"p={pll['p_mhz']:.6g}MHz q={pll['q_mhz']:.6g}MHz r={pll['r_mhz']:.6g}MHz"
        )
        print(
            f"computed=sysclk={comp['sysclk_mhz']:.6g}MHz "
            f"d1_core={comp['d1_core_mhz']:.6g}MHz hclk={comp['hclk_mhz']:.6g}MHz"
        )
        print(
            f"flash_latency_ws={decoded['flash_latency_ws']} "
            f"vos={decoded['pwr']['vos']} vos_ready={decoded['pwr']['vos_ready']} "
            f"ldo={decoded['pwr']['ldo_enabled']} "
            f"syscfg_clk={decoded['pwr']['syscfg_clock_enabled']} "
            f"overdrive={decoded['pwr']['overdrive_enabled']}"
        )
    if result["pc"] or result["msp"]:
        print(f"pc={result['pc']} msp={result['msp']}")
    return 0 if rc == 0 and not missing else 1


if __name__ == "__main__":
    raise SystemExit(main())
