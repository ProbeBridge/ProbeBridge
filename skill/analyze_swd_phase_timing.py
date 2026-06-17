#!/usr/bin/env python3
from __future__ import annotations

import argparse
import configparser
import csv
import io
import json
import re
import statistics
import struct
import zipfile
from bisect import bisect_left, bisect_right
from pathlib import Path


DECODE_RE = re.compile(r"^(\d+)-(\d+)\s+swd-\d+:\s+(\w+):\s+(.+)$")


def parse_samplerate(text: str) -> float:
    match = re.fullmatch(r"\s*(\d+(?:\.\d+)?)\s*([kKmMgG]?)\s*Hz\s*", text)
    if not match:
        raise SystemExit(f"unsupported samplerate in SR metadata: {text!r}")
    scale = {"": 1, "k": 1e3, "K": 1e3, "m": 1e6, "M": 1e6,
             "g": 1e9, "G": 1e9}[match.group(2)]
    return float(match.group(1)) * scale


def load_sr(path: Path) -> tuple[float, dict[str, int], list[int]]:
    with zipfile.ZipFile(path) as zf:
        metadata = zf.read("metadata").decode("utf-8", errors="replace")
        parser = configparser.ConfigParser()
        parser.read_file(io.StringIO(metadata))
        dev = parser["device 1"]
        unitsize = int(dev.get("unitsize", "1"))
        samplerate = parse_samplerate(dev["samplerate"])
        probes: dict[str, int] = {}
        for key, value in dev.items():
            if key.startswith("probe"):
                probes[value] = int(key[5:]) - 1

        capture_name = dev.get("capturefile", "logic-1")
        prefix = capture_name + "-"
        chunks = [name for name in zf.namelist() if name.startswith(prefix) and name[len(prefix):].isdigit()]
        chunks.sort(key=lambda name: int(name[len(prefix):]))
        raw = b"".join(zf.read(name) for name in chunks)

    if unitsize == 1:
        samples = list(raw)
    elif unitsize == 2:
        samples = list(struct.unpack("<" + "H" * (len(raw) // 2), raw))
    elif unitsize == 4:
        samples = list(struct.unpack("<" + "I" * (len(raw) // 4), raw))
    else:
        raise SystemExit(f"unsupported unitsize: {unitsize}")
    return samplerate, probes, samples


def channel_edges(samples: list[int], bit: int) -> list[tuple[int, bool]]:
    mask = 1 << bit
    if not samples:
        return []
    prev = bool(samples[0] & mask)
    out: list[tuple[int, bool]] = []
    for idx, sample in enumerate(samples[1:], start=1):
        cur = bool(sample & mask)
        if cur != prev:
            out.append((idx, cur))
            prev = cur
    return out


def median(values: list[float]) -> float | None:
    if not values:
        return None
    return float(statistics.median(values))


def min_or_none(values: list[float]) -> float | None:
    return min(values) if values else None


def max_or_none(values: list[float]) -> float | None:
    return max(values) if values else None


def fmt_ns(value: float | None) -> str:
    if value is None:
        return "-"
    return f"{value:.1f}"


def classify_decode(kind: str, text: str, last_request: str | None) -> tuple[str, str | None]:
    if kind == "read":
        if text.startswith("RDBUFF"):
            return "request_read_rdbuff", "read"
        return "request_read", "read"
    if kind == "write":
        return "request_write", "write"
    if kind == "ack":
        return f"ack_{text.lower().replace(' ', '_')}", last_request
    if kind == "data":
        suffix = last_request if last_request in {"read", "write"} else "unknown"
        return f"data_after_{suffix}", last_request
    if kind == "reset":
        return "reset", last_request
    if kind == "enable":
        return "enable", last_request
    return kind, last_request


def parse_decode(path: Path) -> list[dict[str, object]]:
    rows: list[dict[str, object]] = []
    last_request: str | None = None
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = DECODE_RE.match(line.strip())
        if not match:
            continue
        start = int(match.group(1))
        end = int(match.group(2))
        kind = match.group(3)
        text = match.group(4)
        phase, next_request = classify_decode(kind, text, last_request)
        rows.append({
            "start": start,
            "end": end,
            "kind": kind,
            "text": text,
            "phase": phase,
        })
        last_request = next_request
    return rows


def stats_for_range(edges: list[tuple[int, bool]], edge_indices: list[int],
                    start: int, end: int, samplerate: float) -> dict[str, object]:
    lo = bisect_left(edge_indices, start)
    hi = bisect_right(edge_indices, end)
    section = edges[lo:hi]
    rises = [idx for idx, high in section if high]
    periods = [b - a for a, b in zip(rises, rises[1:])]
    high_widths: list[int] = []
    low_widths: list[int] = []
    for (idx, high), (next_idx, next_high) in zip(section, section[1:]):
        if high and not next_high:
            high_widths.append(next_idx - idx)
        elif not high and next_high:
            low_widths.append(next_idx - idx)

    to_ns = 1e9 / samplerate
    high_ns = [v * to_ns for v in high_widths]
    low_ns = [v * to_ns for v in low_widths]
    period_ns = [v * to_ns for v in periods]
    duty_values: list[float] = []
    for high_value, low_value in zip(high_widths, low_widths):
        total = high_value + low_value
        if total:
            duty_values.append(high_value / total * 100.0)

    period_med = median(period_ns)
    freq_mhz = 1000.0 / period_med if period_med else None
    return {
        "edges": len(section),
        "rising_edges": len(rises),
        "period_count": len(period_ns),
        "high_count": len(high_ns),
        "low_count": len(low_ns),
        "period_min_ns": min_or_none(period_ns),
        "period_median_ns": period_med,
        "period_max_ns": max_or_none(period_ns),
        "freq_mhz_median": freq_mhz,
        "high_min_ns": min_or_none(high_ns),
        "high_median_ns": median(high_ns),
        "high_max_ns": max_or_none(high_ns),
        "low_min_ns": min_or_none(low_ns),
        "low_median_ns": median(low_ns),
        "low_max_ns": max_or_none(low_ns),
        "duty_median_pct": median(duty_values),
    }


def aggregate(rows: list[dict[str, object]]) -> list[dict[str, object]]:
    grouped: dict[str, list[dict[str, object]]] = {}
    for row in rows:
        grouped.setdefault(str(row["phase"]), []).append(row)

    out: list[dict[str, object]] = []
    for phase, items in sorted(grouped.items()):
        def collect(key: str) -> list[float]:
            return [float(item[key]) for item in items if item.get(key) is not None]

        period_med = median(collect("period_median_ns"))
        out.append({
            "phase": phase,
            "instances": len(items),
            "rising_edges_total": sum(int(item.get("rising_edges", 0)) for item in items),
            "period_median_ns": period_med,
            "freq_mhz_median": (1000.0 / period_med) if period_med else None,
            "period_min_ns": min_or_none(collect("period_min_ns")),
            "period_max_ns": max_or_none(collect("period_max_ns")),
            "high_median_ns": median(collect("high_median_ns")),
            "low_median_ns": median(collect("low_median_ns")),
            "duty_median_pct": median(collect("duty_median_pct")),
        })
    return out


def print_summary(summary: list[dict[str, object]]) -> None:
    print("phase, instances, rises, period_ns_med, freq_mhz_med, high_ns_med, low_ns_med, duty_pct_med")
    for row in summary:
        print(
            f"{row['phase']}, {row['instances']}, {row['rising_edges_total']}, "
            f"{fmt_ns(row.get('period_median_ns'))}, "
            f"{row.get('freq_mhz_median'):.3f}" if row.get("freq_mhz_median") is not None else
            f"{row['phase']}, {row['instances']}, {row['rising_edges_total']}, -, -, -, -, -",
            end="",
        )
        if row.get("freq_mhz_median") is not None:
            print(
                f", {fmt_ns(row.get('high_median_ns'))}, "
                f"{fmt_ns(row.get('low_median_ns'))}, "
                f"{fmt_ns(row.get('duty_median_pct'))}"
            )
        else:
            print()


def write_csv(path: Path, rows: list[dict[str, object]]) -> None:
    keys = [
        "start", "end", "kind", "text", "phase", "edges", "rising_edges",
        "period_median_ns", "freq_mhz_median", "period_min_ns", "period_max_ns",
        "high_median_ns", "low_median_ns", "duty_median_pct",
    ]
    with path.open("w", encoding="utf-8", newline="") as fp:
        writer = csv.DictWriter(fp, fieldnames=keys, extrasaction="ignore")
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def main() -> int:
    parser = argparse.ArgumentParser(description="Measure SWCLK timing per sigrok SWD decode phase.")
    parser.add_argument("sr", type=Path)
    parser.add_argument("--decode", type=Path, required=True)
    parser.add_argument("--swclk", default="CH9")
    parser.add_argument("--csv", type=Path)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--margin", type=int, default=0, help="sample margin added around decoded ranges")
    args = parser.parse_args()

    samplerate, probes, samples = load_sr(args.sr)
    if args.swclk not in probes:
        raise SystemExit(f"missing {args.swclk}, probes={probes}")

    edges = channel_edges(samples, probes[args.swclk])
    edge_indices = [idx for idx, _ in edges]
    rows = parse_decode(args.decode)
    for row in rows:
        start = max(0, int(row["start"]) - args.margin)
        end = min(len(samples) - 1, int(row["end"]) + args.margin)
        row.update(stats_for_range(edges, edge_indices, start, end, samplerate))

    summary = aggregate(rows)
    print(f"samples={len(samples)} samplerate={samplerate / 1e6:.3f} MHz decoded_phases={len(rows)}")
    print_summary(summary)

    if args.csv:
        write_csv(args.csv, rows)
    if args.json:
        args.json.write_text(json.dumps({"summary": summary, "rows": rows}, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
