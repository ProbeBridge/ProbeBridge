#!/usr/bin/env python3
from __future__ import annotations

import argparse
import configparser
import io
import re
import statistics
import struct
import zipfile
from pathlib import Path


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


def level(samples: list[int], bit: int, idx: int) -> bool:
    idx = max(0, min(idx, len(samples) - 1))
    return bool(samples[idx] & (1 << bit))


def main() -> int:
    parser = argparse.ArgumentParser(description="Summarize SWD timing from CH8/CH9/CH10 sigrok SR capture.")
    parser.add_argument("sr")
    parser.add_argument("--swdio", default="CH8")
    parser.add_argument("--swclk", default="CH9")
    parser.add_argument("--swo", default="CH10")
    parser.add_argument("--limit", type=int, default=20000)
    args = parser.parse_args()

    samplerate, probes, samples = load_sr(Path(args.sr))
    if args.swclk not in probes or args.swdio not in probes:
        raise SystemExit(f"missing required channels, probes={probes}")

    swclk_bit = probes[args.swclk]
    swdio_bit = probes[args.swdio]
    swo_bit = probes.get(args.swo)
    swclk_edges = channel_edges(samples, swclk_bit)
    swdio_edges = channel_edges(samples, swdio_bit)
    swo_edges = channel_edges(samples, swo_bit) if swo_bit is not None else []
    rising = [idx for idx, high in swclk_edges if high]
    falling = [idx for idx, high in swclk_edges if not high]

    print(f"samples={len(samples)} samplerate={samplerate / 1e6:.3f} MHz")
    print(f"edges: {args.swclk}={len(swclk_edges)} {args.swdio}={len(swdio_edges)} {args.swo}={len(swo_edges)}")
    if len(rising) < 2:
        print("SWCLK timing: insufficient rising edges")
        return 0

    periods = [b - a for a, b in zip(rising, rising[1:])][:args.limit]
    avg_period = sum(periods) / len(periods)
    median_period = statistics.median(periods)
    burst_periods = [p for p in periods if p <= median_period * 3]
    burst_avg_period = sum(burst_periods) / len(burst_periods) if burst_periods else avg_period
    freq = samplerate / avg_period
    burst_freq = samplerate / burst_avg_period
    median_freq = samplerate / median_period
    high_widths: list[int] = []
    low_widths: list[int] = []
    for rise in rising[:args.limit]:
        next_fall = next((x for x in falling if x > rise), None)
        prev_fall = next((x for x in reversed(falling) if x < rise), None)
        if next_fall is not None:
            high_widths.append(next_fall - rise)
        if prev_fall is not None:
            low_widths.append(rise - prev_fall)

    high_avg = sum(high_widths) / len(high_widths) if high_widths else 0.0
    low_avg = sum(low_widths) / len(low_widths) if low_widths else 0.0
    print(f"SWCLK timing: window_avg={freq / 1e3:.3f} kHz period={avg_period / samplerate * 1e6:.3f} us")
    print(f"SWCLK burst: avg={burst_freq / 1e3:.3f} kHz median={median_freq / 1e3:.3f} kHz "
          f"period={burst_avg_period / samplerate * 1e6:.3f} us samples={len(burst_periods)}")
    if high_avg and low_avg:
        duty = high_avg / (high_avg + low_avg) * 100.0
        print(f"SWCLK duty: high={high_avg / samplerate * 1e6:.3f} us low={low_avg / samplerate * 1e6:.3f} us duty={duty:.1f}%")

    stable = 0
    checked = 0
    for rise in rising[:args.limit]:
        if rise <= 0 or rise + 1 >= len(samples):
            continue
        checked += 1
        if level(samples, swdio_bit, rise - 1) == level(samples, swdio_bit, rise) == level(samples, swdio_bit, rise + 1):
            stable += 1
    if checked:
        print(f"SWDIO around SWCLK rising: stable={stable}/{checked} ({stable / checked * 100.0:.1f}%)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
