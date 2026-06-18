#!/usr/bin/env python3
"""Summarize sigrok PWM decoder duty-cycle annotations."""

from __future__ import annotations

import argparse
import csv
import re
import statistics
import subprocess
from pathlib import Path


LINE_RE = re.compile(r"^(\d+)-(\d+)\s+\S+:\s+(.+)$")


def run_pwm_decoder(sr_path: Path, channel: str,
                    annotation: str) -> list[tuple[int, int, str]]:
    cmd = [
        "sigrok-cli",
        "-i",
        str(sr_path),
        "-P",
        f"pwm:data={channel}",
        "-A",
        f"pwm={annotation}",
        "--protocol-decoder-samplenum",
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(
            f"sigrok-cli failed for {channel} {annotation} with code "
            f"{proc.returncode}\n"
            f"stdout:\n{proc.stdout}\n\nstderr:\n{proc.stderr}"
        )
    rows: list[tuple[int, int, str]] = []
    for line in proc.stdout.splitlines():
        m = LINE_RE.match(line.strip())
        if not m:
            continue
        rows.append((int(m.group(1)), int(m.group(2)), m.group(3).strip()))
    return rows


def duty_values(sr_path: Path, channel: str) -> list[tuple[int, int, float]]:
    rows: list[tuple[int, int, float]] = []
    for start, end, text in run_pwm_decoder(sr_path, channel, "duty-cycle"):
        if text.endswith("%"):
            rows.append((start, end, float(text[:-1])))
    return rows


def format_stats(channel: str, rows: list[tuple[int, int, float]]) -> str:
    values = [value for _, _, value in rows]
    if not values:
        return f"{channel}: n=0"
    return (
        f"{channel}: n={len(values)} "
        f"min={min(values):.3f}% "
        f"median={statistics.median(values):.3f}% "
        f"avg={statistics.mean(values):.3f}% "
        f"max={max(values):.3f}%"
    )


def export_channel_csv(sr_path: Path, channel: str, out_dir: Path,
                       prefix: str) -> Path:
    decoded: list[tuple[int, int, str]] = []
    for annotation in ("duty-cycle", "period", "frequency"):
        decoded.extend(run_pwm_decoder(sr_path, channel, annotation))
    grouped: dict[tuple[int, int], dict[str, str]] = {}
    for start, end, text in decoded:
        bucket = grouped.setdefault((start, end), {})
        if text.endswith("%"):
            bucket["duty_pct"] = text[:-1]
        elif text.endswith("Hz"):
            bucket["frequency"] = text
        else:
            bucket["period"] = text

    out_path = out_dir / f"{prefix}_{channel}_pwm_duty.csv"
    with out_path.open("w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow([
            "channel",
            "start_sample",
            "end_sample",
            "duty_pct",
            "period",
            "frequency",
        ])
        for (start, end), values in sorted(grouped.items()):
            writer.writerow([
                channel,
                start,
                end,
                values.get("duty_pct", ""),
                values.get("period", ""),
                values.get("frequency", ""),
            ])
    return out_path


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Run sigrok pwm decoder and summarize duty-cycle annotations."
    )
    parser.add_argument("sr", type=Path, help="Input .sr capture file")
    parser.add_argument(
        "--channels",
        nargs="+",
        required=True,
        help="Sigrok channel names, e.g. CH1 CH3",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=None,
        help="Directory for the small summary report. Default: input capture directory.",
    )
    parser.add_argument(
        "--prefix",
        default=None,
        help="Output filename prefix. Default: input file stem.",
    )
    parser.add_argument(
        "--csv",
        action="store_true",
        help="Also export full per-period CSV files. Disabled by default.",
    )
    args = parser.parse_args()

    sr_path = args.sr
    out_dir = args.output_dir or sr_path.parent
    out_dir.mkdir(parents=True, exist_ok=True)
    prefix = args.prefix or sr_path.stem

    report_lines = [
        f"sr={sr_path}",
        "decoder=sigrok pwm duty-cycle",
    ]
    for channel in args.channels:
        rows = duty_values(sr_path, channel)
        report_lines.append(format_stats(channel, rows))
        if args.csv:
            out_path = export_channel_csv(sr_path, channel, out_dir, prefix)
            report_lines.append(f"{channel}_csv={out_path}")

    report = "\n".join(report_lines) + "\n"
    out_path = out_dir / f"{prefix}_pwm_summary.txt"
    out_path.write_text(report, encoding="utf-8")
    print(report, end="")
    print(f"summary={out_path}")


if __name__ == "__main__":
    main()
