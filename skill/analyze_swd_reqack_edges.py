#!/usr/bin/env python3
from __future__ import annotations

import argparse
import configparser
import io
import json
import re
import statistics
import struct
import zipfile
from pathlib import Path


def parse_samplerate(text: str) -> float:
    match = re.fullmatch(r"\s*(\d+(?:\.\d+)?)\s*([kKmMgG]?)\s*Hz\s*", text)
    if not match:
        raise SystemExit(f"unsupported samplerate: {text!r}")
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
        chunks = [name for name in zf.namelist()
                  if name.startswith(prefix) and name[len(prefix):].isdigit()]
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


def channel_edges(samples: list[int], bit: int) -> list[tuple[int, int]]:
    mask = 1 << bit
    prev = 1 if samples and (samples[0] & mask) else 0
    out: list[tuple[int, int]] = []
    for idx, sample in enumerate(samples[1:], start=1):
        cur = 1 if (sample & mask) else 0
        if cur != prev:
            out.append((idx, cur))
            prev = cur
    return out


def level(samples: list[int], bit: int, idx: int) -> int:
    idx = max(0, min(idx, len(samples) - 1))
    return 1 if (samples[idx] & (1 << bit)) else 0


def group_rising_edges(rising: list[int], gap_samples: int) -> list[list[int]]:
    groups: list[list[int]] = []
    cur: list[int] = []
    for edge in rising:
        if cur and edge - cur[-1] > gap_samples:
            groups.append(cur)
            cur = []
        cur.append(edge)
    if cur:
        groups.append(cur)
    return groups


def first_swdio_edge_after(swdio_edges: list[tuple[int, int]], sample: int) -> tuple[int, int] | None:
    for edge_sample, level_after in swdio_edges:
        if edge_sample >= sample:
            return edge_sample, level_after
    return None


def bits_to_lsb_value(bits: list[int]) -> int:
    value = 0
    for idx, bit in enumerate(bits):
        value |= (bit & 1) << idx
    return value


def ack_name(value: int) -> str:
    return {1: "OK", 2: "WAIT", 4: "FAULT"}.get(value, f"invalid_{value:03b}")


def request_name(bits: list[int]) -> str:
    if len(bits) < 8:
        return "short"
    value = bits_to_lsb_value(bits[:8])
    ap = bits[1]
    rn_w = bits[2]
    addr = (bits[3] << 2) | (bits[4] << 3)
    parity = (bits[1] + bits[2] + bits[3] + bits[4]) & 1
    valid = bits[0] == 1 and bits[5] == parity and bits[6] == 0 and bits[7] == 1
    return f"0x{value:02x} {'AP' if ap else 'DP'} {'R' if rn_w else 'W'} A=0x{addr:x} valid={valid}"


def period_stats(edges: list[int], samplerate: float) -> dict[str, float | None]:
    if len(edges) < 2:
        return {"min_ns": None, "median_ns": None, "max_ns": None, "median_mhz": None}
    periods = [(b - a) / samplerate * 1e9 for a, b in zip(edges, edges[1:])]
    med = statistics.median(periods)
    return {
        "min_ns": min(periods),
        "median_ns": med,
        "max_ns": max(periods),
        "median_mhz": 1000.0 / med if med else None,
    }


def nearest_after(values: list[int], start: int, floor_value: int) -> int | None:
    while start < len(values):
        value = values[start]
        if value > floor_value:
            return value
        start += 1
    return None


def analyze_group(samples: list[int], swdio_bit: int, group: list[int],
                  falling: list[int], samplerate: float, sample_shift: int) -> dict[str, object]:
    bits_rise = [level(samples, swdio_bit, edge + sample_shift) for edge in group]
    bits_fall: list[int] = []
    bits_mid: list[int] = []
    fall_ptr = 0
    for idx, rise in enumerate(group):
        while fall_ptr < len(falling) and falling[fall_ptr] <= rise:
            fall_ptr += 1
        fall = falling[fall_ptr] if fall_ptr < len(falling) else None
        next_rise = group[idx + 1] if idx + 1 < len(group) else None
        if fall is None:
            bits_fall.append(level(samples, swdio_bit, rise + sample_shift))
        else:
            bits_fall.append(level(samples, swdio_bit, fall + sample_shift))
        if next_rise is not None:
            bits_mid.append(level(samples, swdio_bit, (rise + next_rise) // 2 + sample_shift))
        elif fall is not None:
            bits_mid.append(level(samples, swdio_bit, (rise + fall) // 2 + sample_shift))
        else:
            bits_mid.append(level(samples, swdio_bit, rise + sample_shift))

    req = bits_fall[:8]
    ack = bits_fall[9:12]
    ack_value = bits_to_lsb_value(ack) if len(ack) == 3 else None
    return {
        "start_sample": group[0],
        "end_sample": group[-1],
        "start_us": group[0] / samplerate * 1e6,
        "end_us": group[-1] / samplerate * 1e6,
        "rising_count": len(group),
        "duration_ns": (group[-1] - group[0]) / samplerate * 1e9 if len(group) > 1 else 0,
        "period": period_stats(group, samplerate),
        "rise_bits": "".join(str(v) for v in bits_rise[:80]),
        "fall_bits": "".join(str(v) for v in bits_fall[:80]),
        "mid_bits": "".join(str(v) for v in bits_mid[:80]),
        "request_rise": request_name(bits_rise[:8]),
        "request_fall": request_name(req),
        "request_mid": request_name(bits_mid[:8]),
        "ack_rise_bits": "".join(str(v) for v in bits_rise[9:12]),
        "ack_fall_bits": "".join(str(v) for v in ack),
        "ack_mid_bits": "".join(str(v) for v in bits_mid[9:12]),
        "ack_value": ack_value,
        "ack_name": ack_name(ack_value) if ack_value is not None else "short",
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Edge-level SWD reqack T0 analyzer.")
    parser.add_argument("sr")
    parser.add_argument("--swclk", default="CH9")
    parser.add_argument("--swdio", default="CH8")
    parser.add_argument("--gap-ns", type=float, default=180.0)
    parser.add_argument("--min-rising", type=int, default=8)
    parser.add_argument("--sample-shift", type=int, default=0,
                        help="sample SWDIO this many samples after SWCLK rising")
    parser.add_argument("--json-output")
    args = parser.parse_args()

    samplerate, probes, samples = load_sr(Path(args.sr))
    if args.swclk not in probes or args.swdio not in probes:
        raise SystemExit(f"missing channels: probes={probes}")
    swclk_bit = probes[args.swclk]
    swdio_bit = probes[args.swdio]
    edges = channel_edges(samples, swclk_bit)
    swdio_edges = channel_edges(samples, swdio_bit)
    rising = [idx for idx, high in edges if high]
    falling = [idx for idx, high in edges if not high]
    gap_samples = max(1, int(round(args.gap_ns * 1e-9 * samplerate)))
    groups = [g for g in group_rising_edges(rising, gap_samples) if len(g) >= args.min_rising]
    rows = [analyze_group(samples, swdio_bit, group, falling, samplerate, args.sample_shift)
            for group in groups]

    stretched_candidates: list[dict[str, object]] = []
    for idx in range(len(rising) - 12):
        first_gap = rising[idx + 1] - rising[idx]
        following = [rising[idx + n + 1] - rising[idx + n] for n in range(1, 11)]
        if first_gap < gap_samples or not following:
            continue
        if max(following) > gap_samples:
            continue
        seq = rising[idx:idx + 12]
        bits = [level(samples, swdio_bit, edge) for edge in seq]
        ack = bits_to_lsb_value(bits[9:12])
        next_dio = first_swdio_edge_after(swdio_edges, seq[0])
        dio_delay_ns = None
        if next_dio is not None:
            dio_delay_ns = (next_dio[0] - seq[0]) / samplerate * 1e9
        stretched_candidates.append({
            "first_rise": seq[0],
            "first_gap_ns": first_gap / samplerate * 1e9,
            "fast_period_median_ns": statistics.median(following) / samplerate * 1e9,
            "fast_period_min_ns": min(following) / samplerate * 1e9,
            "fast_period_max_ns": max(following) / samplerate * 1e9,
            "bits": "".join(str(v) for v in bits),
            "request": request_name(bits[:8]),
            "ack_bits": "".join(str(v) for v in bits[9:12]),
            "ack_name": ack_name(ack),
            "first_swdio_edge_after": next_dio[0] if next_dio else None,
            "first_swdio_edge_level": next_dio[1] if next_dio else None,
            "first_swdio_edge_delay_ns": dio_delay_ns,
        })

    print(f"sr={args.sr}")
    print(f"samplerate={samplerate / 1e6:.3f}MHz gap={gap_samples} samples ({args.gap_ns:.1f}ns)")
    print(f"groups={len(rows)}")
    for idx, row in enumerate(rows):
        period = row["period"]
        print(
            f"#{idx:02d} start={row['start_sample']} count={row['rising_count']} "
            f"dur={row['duration_ns']:.1f}ns "
            f"period_med={period['median_ns']}ns mhz={period['median_mhz']} "
            f"req_fall={row['request_fall']} ack_fall={row['ack_fall_bits']} {row['ack_name']} "
            f"rise={row['rise_bits']} fall={row['fall_bits']} mid={row['mid_bits']}"
        )
    if stretched_candidates:
        print("stretched_first_clock_candidates:")
        for idx, row in enumerate(stretched_candidates[-12:]):
            print(
                f"* cand#{idx:02d} first={row['first_rise']} first_gap={row['first_gap_ns']:.1f}ns "
                f"fast_med={row['fast_period_median_ns']:.1f}ns "
                f"req={row['request']} ack={row['ack_bits']} {row['ack_name']} "
                f"bits={row['bits']} dio_edge_delay={row['first_swdio_edge_delay_ns']}ns"
            )
    if args.json_output:
        Path(args.json_output).write_text(json.dumps({
            "sr": args.sr,
            "samplerate_hz": samplerate,
            "gap_samples": gap_samples,
            "groups": rows,
            "stretched_first_clock_candidates": stretched_candidates,
        }, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
