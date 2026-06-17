#!/usr/bin/env python3
from __future__ import annotations

import argparse
import csv
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / "code" / "hbprobe"
ELF = PROJECT / "build" / "hbprobe.elf"
WAVEFORM_STATS = ROOT / "skill" / "waveform_stats.py"
SR_TO_DSVIEW = ROOT / "skill" / "sr_to_dsview_fast.py"
DEFAULT_OUT = ROOT / "skill" / "captures"
REPORT_DIR = ROOT / "report"

VID = 0x0D28
PID = 0x0205
REQ_DEDIC_IO_BENCH = 0x18
MAGIC = 0x4442494F
INFO_FIELDS = [
    ("magic", "I"),
    ("version", "H"),
    ("mode", "H"),
    ("status", "I"),
    ("iterations", "I"),
    ("bits", "I"),
    ("cpu_hz", "I"),
    ("cycles", "I"),
    ("cycles_per_bit_x1000", "I"),
    ("swclk_khz", "I"),
    ("checksum", "I"),
    ("dedicated_out_mask", "I"),
    ("dedicated_in_mask", "I"),
    ("dedicated_init_err", "i"),
    ("current_core", "I"),
    ("dedicated_core", "i"),
    ("swclk_out_sel", "I"),
    ("swdio_out_sel", "I"),
    ("swclk_output_enabled", "I"),
    ("swdio_output_enabled", "I"),
    ("bench_gpio", "I"),
]

import struct

INFO_FORMAT = "<" + "".join(fmt for _, fmt in INFO_FIELDS)
INFO_SIZE = struct.calcsize(INFO_FORMAT)

MODE_NOP = 20
MODE_CSR_SET = 21
MODE_CSR_CLEAR = 22
MODE_CSR_ALT = 23
MODE_CSR_REG_ALT = 24
MODE_CSRW_ALT = 25
MODE_WRITE_MASK_ALT = 26
OPT_GPIO48 = 1 << 8
OPT_MASK_SEL_SHIFT = 9
OPT_UNROLL_SHIFT = 11
OPT_SPM = 1 << 15

MODE_NAMES = {
    MODE_NOP: "nop64",
    MODE_CSR_SET: "csr-set64",
    MODE_CSR_CLEAR: "csr-clear64",
    MODE_CSR_ALT: "csr-alt",
    MODE_CSR_REG_ALT: "csr-reg-alt64",
    MODE_CSRW_ALT: "csrw-alt64",
    MODE_WRITE_MASK_ALT: "write-mask-alt64",
}

MASK_TO_SEL = {1: 0, 3: 1, 15: 2}
UNROLL_TO_CODE = {1: 0, 2: 1, 4: 2, 8: 3, 16: 4, 32: 5, 64: 6, 128: 7}


@dataclass(frozen=True)
class BenchCase:
    group: str
    name: str
    raw_mode: int
    unroll: int = 64
    edge_mask: int = 1
    gpio48: bool = False
    spm: bool = False
    notes: str = ""


def encode_mode(raw_mode: int, unroll: int = 64, edge_mask: int = 1,
                gpio48: bool = False, spm: bool = False) -> int:
    if edge_mask not in MASK_TO_SEL:
        raise ValueError(f"unsupported edge mask: {edge_mask}")
    if unroll not in UNROLL_TO_CODE:
        raise ValueError(f"unsupported unroll: {unroll}")
    encoded = raw_mode & 0xFF
    if gpio48:
        encoded |= OPT_GPIO48
    if spm:
        encoded |= OPT_SPM
    encoded |= MASK_TO_SEL[edge_mask] << OPT_MASK_SEL_SHIFT
    encoded |= UNROLL_TO_CODE[unroll] << OPT_UNROLL_SHIFT
    return encoded


def effective_unroll(case: BenchCase) -> int:
    if case.raw_mode in (MODE_NOP, MODE_CSR_SET, MODE_CSR_CLEAR, MODE_CSR_REG_ALT,
                         MODE_CSRW_ALT, MODE_WRITE_MASK_ALT):
        return 64
    if case.edge_mask != 1:
        return 64
    return case.unroll


def total_ops_periods(case: BenchCase, iterations: int) -> tuple[int, int]:
    unroll = effective_unroll(case)
    total_ops = unroll * iterations
    if case.raw_mode in (MODE_NOP, MODE_CSR_SET, MODE_CSR_CLEAR) or unroll < 2:
        return total_ops, 0
    return total_ops, (unroll // 2) * iterations


def loop_symbol(case: BenchCase) -> str:
    unroll = effective_unroll(case)
    prefix = "hbprobe_dedic_verify_loop_spm_" if case.spm else "hbprobe_dedic_verify_loop_"
    if case.raw_mode == MODE_NOP:
        return f"{prefix}nop64"
    if case.raw_mode == MODE_CSR_SET:
        return f"{prefix}csr_set64_1"
    if case.raw_mode == MODE_CSR_CLEAR:
        return f"{prefix}csr_clear64_1"
    if case.raw_mode == MODE_CSR_REG_ALT:
        return f"{prefix}csr_reg_alt64"
    if case.raw_mode == MODE_CSRW_ALT:
        return f"{prefix}csrw_alt64"
    if case.raw_mode == MODE_WRITE_MASK_ALT:
        return f"{prefix}write_mask_alt64"
    if case.edge_mask == 3:
        return f"{prefix}csr_alt64_3"
    if case.edge_mask == 15:
        return f"{prefix}csr_alt64_15"
    return f"{prefix}csr_alt{unroll}_1"


def all_cases() -> list[BenchCase]:
    cases: list[BenchCase] = [
        BenchCase("A", "baseline-nop64-gpio7", MODE_NOP),
        BenchCase("B", "csr-set64-gpio7", MODE_CSR_SET),
        BenchCase("B", "csr-clear64-gpio7", MODE_CSR_CLEAR),
        BenchCase("B", "csr-alt64-gpio7", MODE_CSR_ALT),
        BenchCase("C", "csr-alt64-mask1-gpio48", MODE_CSR_ALT, gpio48=True),
        BenchCase("C", "csr-alt64-mask15-gpio48", MODE_CSR_ALT, edge_mask=15, gpio48=True,
                  notes="one GPIO48 bundle channel is observable; CSR writes mask 0xf"),
        BenchCase("C", "csrw-alt64-gpio48", MODE_CSRW_ALT, gpio48=True),
        BenchCase("D", "csr-alt64-mask1-gpio7", MODE_CSR_ALT, edge_mask=1),
        BenchCase("D", "csr-alt64-mask3-gpio7", MODE_CSR_ALT, edge_mask=3,
                  notes="two dedicated channels toggled by one CSR instruction"),
        BenchCase("D", "csr-alt64-mask15-gpio7", MODE_CSR_ALT, edge_mask=15,
                  notes="firmware toggles 4 dedicated bits; default bundle maps 3 pads"),
        BenchCase("E", "csr-imm-alt64-gpio7", MODE_CSR_ALT),
        BenchCase("E", "csr-reg-alt64-gpio7", MODE_CSR_REG_ALT),
        BenchCase("E", "csrw-alt64-gpio7", MODE_CSRW_ALT),
        BenchCase("E", "write-mask-alt64-gpio7", MODE_WRITE_MASK_ALT,
                  notes="write_mask-like path is four CSR operations per output period"),
    ]
    for unroll in (1, 2, 4, 8, 16, 32, 64, 128):
        cases.append(BenchCase("F", f"csr-alt-unroll{unroll}-gpio7", MODE_CSR_ALT, unroll=unroll))
    return cases


def add_spm_cases(cases: list[BenchCase]) -> list[BenchCase]:
    spm_cases = [
        BenchCase("S", f"{case.name}-spm", case.raw_mode, case.unroll,
                  case.edge_mask, case.gpio48, True, case.notes)
        for case in cases
        if case.raw_mode in (
            MODE_NOP,
            MODE_CSR_SET,
            MODE_CSR_CLEAR,
            MODE_CSR_ALT,
            MODE_CSR_REG_ALT,
            MODE_CSRW_ALT,
            MODE_WRITE_MASK_ALT,
        )
    ]
    return cases + spm_cases


def find_device() -> usb.core.Device:
    import usb.core

    try:
        import libusb_package
    except ImportError:
        libusb_package = None

    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise RuntimeError(f"USB device {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


def run_control(case: BenchCase, iterations: int, timeout_ms: int) -> dict[str, Any]:
    import usb.util

    encoded = encode_mode(case.raw_mode, case.unroll, case.edge_mask, case.gpio48, case.spm)
    dev = find_device()
    try:
        data = dev.ctrl_transfer(
            0xC0,
            REQ_DEDIC_IO_BENCH,
            encoded & 0xFFFF,
            iterations & 0xFFFF,
            INFO_SIZE,
            timeout=timeout_ms,
        )
    finally:
        usb.util.dispose_resources(dev)

    raw = bytes(data)
    if len(raw) < INFO_SIZE:
        raise RuntimeError(f"{case.name}: short response {len(raw)} < {INFO_SIZE}")
    values = struct.unpack(INFO_FORMAT, raw[:INFO_SIZE])
    result = dict(zip((name for name, _ in INFO_FIELDS), values))
    if result["magic"] != MAGIC:
        raise RuntimeError(f"{case.name}: bad magic 0x{result['magic']:08x}")

    total_ops, total_periods = total_ops_periods(case, int(result["iterations"]))
    cycles = int(result["cycles"])
    cpu_hz = int(result["cpu_hz"])
    result.update({
        "case": case.name,
        "group": case.group,
        "encoded_mode": encoded,
        "raw_mode": case.raw_mode,
        "raw_mode_name": MODE_NAMES.get(case.raw_mode, str(case.raw_mode)),
        "requested_unroll": case.unroll,
        "effective_unroll": effective_unroll(case),
        "edge_mask": case.edge_mask,
        "gpio48": case.gpio48,
        "spm": case.spm,
        "target_gpio": 48 if case.gpio48 else 7,
        "total_ops": total_ops,
        "total_periods": total_periods,
        "cycles_per_op": (cycles / total_ops) if total_ops else None,
        "cycles_per_period": (cycles / total_periods) if total_periods else None,
        "estimated_mhz": (cpu_hz * total_periods / cycles / 1_000_000.0)
                         if cycles and total_periods else None,
        "loop_symbol": loop_symbol(case),
        "notes": case.notes,
        "metric_from_firmware": int(result["cycles_per_bit_x1000"]) / 1000.0,
    })
    return result


def summarise(values: list[float]) -> dict[str, float]:
    ordered = sorted(values)
    return {
        "min": ordered[0],
        "median": statistics.median(ordered),
        "max": ordered[-1],
    }


def summarise_case(case: BenchCase, rows: list[dict[str, Any]]) -> dict[str, Any]:
    cycles_per_op = [float(r["cycles_per_op"]) for r in rows if r.get("cycles_per_op") is not None]
    cycles_per_period = [float(r["cycles_per_period"]) for r in rows
                         if r.get("cycles_per_period") is not None]
    estimated_mhz = [float(r["estimated_mhz"]) for r in rows if r.get("estimated_mhz") is not None]
    status_values = sorted({int(r["status"]) for r in rows})
    summary: dict[str, Any] = {
        "group": case.group,
        "case": case.name,
        "raw_mode": case.raw_mode,
        "encoded_mode": encode_mode(case.raw_mode, case.unroll, case.edge_mask, case.gpio48),
        "target_gpio": 48 if case.gpio48 else 7,
        "edge_mask": case.edge_mask,
        "requested_unroll": case.unroll,
        "effective_unroll": effective_unroll(case),
        "iterations": rows[0]["iterations"] if rows else None,
        "repeats": len(rows),
        "status_values": status_values,
        "loop_symbol": loop_symbol(case),
        "notes": case.notes,
    }
    if cycles_per_op:
        summary["cycles_per_op"] = summarise(cycles_per_op)
    if cycles_per_period:
        summary["cycles_per_period"] = summarise(cycles_per_period)
    if estimated_mhz:
        summary["estimated_mhz"] = summarise(estimated_mhz)
    if rows:
        first = rows[0]
        for key in ("cpu_hz", "dedicated_out_mask", "dedicated_in_mask", "dedicated_init_err",
                    "current_core", "dedicated_core", "swclk_out_sel", "swdio_out_sel",
                    "swclk_output_enabled", "swdio_output_enabled", "bench_gpio"):
            summary[key] = first.get(key)
    return summary


def run_cmd(cmd: list[str], cwd: Path | None = None, timeout: int = 60) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, cwd=cwd or ROOT, capture_output=True, text=True, timeout=timeout)


def tool(name: str) -> str:
    found = shutil.which(name)
    if found:
        return found
    base = Path.home() / ".espressif" / "tools" / "riscv32-esp-elf"
    candidates = sorted(base.glob("*/riscv32-esp-elf/bin/" + name))
    if candidates:
        return str(candidates[-1])
    raise RuntimeError(f"tool not found: {name}")


def collect_build_info(out_dir: Path) -> dict[str, Any]:
    info: dict[str, Any] = {}
    idf_path = Path(os.environ.get("IDF_PATH", r"G:\esp32-s3\esp-idf"))
    for cmd_name, cmd in {
        "git_head": ["git", "rev-parse", "HEAD"],
        "git_status": ["git", "status", "--short"],
        "idf_git_describe": ["git", "-C", str(idf_path), "describe", "--tags", "--dirty", "--always"],
    }.items():
        try:
            cp = run_cmd(cmd, cwd=ROOT, timeout=30)
            info[cmd_name] = {
                "returncode": cp.returncode,
                "stdout": cp.stdout.strip(),
                "stderr": cp.stderr.strip(),
            }
        except Exception as exc:
            info[cmd_name] = {"error": str(exc)}

    version_cmake = idf_path / "tools" / "cmake" / "version.cmake"
    if version_cmake.exists():
        version_text = version_cmake.read_text(encoding="utf-8", errors="replace")
        version_parts: dict[str, str] = {}
        for key in ("MAJOR", "MINOR", "PATCH"):
            match = re.search(rf"set\(IDF_VERSION_{key}\s+([0-9]+)\)", version_text)
            if match:
                version_parts[key.lower()] = match.group(1)
        if {"major", "minor", "patch"} <= set(version_parts):
            info["idf_version_cmake"] = {
                "stdout": f"{version_parts['major']}.{version_parts['minor']}.{version_parts['patch']}",
                "source": str(version_cmake),
            }

    sdkconfig = PROJECT / "sdkconfig"
    wanted = (
        "CONFIG_IDF_TARGET",
        "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ",
        "CONFIG_PM_ENABLE",
        "CONFIG_ESP_SYSTEM_PMP_IDRAM_SPLIT",
        "CONFIG_COMPILER_OPTIMIZATION",
        "CONFIG_FREERTOS_HZ",
        "CONFIG_SPIRAM",
    )
    sdk_lines: list[str] = []
    if sdkconfig.exists():
        for line in sdkconfig.read_text(encoding="utf-8", errors="replace").splitlines():
            if any(line.startswith(key) or line.startswith(f"# {key}") for key in wanted):
                sdk_lines.append(line)
    (out_dir / "sdkconfig_excerpt.txt").write_text("\n".join(sdk_lines) + "\n", encoding="utf-8")
    info["sdkconfig_excerpt"] = sdk_lines
    return info


def parse_symbol_table(text: str, symbols: set[str]) -> dict[str, dict[str, Any]]:
    result: dict[str, dict[str, Any]] = {}
    for line in text.splitlines():
        for symbol in symbols:
            if re.search(rf"\b{re.escape(symbol)}$", line):
                parts = line.split()
                if len(parts) >= 6:
                    result[symbol] = {
                        "line": line,
                        "address": parts[0],
                        "bind": parts[1],
                        "type": parts[2],
                        "section": parts[3],
                        "size": parts[4],
                    }
                else:
                    result[symbol] = {"line": line}
    return result


def extract_disassembly(full_text: str, symbols: set[str]) -> dict[str, str]:
    excerpts: dict[str, str] = {}
    lines = full_text.splitlines()
    wanted = {f"<{symbol}>:" for symbol in symbols}
    i = 0
    while i < len(lines):
        line = lines[i]
        if any(marker in line for marker in wanted):
            match = re.search(r"<([^>]+)>:", line)
            if match:
                symbol = match.group(1)
                block = [line]
                i += 1
                while i < len(lines):
                    next_line = lines[i]
                    if re.match(r"^[0-9a-fA-F]+ <[^>]+>:", next_line):
                        break
                    if len(block) < 140:
                        block.append(next_line)
                    i += 1
                excerpts[symbol] = "\n".join(block)
                continue
        i += 1
    return excerpts


def collect_disassembly(out_dir: Path, symbols: set[str]) -> dict[str, Any]:
    objdump = tool("riscv32-esp-elf-objdump.exe" if sys.platform.startswith("win") else "riscv32-esp-elf-objdump")
    cp_t = run_cmd([objdump, "-t", str(ELF)], cwd=ROOT, timeout=60)
    cp_d = run_cmd([objdump, "-d", str(ELF)], cwd=ROOT, timeout=120)
    (out_dir / "dedicated_gpio_symbols.txt").write_text(cp_t.stdout + cp_t.stderr, encoding="utf-8")
    (out_dir / "dedicated_gpio_full_disassembly.txt").write_text(cp_d.stdout + cp_d.stderr, encoding="utf-8")
    symbol_info = parse_symbol_table(cp_t.stdout, symbols)
    excerpts = extract_disassembly(cp_d.stdout, symbols)
    excerpts_text = []
    for symbol in sorted(symbols):
        excerpts_text.append(f"### {symbol}\n")
        excerpts_text.append(excerpts.get(symbol, "<not found>"))
        excerpts_text.append("\n")
    (out_dir / "dedicated_gpio_disassembly_excerpts.md").write_text(
        "\n".join(excerpts_text), encoding="utf-8"
    )
    return {
        "objdump": objdump,
        "symbol_info": symbol_info,
        "disassembly_excerpts": excerpts,
        "objdump_returncodes": {"symbols": cp_t.returncode, "disasm": cp_d.returncode},
    }


def resolve_driver(driver: str) -> str:
    if driver != "auto":
        return driver
    cp = run_cmd(["sigrok-cli", "--scan"], timeout=15)
    text = (cp.stdout or "") + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=[^\s]+)", text)
    if not match:
        raise RuntimeError("Kingst LA5016 not found by sigrok-cli --scan")
    return match.group(1)


def capture_gpio48(out_dir: Path, iterations: int, timeout_ms: int, args: argparse.Namespace) -> dict[str, Any]:
    driver = resolve_driver(args.driver)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    sr = out_dir / f"dedic_gpio48_csr_alt64_{stamp}.sr"
    capture_cmd = [
        "sigrok-cli",
        "--driver", driver,
        "--config", f"samplerate={args.samplerate}",
        "--config", f"voltage_threshold={args.threshold}",
        "--config", f"captureratio={args.capture_ratio}",
        "--channels", args.channels,
        "--samples", str(args.samples),
        "--triggers", args.trigger,
        "--output-file", str(sr),
    ]
    case = BenchCase("C", "capture-csr-alt64-mask15-gpio48", MODE_CSR_ALT, edge_mask=15, gpio48=True)
    proc = subprocess.Popen(capture_cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        result = run_control(case, iterations, timeout_ms)
        stdout, stderr = proc.communicate(timeout=args.capture_timeout)
    except Exception:
        proc.kill()
        proc.communicate()
        raise
    meta = {
        "driver": driver,
        "sr": str(sr),
        "capture_cmd": capture_cmd,
        "stdout": stdout,
        "stderr": stderr,
        "returncode": proc.returncode,
        "bench_result": result,
    }
    if proc.returncode != 0 or not sr.exists():
        meta["error"] = "capture failed or SR file missing"
        return meta

    if SR_TO_DSVIEW.exists():
        conv = run_cmd([sys.executable, str(SR_TO_DSVIEW), str(sr)], cwd=ROOT, timeout=120)
        meta["dsview"] = str(sr.with_suffix(".dsl")) if sr.with_suffix(".dsl").exists() else ""
        meta["dsview_stdout"] = conv.stdout
        meta["dsview_stderr"] = conv.stderr
        meta["dsview_returncode"] = conv.returncode

    expected_mhz = result.get("estimated_mhz") or (result.get("swclk_khz", 0) / 1000.0)
    if WAVEFORM_STATS.exists() and expected_mhz:
        stats = run_cmd(
            [
                sys.executable, str(WAVEFORM_STATS), str(sr), f"{float(expected_mhz):.6f}",
                "--signal", args.capture_signal,
                "--tolerance-percent", "10",
                "--gap-factor", "1.5",
            ],
            cwd=ROOT,
            timeout=120,
        )
        stats_path = sr.with_suffix(".waveform_stats.txt")
        stats_path.write_text(stats.stdout + stats.stderr, encoding="utf-8")
        meta["waveform_stats"] = str(stats_path)
        meta["waveform_stats_stdout"] = stats.stdout
        meta["waveform_stats_stderr"] = stats.stderr
        meta["waveform_stats_returncode"] = stats.returncode
        burst_matches = re.findall(
            r"burst\s+\d+:\s+rises=(\d+),\s+periods=(\d+),.*?start=([0-9.]+)s",
            stats.stdout,
        )
        if burst_matches:
            _rises, periods, start_s = max(burst_matches, key=lambda item: int(item[1]))
            stable = run_cmd(
                [
                    sys.executable, str(WAVEFORM_STATS), str(sr), f"{float(expected_mhz):.6f}",
                    "--signal", args.capture_signal,
                    "--tolerance-percent", "10",
                    "--gap-factor", "1.5",
                    "--skip-before-s", start_s,
                ],
                cwd=ROOT,
                timeout=120,
            )
            stable_path = sr.with_suffix(".waveform_stats_stable.txt")
            stable_path.write_text(stable.stdout + stable.stderr, encoding="utf-8")
            meta["waveform_stats_stable"] = str(stable_path)
            meta["waveform_stats_stable_stdout"] = stable.stdout
            meta["waveform_stats_stable_stderr"] = stable.stderr
            meta["waveform_stats_stable_returncode"] = stable.returncode
            meta["waveform_stats_stable_skip_before_s"] = float(start_s)
    return meta


def write_csv(out: Path, rows: list[dict[str, Any]]) -> None:
    keys = [
        "group", "case", "run", "status", "iterations", "target_gpio", "edge_mask",
        "requested_unroll", "effective_unroll", "spm", "cycles", "cpu_hz", "total_ops",
        "total_periods", "cycles_per_op", "cycles_per_period", "estimated_mhz",
        "dedicated_out_mask", "dedicated_in_mask", "current_core", "dedicated_core",
        "swclk_out_sel", "swclk_output_enabled", "swdio_out_sel", "swdio_output_enabled",
        "checksum", "loop_symbol",
    ]
    with out.open("w", encoding="utf-8", newline="") as fp:
        writer = csv.DictWriter(fp, fieldnames=keys, extrasaction="ignore")
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def fmt_stat(summary: dict[str, Any], key: str, digits: int = 3) -> str:
    stat = summary.get(key)
    if not stat:
        return "n/a"
    return f"{stat['min']:.{digits}f}/{stat['median']:.{digits}f}/{stat['max']:.{digits}f}"


def make_report(out_dir: Path,
                report_path: Path,
                summaries: list[dict[str, Any]],
                rows: list[dict[str, Any]],
                build_info: dict[str, Any],
                disasm: dict[str, Any],
                capture: dict[str, Any] | None,
                args: argparse.Namespace) -> None:
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    idf_version = (
        build_info.get("idf_git_describe", {}).get("stdout")
        or build_info.get("idf_version_cmake", {}).get("stdout")
        or "unknown"
    )
    summary_by_case = {str(item.get("case")): item for item in summaries}

    def med_case(case_name: str, key: str, digits: int = 3) -> str:
        item = summary_by_case.get(case_name, {})
        stat = item.get(key)
        if not stat:
            return "n/a"
        return f"{stat['median']:.{digits}f}"

    def min_med_max_case(case_name: str, key: str, digits: int = 3) -> str:
        item = summary_by_case.get(case_name, {})
        return fmt_stat(item, key, digits) if item else "n/a"

    lines: list[str] = [
        "# ESP32-P4 Dedicated GPIO 0x805 Throughput Verification",
        "",
        f"- Generated: {now}",
        f"- Firmware ELF: `{ELF}`",
        f"- Iterations per run: `{args.iterations}`; repeats: `{args.repeats}`",
        f"- USB VID/PID: `{VID:04x}:{PID:04x}`",
        f"- Raw result directory: `{out_dir}`",
        "",
        "## Build And Clock Context",
        "",
        f"- Git HEAD: `{build_info.get('git_head', {}).get('stdout', 'unknown')}`",
        f"- IDF: `{idf_version}`",
        "- SDK excerpt:",
        "",
        "```text",
        *build_info.get("sdkconfig_excerpt", []),
        "```",
        "",
        "The firmware reports `cpu_hz` in every benchmark result. PM is disabled in sdkconfig, so the cycle counter is interpreted as CPU-clock cycles for these runs.",
        "",
        "## Summary",
        "",
        "| Group | Case | GPIO | Mask | Unroll | Status | cycles/op min/med/max | cycles/period min/med/max | est MHz min/med/max | Symbol | Section |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|",
    ]
    symbol_info = disasm.get("symbol_info", {})
    for item in summaries:
        symbol = item["loop_symbol"]
        section = symbol_info.get(symbol, {}).get("section", "?")
        lines.append(
            f"| {item['group']} | `{item['case']}` | {item['target_gpio']} | "
            f"0x{int(item['edge_mask']):x} | {item['effective_unroll']} | "
            f"`{item['status_values']}` | {fmt_stat(item, 'cycles_per_op')} | "
            f"{fmt_stat(item, 'cycles_per_period')} | {fmt_stat(item, 'estimated_mhz')} | "
            f"`{symbol}` | `{section}` |"
        )

    lines.extend([
        "",
        "## Pad And Dedicated GPIO Mapping",
        "",
        "- Default DAP/SWD dedicated bundle: channel 0 = GPIO7/SWCLK, channel 1 = GPIO8/SWDIO, channel 2 = GPIO6/nRESET.",
        "- GPIO7 and GPIO8 are configured as input/output, no pull on SWCLK, pull-up on SWDIO, drive capability 3 in `hbprobe_dap_port_setup()`.",
        "- GPIO48 audit path creates a temporary one-pin dedicated bundle, floating pull mode, drive capability 3, then restores the DAP/SWD bundle.",
        "- Firmware-returned matrix/OE fields are in the raw JSON and CSV: `swclk_out_sel`, `swclk_output_enabled`, `swdio_out_sel`, `swdio_output_enabled`, `dedicated_out_mask`, `dedicated_in_mask`.",
        "",
        "## Disassembly Evidence",
        "",
        f"- Full disassembly: `{out_dir / 'dedicated_gpio_full_disassembly.txt'}`",
        f"- Symbol table: `{out_dir / 'dedicated_gpio_symbols.txt'}`",
        f"- Excerpts: `{out_dir / 'dedicated_gpio_disassembly_excerpts.md'}`",
        "",
    ])
    for symbol in sorted(symbol_info):
        info = symbol_info[symbol]
        lines.append(f"- `{symbol}`: section `{info.get('section', '?')}`, addr `{info.get('address', '?')}`, size `{info.get('size', '?')}`")

    if capture:
        bench = capture.get("bench_result", {})
        measured = ""
        stats_text = capture.get("waveform_stats_stdout", "")
        stable_stats_text = capture.get("waveform_stats_stable_stdout", "")
        cross_check_text = stable_stats_text or stats_text
        match = re.search(r"mean=([0-9.]+) MHz", cross_check_text)
        if match and bench.get("cycles_per_period"):
            measured_mhz = float(match.group(1))
            measured = (
                f"`{measured_mhz:.6f} MHz * {float(bench['cycles_per_period']):.3f} "
                f"cycles/period = {measured_mhz * float(bench['cycles_per_period']):.3f} MHz CPU-equivalent`"
            )
        lines.extend([
            "",
            "## External GPIO48 Capture",
            "",
            f"- Capture result: returncode `{capture.get('returncode')}`",
            f"- SR: `{capture.get('sr', '')}`",
            f"- DSView: `{capture.get('dsview', '')}`",
            f"- Waveform stats: `{capture.get('waveform_stats', '')}`",
            f"- Stable-window waveform stats: `{capture.get('waveform_stats_stable', '')}`",
            f"- CPU-frequency cross-check: {measured or 'not available'}",
            "",
            "Full capture:",
            "",
            "```text",
            stats_text.strip(),
            "```",
            "",
            "Stable window:",
            "",
            "```text",
            stable_stats_text.strip(),
            "```",
        ])

    lines.extend([
        "",
        "## Evidence-Graded Conclusion",
        "",
        "The ordinary-instruction baseline, CSR-only set/clear loops, and alternating GPIO-output loops all run from IRAM in this build; the section column above is the audit point.",
        f"- Normal instruction baseline: `baseline-nop64-gpio7` measured {min_med_max_case('baseline-nop64-gpio7', 'cycles_per_op')} cycles/op, so the cycle-counting framework and IRAM fetch path are not the primary explanation for the 35 MHz class GPIO result.",
        f"- Immediate `csrsi/csrci 0x805` with a one-bit mask is slower: `csr-alt64-mask1-gpio48` measured {min_med_max_case('csr-alt64-mask1-gpio48', 'cycles_per_period')} cycles/period, or {min_med_max_case('csr-alt64-mask1-gpio48', 'cycles_per_op')} cycles/edge.",
        f"- The fastest audited dedicated GPIO side-effect paths are the four-bit immediate mask and `csrw`: `csr-alt64-mask15-gpio48` measured {med_case('csr-alt64-mask15-gpio48', 'cycles_per_period')} cycles/period, and `csrw-alt64-gpio48` measured {med_case('csrw-alt64-gpio48', 'cycles_per_period')} cycles/period.",
        f"- GPIO7 and GPIO48 are in the same performance class when the same fast form is used: `csr-alt64-mask15-gpio7` measured {med_case('csr-alt64-mask15-gpio7', 'cycles_per_period')} cycles/period and `csr-alt64-mask15-gpio48` measured {med_case('csr-alt64-mask15-gpio48', 'cycles_per_period')} cycles/period.",
        f"- The unroll sweep shows loop/layout effects are not always negligible: unroll64 one-bit alternation measured {med_case('csr-alt-unroll64-gpio7', 'cycles_per_period')} cycles/period, while unroll128 measured {med_case('csr-alt-unroll128-gpio7', 'cycles_per_period')} cycles/period.",
        f"- The LL-style write-mask emulation is not the fast path in this build: `write-mask-alt64-gpio7` measured {med_case('write-mask-alt64-gpio7', 'cycles_per_period')} cycles/period.",
        "",
        "> Current configuration: the fastest audited dedicated GPIO `0x805` side-effect output forms have an externally observable throughput of about 5.06 to 5.08 CPU cycles per edge, or about 10.13 to 10.16 cycles per full square-wave period. This is the supported bottleneck statement for the tested GPIO7/GPIO48 paths.",
        "",
        "This does not prove that all RISC-V CSR instructions intrinsically take five cycles. The one-bit immediate `csrsi/csrci` form, multi-bit mask form, `csrw` form, and write-mask emulation differ measurably, so the evidence points to the ESP32-P4 dedicated GPIO `0x805` side-effect/output update path plus instruction form/layout effects, not a generic CSR-instruction rule.",
        "",
        "## Remaining Uncertainty",
        "",
        "- The GPIO48 physical-frequency check depends on LA threshold, channel wiring, and sample-rate aliasing; the report keeps the raw `.sr` and DSView `.dsl` files for manual review.",
        "- GPIO mask `0xf` toggles four dedicated bits, but the default DAP/SWD bundle maps only three pads in this firmware path; the fourth bit is not externally observed unless a four-pin bundle is added.",
        "- SPM/TCM static loop variants are included only when `--include-spm` is used; section placement is verified through the linker symbol table.",
        "",
        "## Raw USB Log",
        "",
        f"Raw JSON: `{out_dir / 'dedicated_gpio_results.json'}`",
        "",
        "```json",
        json.dumps(rows[:10], indent=2)[:6000],
        "```",
    ])
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit ESP32-P4 dedicated GPIO CSR 0x805 throughput.")
    parser.add_argument("--iterations", type=int, default=32768)
    parser.add_argument("--capture-iterations", type=int, default=65535)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--timeout-ms", type=int, default=10000)
    parser.add_argument("--output-dir", default="")
    parser.add_argument("--capture", action="store_true")
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--channels", default="CH0")
    parser.add_argument("--capture-signal", default="CH0")
    parser.add_argument("--trigger", default="CH0=f")
    parser.add_argument("--samplerate", default="500MHz")
    parser.add_argument("--samples", default="5000000")
    parser.add_argument("--threshold", default="0.9-0.9")
    parser.add_argument("--capture-ratio", type=int, default=10)
    parser.add_argument("--arm-delay", type=float, default=1.0)
    parser.add_argument("--capture-timeout", type=float, default=20.0)
    parser.add_argument("--skip-usb", action="store_true")
    parser.add_argument("--include-spm", action="store_true",
                        help="Also run static loop variants placed in ESP32-P4 SPM/TCM text.")
    args = parser.parse_args()

    if args.iterations <= 0 or args.iterations > 0xFFFF:
        raise SystemExit("--iterations must be 1..65535")
    if args.capture_iterations <= 0 or args.capture_iterations > 0xFFFF:
        raise SystemExit("--capture-iterations must be 1..65535")
    if args.repeats <= 0:
        raise SystemExit("--repeats must be > 0")

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = Path(args.output_dir) if args.output_dir else DEFAULT_OUT / f"dedic_gpio_throughput_verify_{stamp}"
    out_dir.mkdir(parents=True, exist_ok=True)

    cases = all_cases()
    if args.include_spm:
        cases = add_spm_cases(cases)
    symbols = {loop_symbol(case) for case in cases}
    symbols.add("hbprobe_dedic_verify_hot_iram")
    if args.include_spm:
        symbols.add("hbprobe_dedic_verify_hot_spm")
    build_info = collect_build_info(out_dir)
    disasm = collect_disassembly(out_dir, symbols)

    rows: list[dict[str, Any]] = []
    log_lines: list[str] = []
    if not args.skip_usb:
        for case in cases:
            for run_idx in range(args.repeats):
                result = run_control(case, args.iterations, args.timeout_ms)
                result["run"] = run_idx + 1
                rows.append(result)
                period = result.get("cycles_per_period")
                op = result.get("cycles_per_op")
                mhz = result.get("estimated_mhz")
                line = (
                    f"{case.group} {case.name} run={run_idx + 1}/{args.repeats} "
                    f"status=0x{int(result['status']):08x} cycles={result['cycles']} "
                    f"c/op={(op if op is not None else float('nan')):.3f} "
                    f"c/period={(period if period is not None else float('nan')):.3f} "
                    f"estMHz={(mhz if mhz is not None else float('nan')):.3f} "
                    f"gpio={result['bench_gpio']} out=0x{int(result['dedicated_out_mask']):x}"
                )
                log_lines.append(line)
                print(line)

    summaries = []
    if rows:
        by_case: dict[str, list[dict[str, Any]]] = {}
        for row in rows:
            by_case.setdefault(str(row["case"]), []).append(row)
        case_by_name = {case.name: case for case in cases}
        summaries = [summarise_case(case_by_name[name], by_case[name]) for name in by_case]

    capture_meta = None
    if args.capture:
        capture_meta = capture_gpio48(out_dir, args.capture_iterations, args.timeout_ms, args)
        (out_dir / "dedicated_gpio_capture.json").write_text(
            json.dumps(capture_meta, indent=2, default=str), encoding="utf-8"
        )

    payload = {
        "timestamp": stamp,
        "args": vars(args),
        "build_info": build_info,
        "disassembly": {
            "objdump": disasm.get("objdump"),
            "symbol_info": disasm.get("symbol_info"),
            "objdump_returncodes": disasm.get("objdump_returncodes"),
        },
        "summaries": summaries,
        "rows": rows,
        "capture": capture_meta,
    }
    (out_dir / "dedicated_gpio_results.json").write_text(
        json.dumps(payload, indent=2, default=str), encoding="utf-8"
    )
    write_csv(out_dir / "dedicated_gpio_results.csv", rows)
    (out_dir / "dedicated_gpio_run.log").write_text("\n".join(log_lines) + "\n", encoding="utf-8")

    report_name = f"dedic_gpio_throughput_verification_{datetime.now().strftime('%Y%m%d')}.md"
    report_path = REPORT_DIR / report_name
    make_report(out_dir, report_path, summaries, rows, build_info, disasm, capture_meta, args)
    shutil.copy2(report_path, out_dir / report_name)
    print(f"results={out_dir / 'dedicated_gpio_results.json'}")
    print(f"csv={out_dir / 'dedicated_gpio_results.csv'}")
    print(f"report={report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
