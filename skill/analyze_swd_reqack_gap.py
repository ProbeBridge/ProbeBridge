#!/usr/bin/env python3
from __future__ import annotations

import argparse
import bisect
import csv
import statistics
from dataclasses import dataclass
from pathlib import Path

from analyze_swd_timing import channel_edges, level, load_sr


REQACK_STEP_NAMES = [
    "reqack_spi_wait",
    "ack_fifo_read",
    "ack_decode",
    "rx32_shape_preload",
    "gpio_matrix_to_rx_spi",
    "rx32_launch",
    "rx32_fifo_unpack_route",
    "parity_turnaround_restore",
]

ACK4_STEP_NAMES = [
    "tx8_to_ack4_preload",
    "gpio_matrix_to_ack4_spi",
    "ack4_spi_wait",
    "ack4_fifo_read",
    "ack4_decode",
    "gpio_matrix_to_rx32_spi",
    "rx32_launch",
    "rx32_fifo_unpack_route",
    "parity_turnaround_restore",
]


@dataclass
class Window:
    start: int
    end: int

    @property
    def width(self) -> int:
        return max(0, self.end - self.start)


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
    return [
        Window(max(w.start, outer.start), min(w.end, outer.end))
        for w in windows
        if w.end > outer.start and w.start < outer.end
    ]


def next_after(values: list[int], pos: int) -> int | None:
    idx = bisect.bisect_right(values, pos)
    if idx >= len(values):
        return None
    return values[idx]


def stat_triplet(values: list[int], samplerate: float) -> str:
    if not values:
        return "n=0"
    return (
        f"n={len(values)} "
        f"min={ns(min(values), samplerate):.1f}ns "
        f"median={ns(statistics.median(values), samplerate):.1f}ns "
        f"max={ns(max(values), samplerate):.1f}ns"
    )


def metric(rows: list[dict[str, int | str | None]], name: str) -> list[int]:
    out: list[int] = []
    for row in rows:
        value = row.get(name)
        if isinstance(value, int):
            out.append(value)
    return out


def analyze(sr: Path, stage: str, marker: str, swclk: str, limit: int,
            step_names: list[str], profile: str) -> tuple[list[dict[str, int | str | None]], list[str]]:
    samplerate, probes, samples = load_sr(sr)
    missing = [ch for ch in (stage, marker, swclk) if ch not in probes]
    if missing:
        raise SystemExit(f"missing channels {missing}, probes={probes}")

    stage_bit = probes[stage]
    marker_bit = probes[marker]
    swclk_bit = probes[swclk]
    stage_windows = windows_for(samples, stage_bit, channel_edges(samples, stage_bit))
    marker_windows = windows_for(samples, marker_bit, channel_edges(samples, marker_bit))
    swclk_edges = channel_edges(samples, swclk_bit)
    swclk_rising = [idx for idx, high in swclk_edges if high]

    rows: list[dict[str, int | str | None]] = []
    lines: list[str] = [
        f"file={sr}",
        f"samples={len(samples)} samplerate={samplerate / 1e6:.3f}MHz",
        f"channels: stage={stage} marker={marker} swclk={swclk}",
        "pulse order: " + ", ".join(f"{i}:{name}" for i, name in enumerate(step_names)),
    ]

    for transfer_index, win in enumerate(stage_windows[:limit]):
        pulses = intersecting(marker_windows, win)
        rising = swclk_rising[bisect.bisect_left(swclk_rising, win.start):
                              bisect.bisect_left(swclk_rising, win.end)]
        ack_wait_pulse_index = 2 if profile == "ack4" else 0
        rx_launch_pulse_index = 6 if profile == "ack4" else 5
        ack_wait = pulses[ack_wait_pulse_index] if len(pulses) > ack_wait_pulse_index else None
        rx_launch = pulses[rx_launch_pulse_index] if len(pulses) > rx_launch_pulse_index else None
        if profile == "ack4" and ack_wait is not None:
            ack_rising = [
                idx for idx in rising
                if ack_wait.start <= idx < ack_wait.end
            ]
            ack_last = ack_rising[-1] if ack_rising else None
        else:
            ack_last = rising[11] if len(rising) >= 12 else None
        rdata_first = None
        if rx_launch is not None:
            rdata_first = next_after(rising, rx_launch.start)

        row: dict[str, int | str | None] = {
            "transfer": transfer_index,
            "transfer_start": win.start,
            "transfer_width": win.width,
            "swclk_rising_count": len(rising),
            "pulse_count": len(pulses),
            "ack_last_rise": ack_last,
            "rdata_first_rise": rdata_first,
        }

        for pulse_index, pulse in enumerate(pulses):
            name = step_names[pulse_index] if pulse_index < len(step_names) else f"pulse_{pulse_index}"
            row[f"{name}_start"] = pulse.start
            row[f"{name}_end"] = pulse.end
            row[f"{name}_width"] = pulse.width
            if pulse_index:
                prev = pulses[pulse_index - 1]
                prev_name = step_names[pulse_index - 1] if pulse_index - 1 < len(step_names) else str(pulse_index - 1)
                row[f"gap_{prev_name}_to_{name}"] = (
                    pulse.start - prev.end
                )

        if ack_last is not None and ack_wait is not None:
            row["ack_to_spi_done_tail"] = ack_wait.end - ack_last
        if ack_last is not None and rdata_first is not None:
            row["ack_to_rdata_first"] = rdata_first - ack_last
        if rx_launch is not None and rdata_first is not None:
            row["rx32_launch_to_rdata_first"] = rdata_first - rx_launch.start
            row["rx32_launch_done_to_rdata_first"] = rdata_first - rx_launch.end

        rows.append(row)

        lines.append(
            f"transfer[{transfer_index}] width={us(win.width, samplerate):.3f}us "
            f"swclk_rising={len(rising)} pulses={len(pulses)}"
        )
        if ack_last is not None:
            lines.append(f"  ack_last_rise={us(ack_last, samplerate):.3f}us")
        if rdata_first is not None:
            lines.append(f"  rdata_first_rise={us(rdata_first, samplerate):.3f}us")
        for pulse_index, pulse in enumerate(pulses):
            name = step_names[pulse_index] if pulse_index < len(step_names) else f"pulse_{pulse_index}"
            lines.append(
                f"  pulse{pulse_index} {name}: "
                f"start={us(pulse.start, samplerate):.3f}us "
                f"width={ns(pulse.width, samplerate):.1f}ns"
            )
        for name in ("ack_to_spi_done_tail", "ack_to_rdata_first",
                     "rx32_launch_to_rdata_first", "rx32_launch_done_to_rdata_first"):
            value = row.get(name)
            if isinstance(value, int):
                lines.append(f"  {name}={ns(value, samplerate):.1f}ns")

    summary_names = [
        "ack_to_spi_done_tail",
        "ack_fifo_read_width",
        "ack_decode_width",
        "ack4_spi_wait_width",
        "ack4_fifo_read_width",
        "ack4_decode_width",
        "rx32_shape_preload_width",
        "gpio_matrix_to_rx_spi_width",
        "gpio_matrix_to_rx32_spi_width",
        "rx32_launch_width",
        "rx32_fifo_unpack_route_width",
        "gap_reqack_spi_wait_to_ack_fifo_read",
        "gap_ack_fifo_read_to_ack_decode",
        "gap_ack_decode_to_rx32_shape_preload",
        "gap_rx32_shape_preload_to_gpio_matrix_to_rx_spi",
        "gap_gpio_matrix_to_rx_spi_to_rx32_launch",
        "gap_ack4_spi_wait_to_ack4_fifo_read",
        "gap_ack4_fifo_read_to_ack4_decode",
        "gap_ack4_decode_to_gpio_matrix_to_rx32_spi",
        "gap_gpio_matrix_to_rx32_spi_to_rx32_launch",
        "ack_to_rdata_first",
        "rx32_launch_to_rdata_first",
        "rx32_launch_done_to_rdata_first",
    ]
    lines.append("")
    lines.append("summary:")
    for name in summary_names:
        lines.append(f"{name}: {stat_triplet(metric(rows, name), samplerate)}")

    return rows, lines


def write_csv(path: Path, rows: list[dict[str, int | str | None]], samplerate: float,
              step_names: list[str]) -> None:
    keys: list[str] = []
    for base in (
        "transfer", "transfer_start_us", "transfer_width_ns",
        "swclk_rising_count", "pulse_count",
        "ack_to_spi_done_tail_ns", "ack_to_rdata_first_ns",
        "rx32_launch_to_rdata_first_ns", "rx32_launch_done_to_rdata_first_ns",
    ):
        keys.append(base)
    for name in step_names:
        keys.extend((f"{name}_start_us", f"{name}_width_ns"))

    def value(row: dict[str, int | str | None], key: str) -> str | int:
        if key.endswith("_us"):
            raw = row.get(key[:-3])
            return f"{us(raw, samplerate):.3f}" if isinstance(raw, int) else ""
        if key.endswith("_ns"):
            raw = row.get(key[:-3])
            return f"{ns(raw, samplerate):.1f}" if isinstance(raw, int) else ""
        raw = row.get(key)
        return raw if raw is not None else ""

    with path.open("w", newline="", encoding="utf-8") as fh:
        writer = csv.writer(fh)
        writer.writerow(keys)
        for row in rows:
            writer.writerow([value(row, key) for key in keys])


def main() -> int:
    parser = argparse.ArgumentParser(description="Analyze HBProbe SWD req/ACK to RX32 marker timing.")
    parser.add_argument("sr")
    parser.add_argument("--stage", default="CH3", help="GPIO32 transfer envelope channel")
    parser.add_argument("--marker", default="CH4", help="GPIO33 step marker channel")
    parser.add_argument("--swclk", default="CH9")
    parser.add_argument("--limit", type=int, default=20)
    parser.add_argument("--profile", choices=("reqack", "ack4"), default="reqack")
    parser.add_argument("--txt")
    parser.add_argument("--csv")
    args = parser.parse_args()

    sr = Path(args.sr)
    step_names = ACK4_STEP_NAMES if args.profile == "ack4" else REQACK_STEP_NAMES
    rows, lines = analyze(sr, args.stage, args.marker, args.swclk, args.limit, step_names, args.profile)
    txt = Path(args.txt) if args.txt else sr.with_suffix(".reqack_gap.txt")
    csv_path = Path(args.csv) if args.csv else sr.with_suffix(".reqack_gap.csv")
    txt.write_text("\n".join(lines) + "\n", encoding="utf-8")
    samplerate, _, _ = load_sr(sr)
    write_csv(csv_path, rows, samplerate, step_names)
    print("\n".join(lines))
    print(f"TXT={txt}")
    print(f"CSV={csv_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
