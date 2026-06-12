#!/usr/bin/env python3
from __future__ import annotations

import argparse
import csv
import statistics
from dataclasses import dataclass
from pathlib import Path

from analyze_swd_timing import channel_edges, fmt_time, level, load_sr


@dataclass
class Segment:
    number: int
    first_rise: int
    last_rise: int
    first_sample: int
    last_sample: int
    count: int
    median_period: float
    prev_gap: int | None
    next_gap: int | None
    bits: str


def samples_to_ns(samples: float, samplerate: float) -> float:
    return samples / samplerate * 1e9


def samples_to_us(samples: float, samplerate: float) -> float:
    return samples / samplerate * 1e6


def mhz_from_period(period_samples: float, samplerate: float) -> float:
    if period_samples <= 0:
        return 0.0
    return samplerate / period_samples / 1e6


def bit_value(bits: str) -> int:
    value = 0
    for index, bit in enumerate(bits):
        if bit == "1":
            value |= 1 << index
    return value


def decode_request(bits: str) -> str:
    if len(bits) != 8:
        return ""
    req = [1 if b == "1" else 0 for b in bits]
    parity = (req[1] + req[2] + req[3] + req[4]) & 1
    if req[0] != 1 or req[6] != 0 or req[7] != 1 or req[5] != parity:
        return ""
    ap = "AP" if req[1] else "DP"
    direction = "R" if req[2] else "W"
    address = (req[3] << 2) | (req[4] << 3)
    return f"{ap} {direction} A=0x{address:X}"


def decode_ack(bits: str) -> str:
    if len(bits) != 3:
        return ""
    value = bit_value(bits)
    return {
        0b001: "OK",
        0b010: "WAIT",
        0b100: "FAULT",
    }.get(value, f"invalid_{value:03b}")


def classify(segment: Segment, samplerate: float, spi_period_samples: int) -> str:
    if segment.count == 1:
        return "gpio-bit"
    is_spi_rate = 0 < segment.median_period <= spi_period_samples
    if is_spi_rate and segment.count >= 50 and set(segment.bits[: min(64, len(segment.bits))]) == {"1"}:
        return "line-reset"
    if is_spi_rate and segment.count == 8 and decode_request(segment.bits):
        return "request"
    if is_spi_rate and segment.count == 8:
        return "spi-8"
    if is_spi_rate and segment.count in (32, 33):
        return "data"
    if is_spi_rate:
        return "spi"
    return "slow-burst"


def build_segments(samples: list[int],
                   swdio_bit: int,
                   rising: list[int],
                   gap_samples: int) -> list[Segment]:
    if not rising:
        return []

    periods = [b - a for a, b in zip(rising, rising[1:])]
    ranges: list[tuple[int, int]] = []
    start = 0
    for index, period in enumerate(periods):
        if period > gap_samples:
            ranges.append((start, index))
            start = index + 1
    ranges.append((start, len(rising) - 1))

    segments: list[Segment] = []
    for number, (first, last) in enumerate(ranges):
        in_periods = [rising[i + 1] - rising[i] for i in range(first, last)]
        median_period = statistics.median(in_periods) if in_periods else 0.0
        bits = "".join("1" if level(samples, swdio_bit, rising[i]) else "0"
                       for i in range(first, last + 1))
        prev_gap = rising[first] - rising[first - 1] if first > 0 else None
        next_gap = rising[last + 1] - rising[last] if last + 1 < len(rising) else None
        segments.append(Segment(
            number=number,
            first_rise=first,
            last_rise=last,
            first_sample=rising[first],
            last_sample=rising[last],
            count=last - first + 1,
            median_period=median_period,
            prev_gap=prev_gap,
            next_gap=next_gap,
            bits=bits,
        ))
    return segments


def width_stats(rising: list[int], falling: list[int], gap_samples: int,
                samplerate: float) -> list[str]:
    lines: list[str] = []
    if not rising or not falling:
        return lines
    spi_high: list[int] = []
    spi_low: list[int] = []
    gap_high: list[int] = []
    gap_low: list[int] = []
    fall_index = 0
    for index, rise in enumerate(rising[:-1]):
        while fall_index < len(falling) and falling[fall_index] < rise:
            fall_index += 1
        next_fall = falling[fall_index] if fall_index < len(falling) else None
        prev_fall = falling[fall_index - 1] if fall_index > 0 else None
        if next_fall is None or prev_fall is None:
            continue
        period = rising[index + 1] - rise
        high = next_fall - rise
        low = rise - prev_fall
        if period <= gap_samples:
            spi_high.append(high)
            spi_low.append(low)
        else:
            gap_high.append(high)
            gap_low.append(low)

    def append_stats(name: str, values: list[int]) -> None:
        if not values:
            return
        lines.append(
            f"{name}=n:{len(values)} "
            f"min:{samples_to_ns(min(values), samplerate):.1f}ns "
            f"median:{samples_to_ns(statistics.median(values), samplerate):.1f}ns "
            f"max:{samples_to_ns(max(values), samplerate):.1f}ns"
        )

    append_stats("spi_high", spi_high)
    append_stats("spi_low", spi_low)
    append_stats("gap_after_high", gap_high)
    append_stats("gap_after_low", gap_low)
    return lines


def summarize_protocol(segments: list[Segment], samplerate: float,
                       spi_period_samples: int, limit: int) -> list[str]:
    rows: list[str] = []
    for index, segment in enumerate(segments):
        kind = classify(segment, samplerate, spi_period_samples)
        if kind != "request":
            continue

        request = decode_request(segment.bits)
        following = segments[index + 1:index + 8]
        single_bits = [s for s in following if s.count == 1]
        ack = ""
        if len(single_bits) >= 4:
            ack = decode_ack("".join(s.bits[0] for s in single_bits[1:4]))

        data = next((s for s in following if s.count in (32, 33)
                     and classify(s, samplerate, spi_period_samples) == "data"), None)
        req_to_first = segments[index + 1].first_sample - segment.last_sample if index + 1 < len(segments) else None
        ack_to_data = data.first_sample - single_bits[3].first_sample if data and len(single_bits) >= 4 else None
        data_to_next = segments[data.number + 1].first_sample - data.last_sample if data and data.number + 1 < len(segments) else None
        rows.append(
            f"t={samples_to_us(segment.first_sample, samplerate):.3f}us "
            f"seg={segment.number} {request} bits={segment.bits} "
            f"ack={ack or 'n/a'} "
            f"req_gap={fmt_time(req_to_first, samplerate) if req_to_first is not None else 'n/a'} "
            f"ack_to_data={fmt_time(ack_to_data, samplerate) if ack_to_data is not None else 'n/a'} "
            f"data_to_next={fmt_time(data_to_next, samplerate) if data_to_next is not None else 'n/a'}"
        )
        if len(rows) >= limit:
            break
    return rows


def write_csv(path: Path, segments: list[Segment], samplerate: float,
              spi_period_samples: int) -> None:
    with path.open("w", newline="", encoding="utf-8") as fh:
        writer = csv.writer(fh)
        writer.writerow([
            "segment", "class", "start_us", "end_us", "clock_count",
            "median_period_ns", "median_freq_mhz", "prev_gap_ns",
            "next_gap_ns", "bits",
        ])
        for segment in segments:
            writer.writerow([
                segment.number,
                classify(segment, samplerate, spi_period_samples),
                f"{samples_to_us(segment.first_sample, samplerate):.3f}",
                f"{samples_to_us(segment.last_sample, samplerate):.3f}",
                segment.count,
                f"{samples_to_ns(segment.median_period, samplerate):.1f}" if segment.median_period else "",
                f"{mhz_from_period(segment.median_period, samplerate):.3f}" if segment.median_period else "",
                f"{samples_to_ns(segment.prev_gap, samplerate):.1f}" if segment.prev_gap is not None else "",
                f"{samples_to_ns(segment.next_gap, samplerate):.1f}" if segment.next_gap is not None else "",
                segment.bits[:128],
            ])


def main() -> int:
    parser = argparse.ArgumentParser(description="Burst/gap and lightweight SWD decode for CH8/CH9 SR captures.")
    parser.add_argument("sr")
    parser.add_argument("--swdio", default="CH8")
    parser.add_argument("--swclk", default="CH9")
    parser.add_argument("--gap-ns", type=float, default=300.0)
    parser.add_argument("--spi-period-ns", type=float, default=150.0,
                        help="Max median period to classify a segment as SPI-rate.")
    parser.add_argument("--limit", type=int, default=48)
    parser.add_argument("--csv", type=Path)
    parser.add_argument("--txt", type=Path)
    args = parser.parse_args()

    sr_path = Path(args.sr)
    samplerate, probes, samples = load_sr(sr_path)
    if args.swclk not in probes or args.swdio not in probes:
        raise SystemExit(f"missing {args.swclk}/{args.swdio}, probes={probes}")

    swclk_bit = probes[args.swclk]
    swdio_bit = probes[args.swdio]
    edges = channel_edges(samples, swclk_bit)
    rising = [idx for idx, high in edges if high]
    falling = [idx for idx, high in edges if not high]
    gap_samples = max(1, int(round(args.gap_ns * samplerate / 1e9)))
    spi_period_samples = max(1, int(round(args.spi_period_ns * samplerate / 1e9)))
    segments = build_segments(samples, swdio_bit, rising, gap_samples)

    periods = [b - a for a, b in zip(rising, rising[1:])]
    in_burst = [p for p in periods if p <= gap_samples]
    gaps = [p for p in periods if p > gap_samples]
    classes: dict[str, int] = {}
    for segment in segments:
        kind = classify(segment, samplerate, spi_period_samples)
        classes[kind] = classes.get(kind, 0) + 1

    lines: list[str] = []
    lines.append(f"sr={sr_path}")
    lines.append(f"samples={len(samples)} samplerate={samplerate / 1e6:.3f}MHz")
    lines.append(f"edges={len(edges)} rising={len(rising)} falling={len(falling)} segments={len(segments)}")
    if in_burst:
        lines.append(
            "in_burst_period="
            f"median={samples_to_ns(statistics.median(in_burst), samplerate):.1f}ns "
            f"min={samples_to_ns(min(in_burst), samplerate):.1f}ns "
            f"max={samples_to_ns(max(in_burst), samplerate):.1f}ns"
        )
    if gaps:
        lines.append(
            "gaps="
            f"count={len(gaps)} "
            f"min={samples_to_us(min(gaps), samplerate):.3f}us "
            f"median={samples_to_us(statistics.median(gaps), samplerate):.3f}us "
            f"p95={samples_to_us(sorted(gaps)[int(round((len(gaps) - 1) * 0.95))], samplerate):.3f}us "
            f"max={samples_to_us(max(gaps), samplerate):.3f}us"
        )
        lines.append("top_gaps_us=" + ", ".join(f"{samples_to_us(v, samplerate):.3f}" for v in sorted(gaps, reverse=True)[:12]))
    lines.extend(width_stats(rising, falling, gap_samples, samplerate))
    lines.append("classes=" + ", ".join(f"{key}={classes[key]}" for key in sorted(classes)))

    lines.append("")
    lines.append("segments:")
    for segment in segments[:args.limit]:
        kind = classify(segment, samplerate, spi_period_samples)
        period_ns = samples_to_ns(segment.median_period, samplerate) if segment.median_period else 0.0
        freq_mhz = mhz_from_period(segment.median_period, samplerate)
        prev_gap = fmt_time(segment.prev_gap, samplerate) if segment.prev_gap is not None else "n/a"
        next_gap = fmt_time(segment.next_gap, samplerate) if segment.next_gap is not None else "n/a"
        extra = decode_request(segment.bits) if kind == "request" else ""
        lines.append(
            f"{segment.number:03d} {kind:10s} "
            f"t={samples_to_us(segment.first_sample, samplerate):9.3f}us "
            f"count={segment.count:3d} period={period_ns:6.1f}ns "
            f"freq={freq_mhz:7.3f}MHz prev={prev_gap:>9s} next={next_gap:>9s} "
            f"bits={segment.bits[:48]} {extra}"
        )

    protocol = summarize_protocol(segments, samplerate, spi_period_samples, args.limit)
    lines.append("")
    lines.append("request_decode:")
    lines.extend(protocol if protocol else ["none"])

    output = "\n".join(lines) + "\n"
    print(output, end="")

    if args.csv:
        args.csv.parent.mkdir(parents=True, exist_ok=True)
        write_csv(args.csv, segments, samplerate, spi_period_samples)
    if args.txt:
        args.txt.parent.mkdir(parents=True, exist_ok=True)
        args.txt.write_text(output, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
