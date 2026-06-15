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
import configparser
import csv
import math
import re
import zipfile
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


def parse_sr_samplerate(text: str) -> float:
    value = clean(text).lower().replace(" ", "")
    match = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)(hz|khz|mhz|ghz)?", value)
    if not match:
        raise ValueError(f"unsupported .sr samplerate: {text}")
    number = float(match.group(1))
    unit = match.group(2) or "hz"
    scale = {
        "hz": 1.0,
        "khz": 1_000.0,
        "mhz": 1_000_000.0,
        "ghz": 1_000_000_000.0,
    }[unit]
    return number * scale


def parse_sr_metadata(raw: bytes) -> configparser.ConfigParser:
    cfg = configparser.ConfigParser()
    cfg.optionxform = str
    cfg.read_string(raw.decode("utf-8", errors="replace"))
    return cfg


def sr_logic_names(names: list[str]) -> list[str]:
    logic_names = [
        name for name in names
        if re.fullmatch(r"logic-\d+-\d+", name)
    ]
    return sorted(
        logic_names,
        key=lambda name: (int(name.split("-")[1]), int(name.split("-")[2])),
    )


def sr_signal_bit(cfg: configparser.ConfigParser, signal: Optional[str]) -> int:
    dev = cfg["device 1"]
    total = int(dev.get("total probes", "0"))
    probes: list[tuple[int, str]] = []
    for probe_idx in range(1, total + 1):
        name = dev.get(f"probe{probe_idx}")
        if name:
            probes.append((probe_idx - 1, name))

    if not probes:
        raise ValueError(".sr metadata has no named probes")

    if signal:
        wanted = clean(signal).lower()
        for bit, name in probes:
            if clean(name).lower() == wanted:
                return bit
        for bit, name in probes:
            if wanted in clean(name).lower():
                return bit
        raise ValueError(f".sr signal not found: {signal}; available={', '.join(name for _, name in probes)}")

    if len(probes) == 1:
        return probes[0][0]
    raise ValueError("signal is required when .sr has more than one named probe")


def sample_iter_sr_numpy(
    zf: zipfile.ZipFile,
    logic_names: list[str],
    unitsize: int,
    bit_index: int,
    samplerate_hz: float,
) -> Iterator[Tuple[float, int]]:
    import numpy as np

    dtype_by_unitsize = {
        1: np.uint8,
        2: np.dtype("<u2"),
        4: np.dtype("<u4"),
        8: np.dtype("<u8"),
    }
    dtype = dtype_by_unitsize.get(unitsize)
    if dtype is None:
        raise ValueError(f"numpy fast path does not support .sr unitsize {unitsize}")

    sample_base = 0
    prev_level: Optional[int] = None
    mask = 1 << bit_index

    for name in logic_names:
        data = zf.read(name)
        if len(data) % unitsize != 0:
            raise ValueError(f".sr logic chunk {name} is not aligned to unitsize {unitsize}")
        words = np.frombuffer(data, dtype=dtype)
        if len(words) == 0:
            continue

        levels = ((words & mask) != 0).astype(np.uint8, copy=False)
        first_level = int(levels[0])
        if prev_level is None or first_level != prev_level:
            yield sample_base / samplerate_hz, first_level

        change_indices = np.flatnonzero(levels[1:] != levels[:-1]) + 1
        for rel_idx in change_indices:
            yield (sample_base + int(rel_idx)) / samplerate_hz, int(levels[rel_idx])

        prev_level = int(levels[-1])
        sample_base += len(levels)


def sample_iter_sr_legacy(
    zf: zipfile.ZipFile,
    logic_names: list[str],
    unitsize: int,
    bit_index: int,
    samplerate_hz: float,
) -> Iterator[Tuple[float, int]]:
    sample_index = 0
    prev_level: Optional[int] = None
    mask = 1 << bit_index

    for name in logic_names:
        data = zf.read(name)
        if len(data) % unitsize != 0:
            raise ValueError(f".sr logic chunk {name} is not aligned to unitsize {unitsize}")
        for pos in range(0, len(data), unitsize):
            word = int.from_bytes(data[pos:pos + unitsize], "little")
            level = 1 if word & mask else 0
            if prev_level is None or level != prev_level:
                yield sample_index / samplerate_hz, level
            prev_level = level
            sample_index += 1


def sample_iter_sr(path: Path, signal: Optional[str]) -> Iterator[Tuple[float, int]]:
    with zipfile.ZipFile(path, "r") as zf:
        names = zf.namelist()
        if "metadata" not in names:
            raise ValueError("input is not a sigrok srzip session: missing metadata")
        cfg = parse_sr_metadata(zf.read("metadata"))
        if "device 1" not in cfg:
            raise ValueError(".sr metadata is missing [device 1]")

        dev = cfg["device 1"]
        unitsize = int(dev.get("unitsize", "1"))
        samplerate_hz = parse_sr_samplerate(dev.get("samplerate", "1 Hz"))
        bit_index = sr_signal_bit(cfg, signal)
        logic = sr_logic_names(names)
        if not logic:
            raise ValueError("input .sr has no logic data chunks")

        try:
            yield from sample_iter_sr_numpy(zf, logic, unitsize, bit_index, samplerate_hz)
        except ImportError:
            yield from sample_iter_sr_legacy(zf, logic, unitsize, bit_index, samplerate_hz)
        except ValueError as exc:
            if "numpy fast path" not in str(exc):
                raise
            yield from sample_iter_sr_legacy(zf, logic, unitsize, bit_index, samplerate_hz)


def sample_iter(path: Path, signal: Optional[str]) -> Iterator[Tuple[float, int]]:
    if path.suffix.lower() == ".sr":
        yield from sample_iter_sr(path, signal)
        return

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
class ClockBurst:
    index: int
    start_s: float
    last_rise_s: float
    rise_count: int
    period_count: int
    estimated_duration_s: float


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
    burst_count: int
    bursts: list[ClockBurst]
    inter_burst_periods_s: list[float]
    inter_burst_extra_gaps_s: list[float]


def check_waveform(path: Path, expected_freq_hz: float, tolerance_percent: float, gap_factor: float,
                   signal: Optional[str], max_report_items: int,
                   skip_before_s: float = 0.0,
                   skip_after_s: Optional[float] = None) -> CheckResult:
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
    burst_count = 0
    bursts: list[ClockBurst] = []
    inter_burst_periods_s: list[float] = []
    inter_burst_extra_gaps_s: list[float] = []
    burst_start_s: Optional[float] = None
    burst_last_rise_s: Optional[float] = None
    burst_rise_count = 0

    def start_burst(t: float) -> None:
        nonlocal burst_start_s, burst_last_rise_s, burst_rise_count
        burst_start_s = t
        burst_last_rise_s = t
        burst_rise_count = 1

    def extend_burst(t: float) -> None:
        nonlocal burst_last_rise_s, burst_rise_count
        if burst_rise_count == 0:
            start_burst(t)
            return
        burst_last_rise_s = t
        burst_rise_count += 1

    def close_burst() -> None:
        nonlocal burst_start_s, burst_last_rise_s, burst_rise_count, burst_count
        if burst_start_s is None or burst_last_rise_s is None or burst_rise_count == 0:
            return
        burst_count += 1
        if len(bursts) < max_report_items:
            bursts.append(
                ClockBurst(
                    index=burst_count,
                    start_s=burst_start_s,
                    last_rise_s=burst_last_rise_s,
                    rise_count=burst_rise_count,
                    period_count=max(0, burst_rise_count - 1),
                    estimated_duration_s=burst_rise_count * expected_period,
                )
            )
        burst_start_s = None
        burst_last_rise_s = None
        burst_rise_count = 0

    for t, v in sample_iter(path, signal):
        if t < skip_before_s:
            continue
        if skip_after_s is not None and t > skip_after_s:
            break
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
            gap_this_rise = False
            period = 0.0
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
                        gap_this_rise = True
                        gap_cycles += 1
                        missing = max(1, int(round(period / expected_period)) - 1)
                        missing_cycles_est += missing
                        if first_gap is None:
                            first_gap = (
                                f"cycle={cycles}, t={t:.9f}s, period={period * 1e9:.3f}ns, "
                                f"estimated_missing_cycles={missing}"
                            )

            if last_rise_t is None:
                start_burst(t)
            elif gap_this_rise:
                close_burst()
                if len(inter_burst_periods_s) < max_report_items:
                    inter_burst_periods_s.append(period)
                    inter_burst_extra_gaps_s.append(max(0.0, period - expected_period))
                start_burst(t)
            else:
                extend_burst(t)

            last_rise_t = t
            high_time = 0.0
            low_time = 0.0

        prev_t, prev_v = t, v

    close_burst()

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
        burst_count=burst_count,
        bursts=bursts,
        inter_burst_periods_s=inter_burst_periods_s,
        inter_burst_extra_gaps_s=inter_burst_extra_gaps_s,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Check clock waveform continuity from a CSV capture")
    parser.add_argument("capture_file", help="CSV capture file, or sigrok .sr file if sigrok-cli is installed")
    parser.add_argument("expected_mhz", type=float, help="Expected clock frequency in MHz, e.g. 80")
    parser.add_argument("--signal", default=None, help="Signal column/channel name to analyze, e.g. CH3")
    parser.add_argument("--tolerance-percent", type=float, default=5.0, help="Period deviation statistic threshold, default 5%%")
    parser.add_argument("--gap-factor", type=float, default=1.5, help="A period above expected*factor is counted as gap")
    parser.add_argument("--max-report-items", type=int, default=200, help="Maximum burst/gap detail lines to retain")
    parser.add_argument("--skip-before-s", type=float, default=0.0,
                        help="Ignore edges before this absolute capture time in seconds")
    parser.add_argument("--skip-after-s", type=float, default=None,
                        help="Ignore edges after this absolute capture time in seconds")
    args = parser.parse_args()

    expected_hz = args.expected_mhz * 1_000_000.0
    if expected_hz <= 0:
        raise SystemExit("expected_mhz must be > 0")

    path = Path(args.capture_file)
    result = check_waveform(path, expected_hz, args.tolerance_percent, args.gap_factor, args.signal,
                            max(1, args.max_report_items),
                            max(0.0, args.skip_before_s), args.skip_after_s)
    expected_period_ns = 1e9 / expected_hz

    print("========== Clock Continuity Report ==========")
    print(f"file: {path}")
    if args.signal:
        print(f"signal: {args.signal}")
    if args.skip_before_s or args.skip_after_s is not None:
        print(f"window: skip_before_s={args.skip_before_s:.9f}, skip_after_s={args.skip_after_s}")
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
    print("[bursts]")
    print(f"burst count: {result.burst_count}")
    for burst in result.bursts:
        print(
            f"burst {burst.index}: rises={burst.rise_count}, periods={burst.period_count}, "
            f"estimated_duration={burst.estimated_duration_s * 1e6:.3f} us, "
            f"start={burst.start_s:.9f}s, last_rise={burst.last_rise_s:.9f}s"
        )
    if result.burst_count > len(result.bursts):
        print(f"... {result.burst_count - len(result.bursts)} more bursts omitted")

    print("")
    print("[inter-burst gaps]")
    if not result.inter_burst_periods_s:
        print("none")
    else:
        for idx, (period_s, extra_s) in enumerate(
            zip(result.inter_burst_periods_s, result.inter_burst_extra_gaps_s),
            start=1,
        ):
            print(
                f"gap {idx}->{idx + 1}: rise_to_rise={period_s * 1e9:.3f} ns, "
                f"extra_gap={extra_s * 1e9:.3f} ns"
            )
        if result.gap_cycles > len(result.inter_burst_periods_s):
            print(f"... {result.gap_cycles - len(result.inter_burst_periods_s)} more gaps omitted")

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
