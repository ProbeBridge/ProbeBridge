#!/usr/bin/env python3
from __future__ import annotations

import argparse
import bisect
import csv
import statistics
from dataclasses import dataclass
from pathlib import Path

from analyze_swd_timing import channel_edges, level, load_sr


STAGE_NAMES = [
    "request",
    "turnaround_ack",
    "ack_decode",
    "io_to_spi_launch",
    "rdata_spi_wait",
    "spi_to_io_fifo_route",
    "data_unpack",
    "parity_decode",
    "turnaround_out_restore",
]

PHASE_RANGES = [
    ("request", 0, 8),
    ("turnaround_ack", 8, 12),
    ("data", 12, 44),
    ("parity", 44, 45),
    ("turnaround_out", 45, 46),
]


@dataclass
class Window:
    start: int
    end: int

    @property
    def width(self) -> int:
        return max(0, self.end - self.start)


@dataclass
class StageRow:
    transfer: int
    stage: str
    start: int
    end: int
    width: int
    swclk_edges_inside: int
    prev_swclk_gap: int | None
    next_swclk_gap: int | None


def ns(samples: float, samplerate: float) -> float:
    return samples / samplerate * 1e9


def us(samples: float, samplerate: float) -> float:
    return samples / samplerate * 1e6


def windows_for(samples: list[int], bit: int, edges: list[tuple[int, bool]]) -> list[Window]:
    windows: list[Window] = []
    start = 0 if level(samples, bit, 0) else None
    for idx, high in edges:
        if high:
            start = idx
        elif start is not None:
            windows.append(Window(start, idx))
            start = None
    if start is not None:
        windows.append(Window(start, len(samples) - 1))
    return windows


def intersecting(windows: list[Window], outer: Window) -> list[Window]:
    return [Window(max(w.start, outer.start), min(w.end, outer.end))
            for w in windows if w.end > outer.start and w.start < outer.end]


def count_between(values: list[int], start: int, end: int) -> int:
    return bisect.bisect_left(values, end) - bisect.bisect_left(values, start)


def nearest_before(values: list[int], pos: int) -> int | None:
    idx = bisect.bisect_left(values, pos) - 1
    if idx < 0:
        return None
    return values[idx]


def nearest_after(values: list[int], pos: int) -> int | None:
    idx = bisect.bisect_right(values, pos)
    if idx >= len(values):
        return None
    return values[idx]


def stats_line(name: str, values: list[int], samplerate: float) -> str:
    if not values:
        return f"{name}: n=0"
    return (
        f"{name}: n={len(values)} "
        f"min={ns(min(values), samplerate):.1f}ns "
        f"median={ns(statistics.median(values), samplerate):.1f}ns "
        f"max={ns(max(values), samplerate):.1f}ns"
    )


def stats_line_float(name: str, values: list[float]) -> str:
    if not values:
        return f"{name}: n=0"
    return (
        f"{name}: n={len(values)} "
        f"min={min(values):.1f} median={statistics.median(values):.1f} "
        f"max={max(values):.1f}"
    )


def summarize_gpio_toggle(channel: str, windows: list[Window], samplerate: float) -> list[str]:
    lines: list[str] = []
    if not windows:
        return [f"{channel} toggle: no high windows"]
    highs = [w.width for w in windows if w.width > 0]
    lows = [windows[i + 1].start - windows[i].end for i in range(len(windows) - 1)
            if windows[i + 1].start > windows[i].end]
    periods = [windows[i + 1].start - windows[i].start for i in range(len(windows) - 1)]
    lines.append(stats_line(f"{channel}_high", highs, samplerate))
    lines.append(stats_line(f"{channel}_low", lows, samplerate))
    if periods:
        med = statistics.median(periods)
        lines.append(
            f"{channel}_period: n={len(periods)} median={ns(med, samplerate):.1f}ns "
            f"freq={samplerate / med / 1e6:.3f}MHz"
        )
    return lines


def analyze_stages(samples: list[int],
                   samplerate: float,
                   stage_windows: list[Window],
                   transfer_windows: list[Window],
                   swclk_edges: list[tuple[int, bool]],
                   limit: int) -> tuple[list[StageRow], list[str]]:
    rows: list[StageRow] = []
    lines: list[str] = []
    transfer_widths: list[int] = []
    swclk_counts: list[int] = []
    transfer_gaps: list[int] = []
    swclk_rising = [idx for idx, high in swclk_edges if high]
    swclk_falling = [idx for idx, high in swclk_edges if not high]
    phase_periods: dict[str, list[int]] = {name: [] for name, _, _ in PHASE_RANGES}
    phase_highs: dict[str, list[int]] = {name: [] for name, _, _ in PHASE_RANGES}
    phase_lows: dict[str, list[int]] = {name: [] for name, _, _ in PHASE_RANGES}

    for i, win in enumerate(transfer_windows[:limit]):
        pulses = intersecting(stage_windows, win)
        transfer_rising = swclk_rising[bisect.bisect_left(swclk_rising, win.start):
                                      bisect.bisect_left(swclk_rising, win.end)]
        clk_count = len(transfer_rising)
        transfer_widths.append(win.width)
        swclk_counts.append(clk_count)
        if i + 1 < len(transfer_windows):
            transfer_gaps.append(transfer_windows[i + 1].start - win.end)
        if clk_count >= 46:
            for phase, start_bit, end_bit in PHASE_RANGES:
                phase_rising = transfer_rising[start_bit:end_bit]
                for j, rise in enumerate(phase_rising):
                    global_next = (transfer_rising[start_bit + j + 1]
                                   if (start_bit + j + 1) < len(transfer_rising) else None)
                    fall = nearest_after(swclk_falling, rise)
                    if fall is not None and (global_next is None or fall < global_next):
                        phase_highs[phase].append(fall - rise)
                        if global_next is not None:
                            phase_lows[phase].append(global_next - fall)
                    if j + 1 < len(phase_rising):
                        phase_periods[phase].append(phase_rising[j + 1] - rise)
        lines.append(
            f"transfer[{i}] start={us(win.start, samplerate):.3f}us "
            f"width={us(win.width, samplerate):.3f}us swclk_edges={clk_count} "
            f"stage_pulses={len(pulses)}"
        )
        for pulse_index, pulse in enumerate(pulses):
            prev_clk = nearest_before(swclk_rising, pulse.start)
            next_clk = nearest_after(swclk_rising, pulse.end)
            stage = STAGE_NAMES[pulse_index] if pulse_index < len(STAGE_NAMES) else f"stage_{pulse_index}"
            row = StageRow(
                transfer=i,
                stage=stage,
                start=pulse.start,
                end=pulse.end,
                width=pulse.width,
                swclk_edges_inside=count_between(swclk_rising, pulse.start, pulse.end),
                prev_swclk_gap=(pulse.start - prev_clk) if prev_clk is not None else None,
                next_swclk_gap=(next_clk - pulse.end) if next_clk is not None else None,
            )
            rows.append(row)
            lines.append(
                f"  {stage}: width={ns(row.width, samplerate):.1f}ns "
                f"prev_gap={ns(row.prev_swclk_gap, samplerate):.1f}ns" if row.prev_swclk_gap is not None else
                f"  {stage}: width={ns(row.width, samplerate):.1f}ns prev_gap=n/a"
            )
            if row.next_swclk_gap is not None:
                lines[-1] += f" next_gap={ns(row.next_swclk_gap, samplerate):.1f}ns"
            else:
                lines[-1] += " next_gap=n/a"

    lines.append(stats_line("transfer_width", transfer_widths, samplerate))
    lines.append(stats_line("transfer_gap", transfer_gaps, samplerate))
    if swclk_counts:
        lines.append(
            f"transfer_swclk_edges: min={min(swclk_counts)} "
            f"median={statistics.median(swclk_counts):.1f} max={max(swclk_counts)}"
        )
    for phase, _, _ in PHASE_RANGES:
        lines.append(stats_line(f"phase_{phase}_period", phase_periods[phase], samplerate))
        lines.append(stats_line(f"phase_{phase}_high", phase_highs[phase], samplerate))
        lines.append(stats_line(f"phase_{phase}_low", phase_lows[phase], samplerate))
        duty: list[float] = []
        for hi, lo in zip(phase_highs[phase], phase_lows[phase]):
            total = hi + lo
            if total:
                duty.append(hi * 100.0 / total)
        lines.append(stats_line_float(f"phase_{phase}_duty_pct", duty))

    for stage in STAGE_NAMES:
        stage_rows = [r for r in rows if r.stage == stage]
        lines.append(stats_line(f"{stage}_width", [r.width for r in stage_rows], samplerate))
        lines.append(stats_line(f"{stage}_prev_swclk_gap",
                                [r.prev_swclk_gap for r in stage_rows if r.prev_swclk_gap is not None],
                                samplerate))
        lines.append(stats_line(f"{stage}_next_swclk_gap",
                                [r.next_swclk_gap for r in stage_rows if r.next_swclk_gap is not None],
                                samplerate))
    return rows, lines


def write_csv(path: Path, rows: list[StageRow], samplerate: float) -> None:
    with path.open("w", newline="", encoding="utf-8") as fh:
        writer = csv.writer(fh)
        writer.writerow([
            "transfer", "stage", "start_us", "end_us", "width_ns",
            "swclk_edges_inside", "prev_swclk_gap_ns", "next_swclk_gap_ns",
        ])
        for row in rows:
            writer.writerow([
                row.transfer,
                row.stage,
                f"{us(row.start, samplerate):.3f}",
                f"{us(row.end, samplerate):.3f}",
                f"{ns(row.width, samplerate):.1f}",
                row.swclk_edges_inside,
                f"{ns(row.prev_swclk_gap, samplerate):.1f}" if row.prev_swclk_gap is not None else "",
                f"{ns(row.next_swclk_gap, samplerate):.1f}" if row.next_swclk_gap is not None else "",
            ])


def main() -> int:
    parser = argparse.ArgumentParser(description="Analyze HB Probe SWD GPIO48/32 stage markers from sigrok SR.")
    parser.add_argument("sr")
    parser.add_argument("--transfer", default="CH0", help="GPIO48 transfer envelope channel")
    parser.add_argument("--stage", default="CH3", help="GPIO32 stage pulse channel")
    parser.add_argument("--swclk", default="CH9")
    parser.add_argument("--limit", type=int, default=64)
    parser.add_argument("--txt", type=Path)
    parser.add_argument("--csv", type=Path)
    args = parser.parse_args()

    sr_path = Path(args.sr)
    samplerate, probes, samples = load_sr(sr_path)
    if args.transfer not in probes or args.stage not in probes:
        raise SystemExit(f"missing {args.transfer}/{args.stage}, probes={probes}")

    transfer_bit = probes[args.transfer]
    stage_bit = probes[args.stage]
    transfer_windows = windows_for(samples, transfer_bit, channel_edges(samples, transfer_bit))
    stage_windows = windows_for(samples, stage_bit, channel_edges(samples, stage_bit))
    swclk_rising: list[int] = []
    swclk_edges: list[tuple[int, bool]] = []
    if args.swclk in probes:
        swclk_bit = probes[args.swclk]
        swclk_edges = channel_edges(samples, swclk_bit)
        swclk_rising = [idx for idx, high in swclk_edges if high]

    lines = [
        f"sr={sr_path}",
        f"samples={len(samples)} samplerate={samplerate / 1e6:.3f}MHz",
        f"channels transfer={args.transfer} stage={args.stage} swclk={args.swclk if args.swclk in probes else 'n/a'}",
        f"windows transfer={len(transfer_windows)} stage={len(stage_windows)} swclk_rising={len(swclk_rising)}",
    ]
    lines.extend(summarize_gpio_toggle(args.transfer, transfer_windows, samplerate))
    lines.extend(summarize_gpio_toggle(args.stage, stage_windows, samplerate))

    rows: list[StageRow] = []
    if swclk_rising and transfer_windows:
        stage_rows, stage_lines = analyze_stages(samples, samplerate, stage_windows,
                                                transfer_windows, swclk_edges, args.limit)
        rows.extend(stage_rows)
        lines.extend(stage_lines)

    output = "\n".join(lines) + "\n"
    print(output, end="")
    if args.txt:
        args.txt.parent.mkdir(parents=True, exist_ok=True)
        args.txt.write_text(output, encoding="utf-8")
    if args.csv:
        args.csv.parent.mkdir(parents=True, exist_ok=True)
        write_csv(args.csv, rows, samplerate)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
