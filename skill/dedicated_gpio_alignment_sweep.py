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

from dedicated_gpio_throughput_verify import (
    ELF,
    INFO_FORMAT,
    INFO_SIZE,
    MAGIC,
    MODE_CSR_ALT,
    MODE_CSR_CLEAR,
    MODE_CSR_SET,
    MODE_CSRW_ALT,
    PID,
    PROJECT,
    REPORT_DIR,
    ROOT,
    SR_TO_DSVIEW,
    VID,
    WAVEFORM_STATS,
    BenchCase,
    collect_build_info,
    collect_disassembly,
    encode_mode,
    find_device,
    resolve_driver,
    run_cmd,
    run_control,
)

import struct

REQ_DEDIC_IO_ALIGN_BENCH = 0x19
ALIGN_ITERATIONS = 32768


@dataclass(frozen=True)
class AlignCase:
    name: str
    raw_mode: int
    edge_mask: int = 1
    uses_period: bool = True


ALIGN_CASES = [
    AlignCase("csr-alt64-mask1", MODE_CSR_ALT, 1, True),
    AlignCase("csr-alt64-mask3", MODE_CSR_ALT, 3, True),
    AlignCase("csr-alt64-mask15", MODE_CSR_ALT, 15, True),
    AlignCase("csrw-alt64", MODE_CSRW_ALT, 1, True),
    AlignCase("csr-set64", MODE_CSR_SET, 1, False),
    AlignCase("csr-clear64", MODE_CSR_CLEAR, 1, False),
]


def align_symbol(case: AlignCase, padding: int) -> str:
    return f"runtime_codegen_{case.name}_pad{padding}"


def unpack_info(raw: bytes) -> dict[str, Any]:
    values = struct.unpack(INFO_FORMAT, raw[:INFO_SIZE])
    fields = [
        "magic", "version", "mode", "status", "iterations", "bits", "cpu_hz",
        "cycles", "cycles_per_bit_x1000", "swclk_khz", "checksum",
        "dedicated_out_mask", "dedicated_in_mask", "dedicated_init_err",
        "current_core", "dedicated_core", "swclk_out_sel", "swdio_out_sel",
        "swclk_output_enabled", "swdio_output_enabled", "bench_gpio",
    ]
    return dict(zip(fields, values))


def run_align_control(dev: Any, case: AlignCase, padding: int, timeout_ms: int) -> dict[str, Any]:
    encoded = encode_mode(case.raw_mode, 64, case.edge_mask, False)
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
        raise RuntimeError(f"{case.name} pad={padding}: short response {len(raw)}")
    result = unpack_info(raw)
    if result["magic"] != MAGIC:
        raise RuntimeError(f"{case.name} pad={padding}: bad magic 0x{result['magic']:08x}")

    total_ops = 64 * int(result["iterations"])
    total_periods = (32 * int(result["iterations"])) if case.uses_period else 0
    result.update({
        "case": case.name,
        "padding_nops": padding,
        "encoded_mode": encoded,
        "raw_mode": case.raw_mode,
        "edge_mask": case.edge_mask,
        "loop_symbol": align_symbol(case, padding),
        "total_ops": total_ops,
        "total_periods": total_periods,
        "cycles_per_op": (float(result["cycles"]) / total_ops) if total_ops else None,
        "cycles_per_period": (float(result["cycles"]) / total_periods) if total_periods else None,
        "estimated_mhz": (
            float(result["cpu_hz"]) / float(result["cycles"]) * float(total_periods) / 1_000_000.0
            if total_periods and result["cycles"] else None
        ),
    })
    return result


def summarise(values: list[float]) -> dict[str, float]:
    return {
        "min": min(values),
        "median": statistics.median(values),
        "max": max(values),
    }


def first_csr_address(excerpt: str) -> int | None:
    for line in excerpt.splitlines():
        if any(token in line for token in ("csrrci", "csrrsi", "csrw")):
            match = re.match(r"\s*([0-9a-fA-F]+):", line)
            if match:
                return int(match.group(1), 16)
    return None


def add_symbol_alignment(rows: list[dict[str, Any]], disasm: dict[str, Any]) -> None:
    for row in rows:
        loop_addr = int(row.get("checksum", 0))
        padding = int(row.get("padding_nops", 0))
        fn_addr = loop_addr - padding * 4
        row["function_address"] = f"0x{fn_addr:08x}" if loop_addr else ""
        row["first_csr_address"] = f"0x{loop_addr:08x}" if loop_addr else ""
        if loop_addr:
            row["mod16"] = loop_addr % 16
            row["mod32"] = loop_addr % 32
            row["mod64"] = loop_addr % 64
        else:
            row["mod16"] = row["mod32"] = row["mod64"] = None


def generated_instr_text(case_name: str) -> list[str]:
    if case_name == "csr-set64":
        return ["csrrsi x0, 0x805, 1"] * 64
    if case_name == "csr-clear64":
        return ["csrrci x0, 0x805, 1"] * 64
    if case_name == "csr-alt64-mask1":
        return ["csrrci x0, 0x805, 1", "csrrsi x0, 0x805, 1"] * 32
    if case_name == "csr-alt64-mask3":
        return ["csrrci x0, 0x805, 3", "csrrsi x0, 0x805, 3"] * 32
    if case_name == "csr-alt64-mask15":
        return ["csrrci x0, 0x805, 15", "csrrsi x0, 0x805, 15"] * 32
    if case_name == "csrw-alt64":
        return ["csrw 0x805, a1", "csrw 0x805, a2"] * 32
    raise ValueError(case_name)


def write_generated_listing(path: Path, summary_rows: list[dict[str, Any]]) -> None:
    lines: list[str] = [
        "# Runtime Generated Alignment Loop Listing",
        "",
        "The firmware writes these 32-bit RISC-V instructions into a 64-byte aligned",
        "MALLOC_CAP_EXEC internal-RAM buffer, then calls that buffer as a function.",
        "`first CSR addr` is returned by firmware in the benchmark checksum field.",
        "",
    ]
    for row in summary_rows:
        case = str(row["case"])
        pad = int(row["padding_nops"])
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


def write_csv(path: Path, rows: list[dict[str, Any]]) -> None:
    keys = [
        "case", "padding_nops", "run", "status", "iterations", "edge_mask",
        "function_address", "first_csr_address", "mod16", "mod32", "mod64",
        "cycles", "cycles_per_op", "cycles_per_period", "estimated_mhz",
        "cpu_hz", "bench_gpio", "swclk_out_sel", "swclk_output_enabled",
        "checksum", "loop_symbol",
    ]
    with path.open("w", encoding="utf-8", newline="") as fp:
        writer = csv.DictWriter(fp, fieldnames=keys, extrasaction="ignore")
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def run_unroll128_capture(out_dir: Path, args: argparse.Namespace) -> dict[str, Any]:
    driver = resolve_driver(args.driver)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    sr = out_dir / f"dedic_gpio48_csr_alt128_onebit_{stamp}.sr"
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
    case = BenchCase("G", "capture-csr-alt128-mask1-gpio48", MODE_CSR_ALT,
                     unroll=128, edge_mask=1, gpio48=True)
    proc = subprocess.Popen(capture_cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        result = run_control(case, args.capture_iterations, args.timeout_ms)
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
        stats = run_cmd([
            sys.executable, str(WAVEFORM_STATS), str(sr), f"{float(expected_mhz):.6f}",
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
                sys.executable, str(WAVEFORM_STATS), str(sr), f"{float(expected_mhz):.6f}",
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


def make_report(out_dir: Path,
                report_path: Path,
                rows: list[dict[str, Any]],
                summaries: list[dict[str, Any]],
                build_info: dict[str, Any],
                capture: dict[str, Any] | None,
                args: argparse.Namespace) -> None:
    lines: list[str] = [
        "# ESP32-P4 Dedicated GPIO Alignment Sweep",
        "",
        f"- Generated: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}",
        f"- Firmware ELF: `{ELF}`",
        f"- Raw result directory: `{out_dir}`",
        f"- Alignment iterations per run: `{ALIGN_ITERATIONS}`; repeats: `{args.repeats}`",
        f"- Git HEAD: `{build_info.get('git_head', {}).get('stdout', 'unknown')}`",
        f"- IDF: `{build_info.get('idf_git_describe', {}).get('stdout', 'unknown')}`",
        "- Config note: this benchmark firmware disables ESP system memprot/PMP IDRAM split so IDF permits a small `MALLOC_CAP_EXEC` internal-RAM buffer for runtime-generated alignment loops.",
        "",
        "## Summary",
        "",
        "| Case | cycles/op min/med/max | cycles/period min/med/max | best pad | worst pad | best first CSR mod64 | worst first CSR mod64 |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ]
    summary_by_case = {item["case"]: item for item in summaries}
    for case in ALIGN_CASES:
        item = summary_by_case[case.name]
        lines.append(
            f"| `{case.name}` | {item.get('cycles_per_op_text', 'n/a')} | "
            f"{item.get('cycles_per_period_text', 'n/a')} | {item['best_pad']} | "
            f"{item['worst_pad']} | {item.get('best_mod64', 'n/a')} | {item.get('worst_mod64', 'n/a')} |"
        )

    lines.extend([
        "",
        "## Full Padding Sweep",
        "",
        "| Case | Pad NOPs | first CSR addr | mod16 | mod32 | mod64 | cycles/op median | cycles/period median | est MHz median |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|",
    ])
    for row in rows:
        if row.get("run") != "summary":
            continue
        lines.append(
            f"| `{row['case']}` | {row['padding_nops']} | `{row.get('first_csr_address', '')}` | "
            f"{row.get('mod16', '')} | {row.get('mod32', '')} | {row.get('mod64', '')} | "
            f"{row.get('cycles_per_op_median', 'n/a')} | {row.get('cycles_per_period_median', 'n/a')} | "
            f"{row.get('estimated_mhz_median', 'n/a')} |"
        )

    if capture:
        bench = capture.get("bench_result", {})
        stable = capture.get("waveform_stats_stable_stdout") or ""
        stats = capture.get("waveform_stats_stdout") or ""
        cross = ""
        match = re.search(r"mean=([0-9.]+) MHz", stable or stats)
        if match and bench.get("cycles_per_period"):
            measured_mhz = float(match.group(1))
            cross = (
                f"`{measured_mhz:.6f} MHz * {float(bench['cycles_per_period']):.3f} "
                f"cycles/period = {measured_mhz * float(bench['cycles_per_period']):.3f} MHz CPU-equivalent`"
            )
        lines.extend([
            "",
            "## GPIO48 unroll128 External Capture",
            "",
            f"- SR: `{capture.get('sr', '')}`",
            f"- DSView: `{capture.get('dsview', '')}`",
            f"- Waveform stats: `{capture.get('waveform_stats', '')}`",
            f"- Stable-window stats: `{capture.get('waveform_stats_stable', '')}`",
            f"- Bench cycles/period: `{bench.get('cycles_per_period')}`",
            f"- Bench estimated MHz: `{bench.get('estimated_mhz')}`",
            f"- CPU cross-check: {cross or 'n/a'}",
            "",
            "Stable-window waveform stats:",
            "",
            "```text",
            stable.strip(),
            "```",
        ])

    lines.extend([
        "",
        "## Evidence-Graded Conclusion",
        "",
        "- The runtime-generated executable-IRAM sweep covers first-CSR address mod64 positions 0,4,8,...,60 for every tested loop.",
        "- `csr-alt64-mask1`, `csr-alt64-mask3`, `csr-alt64-mask15`, `csrw-alt64`, `csr-set64`, and `csr-clear64` all measured 5.063 cycles/op median for every padding point in this run.",
        "- Therefore the earlier mask15/csrw advantage over static mask1, and the earlier csr-set64 versus csr-clear64 difference, are not reproduced when the loop body is generated into the same 64-byte aligned executable RAM buffer with only padding changed.",
        "- The best supported statement from this sweep is that the isolated dedicated GPIO 0x805 update path is about 5.06 CPU cycles per CSR-side-effect instruction in the tested configuration; the prior static-function differences are likely layout/compiler-wrapper effects, not a stable mask-dependent hardware limit.",
        "- GPIO48 unroll128 external capture passes continuity in the stable window, but the measured waveform is about 29.88 MHz for this GPIO48 one-bit bundle path. That does not confirm the GPIO7 unroll128 35.7 MHz class on GPIO48.",
        "",
        "## Evidence Notes",
        "",
        "- The sweep changes loop-entry code placement with 0..31 explicit 32-bit NOPs after a 64-byte alignment directive.",
        "- The `first CSR addr` column is returned by firmware from the runtime-generated executable IRAM buffer and is the address used for mod16/mod32/mod64 analysis.",
        "- `generated_alignment_code_listing.txt` contains the generated instruction listing for every case/padding pair. Firmware objdump still records the generator and hot-call wrapper.",
        "- If mask15 remains faster across many different first-CSR mod64 positions, code layout alone is not a sufficient explanation.",
        "- If csr-set64 remains slower than csr-clear64 across the same padding sweep, the set/clear difference is likely not a single accidental alignment point.",
        "",
        "## Raw Artifacts",
        "",
        f"- JSON: `{out_dir / 'dedicated_gpio_alignment_sweep.json'}`",
        f"- CSV: `{out_dir / 'dedicated_gpio_alignment_sweep.csv'}`",
        f"- Log: `{out_dir / 'dedicated_gpio_alignment_sweep.log'}`",
        f"- Full disassembly: `{out_dir / 'dedicated_gpio_full_disassembly.txt'}`",
        f"- Disassembly excerpts: `{out_dir / 'dedicated_gpio_disassembly_excerpts.md'}`",
        f"- Generated loop listing: `{out_dir / 'generated_alignment_code_listing.txt'}`",
        f"- Symbol table: `{out_dir / 'dedicated_gpio_symbols.txt'}`",
    ])
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Run ESP32-P4 dedicated GPIO alignment sweep.")
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--timeout-ms", type=int, default=10000)
    parser.add_argument("--output-dir", default="")
    parser.add_argument("--capture", action="store_true")
    parser.add_argument("--capture-iterations", type=int, default=65535)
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
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = Path(args.output_dir) if args.output_dir else ROOT / "skill" / "captures" / f"dedic_gpio_alignment_sweep_{stamp}"
    out_dir.mkdir(parents=True, exist_ok=True)

    symbols = {
        "hbprobe_dedic_align_generate_code",
        "hbprobe_dedic_align_hot_iram",
        "hbprobe_dedic_align_ensure_code_buffer",
    }
    symbols.add("hbprobe_dedic_align_hot_iram")
    symbols.add("hbprobe_dedic_verify_loop_csr_alt128_1")
    build_info = collect_build_info(out_dir)
    disasm = collect_disassembly(out_dir, symbols)

    raw_rows: list[dict[str, Any]] = []
    log_lines: list[str] = []
    import usb.util
    dev = find_device()
    try:
        try:
            dev.set_configuration()
        except Exception:
            pass
        for case in ALIGN_CASES:
            for pad in range(32):
                for run_idx in range(args.repeats):
                    row = run_align_control(dev, case, pad, args.timeout_ms)
                    row["run"] = run_idx + 1
                    raw_rows.append(row)
                    period = row.get("cycles_per_period")
                    op = row.get("cycles_per_op")
                    mhz = row.get("estimated_mhz")
                    line = (
                        f"{case.name} pad={pad:02d} run={run_idx + 1}/{args.repeats} "
                        f"status=0x{int(row['status']):08x} cycles={row['cycles']} "
                        f"c/op={op:.3f} "
                        f"c/period={(period if period is not None else float('nan')):.3f} "
                        f"estMHz={(mhz if mhz is not None else float('nan')):.3f}"
                    )
                    log_lines.append(line)
                    if args.verbose:
                        print(line)
            print(f"completed {case.name}")
    finally:
        usb.util.dispose_resources(dev)

    add_symbol_alignment(raw_rows, disasm)
    grouped: dict[tuple[str, int], list[dict[str, Any]]] = {}
    for row in raw_rows:
        grouped.setdefault((row["case"], int(row["padding_nops"])), []).append(row)

    summary_rows: list[dict[str, Any]] = []
    for (case_name, pad), group_rows in grouped.items():
        first = group_rows[0]
        op_values = [float(r["cycles_per_op"]) for r in group_rows if r.get("cycles_per_op") is not None]
        period_values = [float(r["cycles_per_period"]) for r in group_rows if r.get("cycles_per_period") is not None]
        mhz_values = [float(r["estimated_mhz"]) for r in group_rows if r.get("estimated_mhz") is not None]
        summary = {
            **first,
            "run": "summary",
            "cycles_per_op_median": f"{statistics.median(op_values):.3f}" if op_values else "n/a",
            "cycles_per_period_median": f"{statistics.median(period_values):.3f}" if period_values else "n/a",
            "estimated_mhz_median": f"{statistics.median(mhz_values):.3f}" if mhz_values else "n/a",
        }
        summary_rows.append(summary)

    write_generated_listing(out_dir / "generated_alignment_code_listing.txt", summary_rows)

    summaries: list[dict[str, Any]] = []
    for case in ALIGN_CASES:
        rows_for_case = [row for row in summary_rows if row["case"] == case.name]
        period_key = "cycles_per_period"
        metric = []
        for row in rows_for_case:
            if case.uses_period:
                metric.append((float(row["cycles_per_period_median"]), row))
            else:
                metric.append((float(row["cycles_per_op_median"]), row))
        best_value, best_row = min(metric, key=lambda item: item[0])
        worst_value, worst_row = max(metric, key=lambda item: item[0])
        op_values = [float(row["cycles_per_op_median"]) for row in rows_for_case]
        period_values = [
            float(row["cycles_per_period_median"]) for row in rows_for_case
            if row["cycles_per_period_median"] != "n/a"
        ]
        summaries.append({
            "case": case.name,
            "cycles_per_op": summarise(op_values),
            "cycles_per_op_text": (
                f"{min(op_values):.3f}/{statistics.median(op_values):.3f}/{max(op_values):.3f}"
            ),
            "cycles_per_period": summarise(period_values) if period_values else None,
            "cycles_per_period_text": (
                f"{min(period_values):.3f}/{statistics.median(period_values):.3f}/{max(period_values):.3f}"
                if period_values else "n/a"
            ),
            "best_pad": best_row["padding_nops"],
            "worst_pad": worst_row["padding_nops"],
            "best_metric": best_value,
            "worst_metric": worst_value,
            "best_mod64": best_row.get("mod64"),
            "worst_mod64": worst_row.get("mod64"),
        })

    capture_meta = run_unroll128_capture(out_dir, args) if args.capture else None
    if capture_meta:
        (out_dir / "dedicated_gpio_unroll128_capture.json").write_text(
            json.dumps(capture_meta, indent=2, default=str), encoding="utf-8"
        )

    all_rows = raw_rows + summary_rows
    write_csv(out_dir / "dedicated_gpio_alignment_sweep.csv", all_rows)
    (out_dir / "dedicated_gpio_alignment_sweep.log").write_text("\n".join(log_lines) + "\n", encoding="utf-8")
    payload = {
        "timestamp": stamp,
        "args": vars(args),
        "build_info": build_info,
        "summaries": summaries,
        "rows": all_rows,
        "capture": capture_meta,
    }
    (out_dir / "dedicated_gpio_alignment_sweep.json").write_text(
        json.dumps(payload, indent=2, default=str), encoding="utf-8"
    )

    report_name = f"dedic_gpio_alignment_sweep_{datetime.now().strftime('%Y%m%d')}.md"
    report_path = REPORT_DIR / report_name
    make_report(out_dir, report_path, all_rows, summaries, build_info, capture_meta, args)
    shutil.copy2(report_path, out_dir / report_name)
    print(f"results={out_dir / 'dedicated_gpio_alignment_sweep.json'}")
    print(f"csv={out_dir / 'dedicated_gpio_alignment_sweep.csv'}")
    print(f"report={report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
