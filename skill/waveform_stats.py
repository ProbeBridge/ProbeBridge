#!/usr/bin/env python3
"""Check whether a sampled digital waveform is continuous at an expected clock.

Input CSV format is auto-detected from the first row. The first column whose
name contains "time" is used as the timestamp; seconds/ns/us/ms units are
detected from the header. Sigrok `.sr` files are converted through `sigrok-cli`
with time output enabled.

Example:
    python waveform_stats.py capture.csv 80
"""

from __future__ import annotations

import argparse
import csv
import io
import math
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator, Optional, TextIO, Tuple


def clean(text: str) -> str:
    return (text or "").strip().strip('"`')


def parse_level(text: str) -> int:
    value = clean(text).lower()
    if value in ("1", "true", "high", "h"):
        return 1
    if value in ("0", "false", "low", "l"):
        return 0
    return 1 if float(value) >= 0.5 else 0


def find_columns(header: list[str], signal: Optional[str]) -> Tuple[int, int]:
    names = [clean(x).lower() for x in header]
    time_idx = next((i for i, name in enumerate(names) if "time" in name), None)
    if time_idx is None:
        raise ValueError("time column not found")
    value_idx = None
    if signal:
        wanted = clean(signal).lower()
        value_idx = next((i for i, name in enumerate(names) if i != time_idx and name == wanted), None)
        if value_idx is None:
            value_idx = next((i for i, name in enumerate(names) if i != time_idx and wanted in name), None)
        if value_idx is None:
            raise ValueError(f"signal column not found: {signal}")
    else:
        value_idx = next((i for i in range(len(names)) if i != time_idx), None)
    if value_idx is None:
        raise ValueError("signal column not found")
    return time_idx, value_idx


def open_capture_csv(path: Path) -> TextIO:
    if path.suffix.lower() == ".sr":
        cp = subprocess.run(
            ["sigrok-cli", "-i", str(path), "-O", "csv:time=true:label=channel"],
            capture_output=True,
            text=True,
            check=True,
        )
        return io.StringIO(cp.stdout)
    return path.open("r", encoding="utf-8-sig", newline="")


def time_scale(header_name: str, path: Path) -> float:
    name = clean(header_name).lower()
    if "ns" in name or path.suffix.lower() == ".sr":
        return 1e-9
    if "us" in name:
        return 1e-6
    if "ms" in name:
        return 1e-3
    return 1.0


def sample_iter(path: Path, signal: Optional[str]) -> Iterator[Tuple[float, int]]:
    with open_capture_csv(path) as f:
        reader = csv.reader(f)
        header = None
        for row in reader:
            if not row:
                continue
            if clean(row[0]).startswith(";"):
                continue
            header = row
            break
        if not header:
            raise ValueError("empty CSV")
        time_idx, value_idx = find_columns(header, signal)
        scale = time_scale(header[time_idx], path)

        pending_t: Optional[float] = None
        pending_v: Optional[int] = None
        last_yield_t: Optional[float] = None
        last_yield_v: Optional[int] = None

        for row in reader:
            if len(row) <= max(time_idx, value_idx):
                continue
            try:
                t = float(clean(row[time_idx])) * scale
                v = parse_level(row[value_idx])
            except ValueError:
                continue

            if pending_t is None:
                pending_t, pending_v = t, v
                continue

            if t == pending_t:
                pending_v = v
                continue

            if t < pending_t:
                continue

            if last_yield_t is None or pending_v != last_yield_v:
                yield pending_t, pending_v
                last_yield_t, last_yield_v = pending_t, pending_v

            pending_t, pending_v = t, v

        if pending_t is not None:
            if last_yield_t is None or pending_v != last_yield_v:
                yield pending_t, pending_v


@dataclass
class RunningStats:
    count: int = 0
    mean: float = 0.0
    m2: float = 0.0
    min_value: float = math.inf
    max_value: float = -math.inf

    def update(self, value: float) -> None:
        self.count += 1
        delta = value - self.mean
        self.mean += delta / self.count
        delta2 = value - self.mean
        self.m2 += delta * delta2
        self.min_value = min(self.min_value, value)
        self.max_value = max(self.max_value, value)

    @property
    def stdev(self) -> float:
        if self.count <= 1:
            return 0.0
        return math.sqrt(self.m2 / self.count)


@dataclass
class CheckResult:
    sample_edges: int
    cycles: int
    bad_cycles: int
    gap_cycles: int
    missing_cycles_est: int
    period_stats: RunningStats
    freq_stats: RunningStats
    duty_stats: RunningStats
    first_bad: Optional[str]
    first_gap: Optional[str]


def check_waveform(path: Path, expected_freq_hz: float, tolerance_percent: float, gap_factor: float,
                   signal: Optional[str]) -> CheckResult:
    expected_period = 1.0 / expected_freq_hz
    min_period = expected_period * (1.0 - tolerance_percent / 100.0)
    max_period = expected_period * (1.0 + tolerance_percent / 100.0)
    gap_period = expected_period * gap_factor

    period_stats = RunningStats()
    freq_stats = RunningStats()
    duty_stats = RunningStats()

    prev_t: Optional[float] = None
    prev_v: Optional[int] = None
    last_rise_t: Optional[float] = None
    high_time = 0.0
    low_time = 0.0

    edges = 0
    cycles = 0
    bad_cycles = 0
    gap_cycles = 0
    missing_cycles_est = 0
    first_bad: Optional[str] = None
    first_gap: Optional[str] = None

    for t, v in sample_iter(path, signal):
        edges += 1
        if prev_t is None:
            prev_t, prev_v = t, v
            continue

        dt = t - prev_t
        if dt > 0 and last_rise_t is not None:
            if prev_v == 1:
                high_time += dt
            else:
                low_time += dt

        if prev_v == 0 and v == 1:
            if last_rise_t is not None:
                period = t - last_rise_t
                if period > 0:
                    freq = 1.0 / period
                    duty = high_time / period
                    cycles += 1
                    period_stats.update(period)
                    freq_stats.update(freq)
                    duty_stats.update(duty)

                    if period < min_period or period > max_period:
                        bad_cycles += 1
                        if first_bad is None:
                            first_bad = (
                                f"cycle={cycles}, t={t:.9f}s, period={period * 1e9:.3f}ns, "
                                f"freq={freq / 1e6:.6f}MHz"
                            )

                    if period > gap_period:
                        gap_cycles += 1
                        missing = max(1, int(round(period / expected_period)) - 1)
                        missing_cycles_est += missing
                        if first_gap is None:
                            first_gap = (
                                f"cycle={cycles}, t={t:.9f}s, period={period * 1e9:.3f}ns, "
                                f"estimated_missing_cycles={missing}"
                            )

            last_rise_t = t
            high_time = 0.0
            low_time = 0.0

        prev_t, prev_v = t, v

    return CheckResult(
        sample_edges=edges,
        cycles=cycles,
        bad_cycles=bad_cycles,
        gap_cycles=gap_cycles,
        missing_cycles_est=missing_cycles_est,
        period_stats=period_stats,
        freq_stats=freq_stats,
        duty_stats=duty_stats,
        first_bad=first_bad,
        first_gap=first_gap,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Check clock waveform continuity from a CSV capture")
    parser.add_argument("capture_file", help="CSV capture file, or sigrok .sr file if sigrok-cli is installed")
    parser.add_argument("expected_mhz", type=float, help="Expected clock frequency in MHz, e.g. 80")
    parser.add_argument("--signal", default=None, help="Signal column/channel name to analyze, e.g. CH3")
    parser.add_argument("--tolerance-percent", type=float, default=5.0, help="Period deviation statistic threshold, default 5%%")
    parser.add_argument("--gap-factor", type=float, default=1.5, help="A period above expected*factor is counted as gap")
    args = parser.parse_args()

    expected_hz = args.expected_mhz * 1_000_000.0
    if expected_hz <= 0:
        raise SystemExit("expected_mhz must be > 0")

    path = Path(args.capture_file)
    result = check_waveform(path, expected_hz, args.tolerance_percent, args.gap_factor, args.signal)
    expected_period_ns = 1e9 / expected_hz

    print("========== Clock Continuity Report ==========")
    print(f"file: {path}")
    if args.signal:
        print(f"signal: {args.signal}")
    print(f"expected: {args.expected_mhz:.6f} MHz, period={expected_period_ns:.3f} ns")
    print(f"deviation threshold: +/-{args.tolerance_percent:.3f}%, gap threshold: {expected_period_ns * args.gap_factor:.3f} ns")
    print(f"edges processed: {result.sample_edges}")
    print(f"cycles measured: {result.cycles}")

    if result.cycles == 0:
        print("RESULT: FAIL (no complete rising-edge period measured)")
        return 1

    print("")
    print("[frequency]")
    print(
        f"mean={result.freq_stats.mean / 1e6:.6f} MHz, "
        f"min={result.freq_stats.min_value / 1e6:.6f} MHz, "
        f"max={result.freq_stats.max_value / 1e6:.6f} MHz, "
        f"stdev={result.freq_stats.stdev / 1e6:.6f} MHz"
    )
    print("")
    print("[period]")
    print(
        f"mean={result.period_stats.mean * 1e9:.3f} ns, "
        f"min={result.period_stats.min_value * 1e9:.3f} ns, "
        f"max={result.period_stats.max_value * 1e9:.3f} ns, "
        f"stdev={result.period_stats.stdev * 1e9:.3f} ns"
    )
    print("")
    print("[duty]")
    print(
        f"mean={result.duty_stats.mean * 100:.3f}%, "
        f"min={result.duty_stats.min_value * 100:.3f}%, "
        f"max={result.duty_stats.max_value * 100:.3f}%"
    )
    print("")
    print("[continuity]")
    print(f"cycles outside deviation threshold: {result.bad_cycles}")
    print(f"gap cycles: {result.gap_cycles}")
    print(f"estimated missing cycles: {result.missing_cycles_est}")
    if result.first_bad:
        print(f"first deviation: {result.first_bad}")
    if result.first_gap:
        print(f"first gap: {result.first_gap}")

    if result.gap_cycles == 0:
        print("RESULT: PASS (continuous, no gap detected)")
        return 0

    print("RESULT: FAIL (gap detected)")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
