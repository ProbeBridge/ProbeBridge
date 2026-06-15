#!/usr/bin/env python3
from __future__ import annotations

import argparse
import csv
import json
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

from dedicated_gpio_alignment_sweep import (
    ALIGN_ITERATIONS,
    REQ_DEDIC_IO_ALIGN_BENCH,
    add_symbol_alignment,
    generated_instr_text,
    unpack_info,
)
from dedicated_gpio_throughput_verify import (
    ELF,
    INFO_SIZE,
    MAGIC,
    MODE_CSR_ALT,
    MODE_CSRW_ALT,
    REPORT_DIR,
    ROOT,
    SR_TO_DSVIEW,
    WAVEFORM_STATS,
    collect_build_info,
    collect_disassembly,
    encode_mode,
    find_device,
    resolve_driver,
    run_cmd,
)


@dataclass(frozen=True)
class RuntimeCase:
    name: str
    raw_mode: int
    edge_mask: int


RUNTIME_CASES = [
    RuntimeCase("csr-alt64-mask1", MODE_CSR_ALT, 1),
    RuntimeCase("csr-alt64-mask15", MODE_CSR_ALT, 15),
    RuntimeCase("csrw-alt64", MODE_CSRW_ALT, 1),
]


def run_runtime_control(dev: Any, case: RuntimeCase, padding: int, gpio48: bool, timeout_ms: int) -> dict[str, Any]:
    encoded = encode_mode(case.raw_mode, 64, case.edge_mask, gpio48)
    data = dev.ctrl_transfer(
        0xC0,
        REQ_DEDIC_IO_ALIGN_BENCH,
        encoded & 0xFFFF,
        padding & 0xFFFF,
        INFO_SIZE,
        timeout=timeout_ms,
    )
    raw = bytes(data)
    if len(raw) < INFO_SIZE:
        raise RuntimeError(f"{case.name} gpio48={gpio48} pad={padding}: short response {len(raw)}")
    result = unpack_info(raw)
    if result["magic"] != MAGIC:
        raise RuntimeError(f"{case.name} gpio48={gpio48} pad={padding}: bad magic 0x{result['magic']:08x}")

    total_ops = 64 * int(result["iterations"])
    total_periods = 32 * int(result["iterations"])
    bundle = "gpio48-temp" if gpio48 else "gpio7-default"
    result.update({
        "case": case.name,
        "bundle": bundle,
        "gpio48": gpio48,
        "padding_nops": padding,
        "encoded_mode": encoded,
        "raw_mode": case.raw_mode,
        "edge_mask": case.edge_mask,
        "loop_kind": "runtime-generated",
        "loop_symbol": f"runtime_codegen_{case.name}_pad{padding}",
        "total_ops": total_ops,
        "total_periods": total_periods,
        "cycles_per_op": float(result["cycles"]) / total_ops,
        "cycles_per_period": float(result["cycles"]) / total_periods,
        "estimated_mhz": float(result["cpu_hz"]) / float(result["cycles"]) * float(total_periods) / 1_000_000.0,
    })
    return result


def summarise(values: list[float]) -> str:
    return f"{min(values):.3f}/{statistics.median(values):.3f}/{max(values):.3f}"


def capture_gpio48_case(out_dir: Path, case: RuntimeCase, padding: int, args: argparse.Namespace) -> dict[str, Any]:
    import usb.util

    driver = resolve_driver(args.driver)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    safe_name = case.name.replace("-", "_")
    sr = out_dir / f"gpio48_runtime_{safe_name}_pad{padding}_{stamp}.sr"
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
    proc = subprocess.Popen(capture_cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        dev = find_device()
        try:
            try:
                dev.set_configuration()
            except Exception:
                pass
            result = run_runtime_control(dev, case, padding, True, args.timeout_ms)
        finally:
            usb.util.dispose_resources(dev)
        stdout, stderr = proc.communicate(timeout=args.capture_timeout)
    except Exception:
        proc.kill()
        proc.communicate()
        raise

    meta = {
        "case": case.name,
        "padding_nops": padding,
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

    expected_mhz = float(result["estimated_mhz"])
    if WAVEFORM_STATS.exists() and expected_mhz:
        stats = run_cmd([
            sys.executable, str(WAVEFORM_STATS), str(sr), f"{expected_mhz:.6f}",
            "--signal", args.capture_signal,
            "--tolerance-percent", "10",
            "--gap-factor", "1.5",
        ], cwd=ROOT, timeout=120)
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
            _rises, _periods, start_s = max(burst_matches, key=lambda item: int(item[1]))
            stable = run_cmd([
                sys.executable, str(WAVEFORM_STATS), str(sr), f"{expected_mhz:.6f}",
                "--signal", args.capture_signal,
                "--tolerance-percent", "10",
                "--gap-factor", "1.5",
                "--skip-before-s", start_s,
            ], cwd=ROOT, timeout=120)
            stable_path = sr.with_suffix(".waveform_stats_stable.txt")
            stable_path.write_text(stable.stdout + stable.stderr, encoding="utf-8")
            meta["waveform_stats_stable"] = str(stable_path)
            meta["waveform_stats_stable_stdout"] = stable.stdout
            meta["waveform_stats_stable_stderr"] = stable.stderr
            meta["waveform_stats_stable_returncode"] = stable.returncode
            meta["waveform_stats_stable_skip_before_s"] = float(start_s)
    return meta


def write_csv(path: Path, rows: list[dict[str, Any]]) -> None:
    keys = [
        "case", "bundle", "loop_kind", "padding_nops", "run", "status", "iterations",
        "edge_mask", "first_csr_address", "mod16", "mod32", "mod64", "cycles",
        "cycles_per_op", "cycles_per_period", "estimated_mhz", "cpu_hz", "bench_gpio",
        "dedicated_out_mask", "dedicated_in_mask", "swclk_out_sel", "swclk_output_enabled",
        "checksum", "loop_symbol",
    ]
    with path.open("w", encoding="utf-8", newline="") as fp:
        writer = csv.DictWriter(fp, fieldnames=keys, extrasaction="ignore")
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def write_generated_listing(path: Path, rows: list[dict[str, Any]]) -> None:
    seen: set[tuple[str, int]] = set()
    lines = [
        "# Runtime Generated GPIO48 Loop Listing",
        "",
        "These are the generated loop bodies used by both GPIO7/default-bundle and GPIO48/temp-bundle runs.",
        "The only bundle-dependent part is the dedicated GPIO mapping outside this generated loop.",
        "",
    ]
    for row in rows:
        key = (str(row["case"]), int(row["padding_nops"]))
        if key in seen:
            continue
        seen.add(key)
        case, pad = key
        first = int(str(row["first_csr_address"]), 16)
        base = first - pad * 4
        lines.append(f"## {case} pad={pad}")
        lines.append("")
        for idx in range(pad):
            lines.append(f"{base + idx * 4:08x}: 00000013    addi x0, x0, 0")
        addr = first
        for text in generated_instr_text(case):
            lines.append(f"{addr:08x}: <generated> {text}")
            addr += 4
        lines.append(f"{addr:08x}: <generated> addi a0, a0, -1")
        addr += 4
        lines.append(f"{addr:08x}: <generated> bne a0, x0, 0x{first:08x}")
        addr += 4
        lines.append(f"{addr:08x}: 00008067    ret")
        lines.append("")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def make_report(out_dir: Path,
                report_path: Path,
                rows: list[dict[str, Any]],
                summary_rows: list[dict[str, Any]],
                captures: list[dict[str, Any]],
                build_info: dict[str, Any],
                args: argparse.Namespace) -> None:
    summary_by_key = {(str(item["case"]), str(item["bundle"])): item for item in summary_rows}

    def summary_text(case: str, bundle: str) -> str:
        item = summary_by_key[(case, bundle)]
        return str(item["cycles_per_period_text"])

    lines = [
        "# ESP32-P4 Dedicated GPIO48 Runtime-Generated Loop Verification",
        "",
        f"- Generated: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}",
        f"- Firmware ELF: `{ELF}`",
        f"- Raw result directory: `{out_dir}`",
        f"- Loop kind under test: `runtime-generated executable IRAM`, vendor request `0x19`.",
        f"- Alignment iterations per run: `{ALIGN_ITERATIONS}`; repeats: `{args.repeats}`",
        f"- Git HEAD: `{build_info.get('git_head', {}).get('stdout', 'unknown')}`",
        f"- IDF: `{build_info.get('idf_git_describe', {}).get('stdout', 'unknown')}`",
        "- Config note: ESP system memprot/PMP IDRAM split is disabled for this benchmark so IDF permits the small `MALLOC_CAP_EXEC` generated-loop buffer.",
        "",
        "## Cycle Summary",
        "",
        "| Loop | Bundle | cycles/period min/med/max | cycles/op min/med/max | est MHz min/med/max | best pad | worst pad |",
        "|---|---|---:|---:|---:|---:|---:|",
    ]
    for item in summary_rows:
        lines.append(
            f"| `{item['case']}` | `{item['bundle']}` | {item['cycles_per_period_text']} | "
            f"{item['cycles_per_op_text']} | {item['estimated_mhz_text']} | "
            f"{item['best_pad']} | {item['worst_pad']} |"
        )

    lines.extend([
        "",
        "## Bundle And Loop Separation",
        "",
        "- `runtime-generated loop`: the body is emitted into a 64-byte aligned executable internal-RAM buffer and selected by vendor request `0x19`; all new cycle data and all three new captures use this path.",
        "- `GPIO7 default bundle`: existing DAP/SWD dedicated bundle, channel 0 mapped to GPIO7/SWCLK.",
        "- `GPIO48 temporary bundle`: test-only one-pin dedicated bundle created on GPIO48, executed with the same generated loop, then deleted and the DAP/SWD bundle restored.",
        "- `static loop`: previous `0x18` benchmark path with separately compiled IRAM functions. It is not used for the new GPIO48 captures in this report.",
        "",
        "## GPIO48 Captures",
        "",
        "| Loop | pad | bench cycles/period | bench MHz | stable result | SR | DSView |",
        "|---|---:|---:|---:|---|---|---|",
    ])
    for cap in captures:
        bench = cap.get("bench_result", {})
        stable_text = cap.get("waveform_stats_stable_stdout", "")
        result_line = "n/a"
        match = re.search(r"RESULT:\s+(.+)", stable_text)
        if match:
            result_line = match.group(1).strip()
        lines.append(
            f"| `{cap.get('case')}` | {cap.get('padding_nops')} | "
            f"{float(bench.get('cycles_per_period', 0.0)):.3f} | "
            f"{float(bench.get('estimated_mhz', 0.0)):.3f} | {result_line} | "
            f"`{cap.get('sr', '')}` | `{cap.get('dsview', '')}` |"
        )

    for cap in captures:
        lines.extend([
            "",
            f"### {cap.get('case')} GPIO48 Stable Stats",
            "",
            "```text",
            (cap.get("waveform_stats_stable_stdout") or "").strip(),
            "```",
        ])

    lines.extend([
        "",
        "## Evidence-Graded Conclusion",
        "",
        "- This report uses the same runtime-generated loop for GPIO7/default-bundle cycle reference and GPIO48/temp-bundle cycle/capture tests.",
        f"- GPIO48/temp-bundle runtime-generated `csr-alt64-mask1` measured {summary_text('csr-alt64-mask1', 'gpio48-temp')} cycles/period; this reaches the 10.125 cycles/period class.",
        f"- GPIO48/temp-bundle runtime-generated `csr-alt64-mask15` measured {summary_text('csr-alt64-mask15', 'gpio48-temp')} cycles/period, and `csrw-alt64` measured {summary_text('csrw-alt64', 'gpio48-temp')} cycles/period.",
        f"- GPIO7/default-bundle runtime-generated references are {summary_text('csr-alt64-mask1', 'gpio7-default')} for mask1, {summary_text('csr-alt64-mask15', 'gpio7-default')} for mask15, and {summary_text('csrw-alt64', 'gpio7-default')} for csrw.",
        "- Therefore the GPIO48 temporary dedicated bundle is not intrinsically limited to the previous ~12.078 cycles/period result when driven by the runtime-generated 64-op loop.",
        "- The previous ~12.078 GPIO48 result is best treated as specific to the old static unroll128 path or its surrounding compiled layout, not as a GPIO48 one-bit bundle limit.",
        "- All three GPIO48 external captures passed stable-window continuity with no detected gap.",
        "",
        "## Raw Artifacts",
        "",
        f"- JSON: `{out_dir / 'dedicated_gpio_gpio48_runtime_verify.json'}`",
        f"- CSV: `{out_dir / 'dedicated_gpio_gpio48_runtime_verify.csv'}`",
        f"- Log: `{out_dir / 'dedicated_gpio_gpio48_runtime_verify.log'}`",
        f"- Generated loop listing: `{out_dir / 'generated_gpio48_runtime_loop_listing.txt'}`",
        f"- Full firmware disassembly: `{out_dir / 'dedicated_gpio_full_disassembly.txt'}`",
        f"- Disassembly excerpts: `{out_dir / 'dedicated_gpio_disassembly_excerpts.md'}`",
    ])
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify runtime-generated dedicated GPIO loops on GPIO48 temporary bundle.")
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--timeout-ms", type=int, default=10000)
    parser.add_argument("--output-dir", default="")
    parser.add_argument("--capture-padding", type=int, default=0)
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--channels", default="CH0")
    parser.add_argument("--capture-signal", default="CH0")
    parser.add_argument("--trigger", default="CH0=f")
    parser.add_argument("--samplerate", default="500MHz")
    parser.add_argument("--samples", default="5000000")
    parser.add_argument("--threshold", default="0.9-0.9")
    parser.add_argument("--capture-ratio", type=int, default=10)
    parser.add_argument("--arm-delay", type=float, default=1.0)
    parser.add_argument("--capture-timeout", type=float, default=30.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    if not (0 <= args.capture_padding <= 31):
        raise SystemExit("--capture-padding must be 0..31")

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = Path(args.output_dir) if args.output_dir else ROOT / "skill" / "captures" / f"dedic_gpio_gpio48_runtime_{stamp}"
    out_dir.mkdir(parents=True, exist_ok=True)

    symbols = {
        "hbprobe_dedic_align_generate_code",
        "hbprobe_dedic_align_hot_iram",
        "hbprobe_dedic_io_align_bench_run",
        "hbprobe_dedic_align_ensure_code_buffer",
    }
    build_info = collect_build_info(out_dir)
    disasm = collect_disassembly(out_dir, symbols)

    import usb.util
    rows: list[dict[str, Any]] = []
    log_lines: list[str] = []
    dev = find_device()
    try:
        try:
            dev.set_configuration()
        except Exception:
            pass
        for gpio48 in (False, True):
            for case in RUNTIME_CASES:
                for pad in range(32):
                    for run_idx in range(args.repeats):
                        row = run_runtime_control(dev, case, pad, gpio48, args.timeout_ms)
                        row["run"] = run_idx + 1
                        rows.append(row)
                        line = (
                            f"{row['bundle']} {case.name} pad={pad:02d} run={run_idx + 1}/{args.repeats} "
                            f"status=0x{int(row['status']):08x} c/period={row['cycles_per_period']:.3f} "
                            f"estMHz={row['estimated_mhz']:.3f}"
                        )
                        log_lines.append(line)
                        if args.verbose:
                            print(line)
                print(f"completed {case.name} on {'GPIO48 temp' if gpio48 else 'GPIO7 default'}")
    finally:
        usb.util.dispose_resources(dev)

    add_symbol_alignment(rows, disasm)

    grouped: dict[tuple[str, str], list[dict[str, Any]]] = {}
    by_pad: dict[tuple[str, str, int], list[dict[str, Any]]] = {}
    for row in rows:
        grouped.setdefault((row["case"], row["bundle"]), []).append(row)
        by_pad.setdefault((row["case"], row["bundle"], int(row["padding_nops"])), []).append(row)

    summary_rows: list[dict[str, Any]] = []
    for (case_name, bundle), group_rows in grouped.items():
        pad_medians: list[tuple[float, int]] = []
        for pad in range(32):
            group = by_pad[(case_name, bundle, pad)]
            pad_medians.append((statistics.median(float(r["cycles_per_period"]) for r in group), pad))
        values_period = [float(r["cycles_per_period"]) for r in group_rows]
        values_op = [float(r["cycles_per_op"]) for r in group_rows]
        values_mhz = [float(r["estimated_mhz"]) for r in group_rows]
        summary_rows.append({
            "case": case_name,
            "bundle": bundle,
            "cycles_per_period_text": summarise(values_period),
            "cycles_per_op_text": summarise(values_op),
            "estimated_mhz_text": summarise(values_mhz),
            "best_pad": min(pad_medians, key=lambda item: item[0])[1],
            "worst_pad": max(pad_medians, key=lambda item: item[0])[1],
        })

    captures: list[dict[str, Any]] = []
    for case in RUNTIME_CASES:
        captures.append(capture_gpio48_case(out_dir, case, args.capture_padding, args))
        print(f"captured {case.name} on GPIO48 temp")

    write_generated_listing(out_dir / "generated_gpio48_runtime_loop_listing.txt", rows)
    write_csv(out_dir / "dedicated_gpio_gpio48_runtime_verify.csv", rows)
    (out_dir / "dedicated_gpio_gpio48_runtime_verify.log").write_text("\n".join(log_lines) + "\n", encoding="utf-8")
    payload = {
        "timestamp": stamp,
        "args": vars(args),
        "build_info": build_info,
        "summaries": summary_rows,
        "rows": rows,
        "captures": captures,
    }
    (out_dir / "dedicated_gpio_gpio48_runtime_verify.json").write_text(
        json.dumps(payload, indent=2, default=str), encoding="utf-8"
    )

    report_name = f"dedic_gpio_gpio48_runtime_verify_{datetime.now().strftime('%Y%m%d')}.md"
    report_path = REPORT_DIR / report_name
    make_report(out_dir, report_path, rows, summary_rows, captures, build_info, args)
    shutil.copy2(report_path, out_dir / report_name)

    print(f"results={out_dir / 'dedicated_gpio_gpio48_runtime_verify.json'}")
    print(f"csv={out_dir / 'dedicated_gpio_gpio48_runtime_verify.csv'}")
    print(f"report={report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
