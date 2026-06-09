#!/usr/bin/env python3
from __future__ import annotations

import argparse
import configparser
import io
import json
import statistics
import struct
import zipfile
from pathlib import Path


def parse_samplerate(text: str) -> float:
    value, unit = text.strip().split()
    scale = {
        "hz": 1.0,
        "khz": 1_000.0,
        "mhz": 1_000_000.0,
        "ghz": 1_000_000_000.0,
    }[unit.lower()]
    return float(value) * scale


def load_sr(path: Path) -> tuple[float, dict[str, int], list[int]]:
    with zipfile.ZipFile(path) as zf:
        metadata = zf.read("metadata").decode("utf-8", errors="replace")
        parser = configparser.ConfigParser()
        parser.read_file(io.StringIO(metadata))
        dev = parser["device 1"]
        samplerate = parse_samplerate(dev["samplerate"])
        unitsize = int(dev.get("unitsize", "1"))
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
        raise ValueError(f"unsupported unitsize: {unitsize}")
    return samplerate, probes, samples


def edges(samples: list[int], bit: int, start: int = 0) -> list[tuple[int, int]]:
    mask = 1 << bit
    if not samples or start >= len(samples) - 1:
        return []
    prev = 1 if samples[start] & mask else 0
    out: list[tuple[int, int]] = []
    for i in range(start + 1, len(samples)):
        cur = 1 if samples[i] & mask else 0
        if cur != prev:
            out.append((i, cur))
            prev = cur
    return out


def levels(samples: list[int], bit: int, start: int, stop: int) -> tuple[int, int]:
    mask = 1 << bit
    high = 0
    total = max(0, stop - start)
    for sample in samples[start:stop]:
        if sample & mask:
            high += 1
    return high, total - high


def main() -> int:
    parser = argparse.ArgumentParser(description="Analyze SWO CH10 waveform after the final SWCLK edge.")
    parser.add_argument("sr")
    parser.add_argument("--swo", default="CH10")
    parser.add_argument("--swclk", default="CH9")
    parser.add_argument("--expected-baud", type=float, default=None)
    parser.add_argument("--guard-us", type=float, default=5.0)
    parser.add_argument("--out")
    args = parser.parse_args()

    sr = Path(args.sr)
    samplerate, probes, samples = load_sr(sr)
    swo_bit = probes[args.swo]
    swclk_bit = probes[args.swclk]
    swclk_edges = edges(samples, swclk_bit)
    guard = int(args.guard_us * samplerate / 1_000_000.0)
    start = (swclk_edges[-1][0] + guard) if swclk_edges else 0
    start = min(start, max(0, len(samples) - 1))
    swo_edges = edges(samples, swo_bit, start)
    intervals = [b[0] - a[0] for a, b in zip(swo_edges, swo_edges[1:])]
    filtered = intervals
    if args.expected_baud:
        bit_samples = samplerate / args.expected_baud
        filtered = [x for x in intervals if x >= max(1, bit_samples * 0.45) and x <= bit_samples * 12.0]
    high, low = levels(samples, swo_bit, start, len(samples))
    min_interval = min(filtered) if filtered else None
    median_interval = statistics.median(filtered) if filtered else None
    inferred_baud_from_min = samplerate / min_interval if min_interval else None
    inferred_baud_from_median = samplerate / median_interval if median_interval else None
    result = {
        "sr": str(sr),
        "samplerate_hz": samplerate,
        "samples": len(samples),
        "analysis_start_sample": start,
        "analysis_start_us": start / samplerate * 1_000_000.0,
        "swclk_edges_total": len(swclk_edges),
        "swo_edges_after_swclk": len(swo_edges),
        "swo_high_samples_after_swclk": high,
        "swo_low_samples_after_swclk": low,
        "filtered_intervals": len(filtered),
        "min_interval_samples": min_interval,
        "median_interval_samples": median_interval,
        "inferred_baud_from_min_interval": inferred_baud_from_min,
        "inferred_baud_from_median_interval": inferred_baud_from_median,
        "first_swo_edges_after_swclk": swo_edges[:40],
    }
    text = json.dumps(result, ensure_ascii=False, indent=2)
    print(text)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
