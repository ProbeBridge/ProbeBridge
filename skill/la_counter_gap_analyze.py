#!/usr/bin/env python3
"""Analyze sigrok counter captures for transition errors and long gaps."""

from __future__ import annotations

import argparse
import json
import re
import struct
import sys
import zipfile
from pathlib import Path


def read_sr(path: Path) -> tuple[list[int], int, int]:
    with zipfile.ZipFile(path) as zf:
        metadata = zf.read("metadata").decode("utf-8", errors="replace")
        raw = zf.read("logic-1-1")

    unitsize_match = re.search(r"^unitsize=(\d+)$", metadata, re.MULTILINE)
    samplerate_match = re.search(r"^samplerate=(\d+)\s+Hz$", metadata, re.MULTILINE)
    unitsize = int(unitsize_match.group(1)) if unitsize_match else 1
    sample_rate = int(samplerate_match.group(1)) if samplerate_match else 0

    if unitsize == 1:
        values = list(raw)
    elif unitsize == 2:
        values = list(struct.unpack("<" + "H" * (len(raw) // 2), raw))
    elif unitsize == 4:
        values = list(struct.unpack("<" + "I" * (len(raw) // 4), raw))
    else:
        raise ValueError(f"unsupported sigrok unitsize={unitsize}")
    return values, unitsize, sample_rate


def parse_channels(text: str) -> list[int]:
    channels = [int(part.strip()) for part in text.split(",") if part.strip()]
    if not channels:
        raise ValueError("at least one channel is required")
    if any(ch < 0 or ch > 31 for ch in channels):
        raise ValueError("channels must be in range 0..31")
    return channels


def extract_states(values: list[int], channels: list[int]) -> list[int]:
    states: list[int] = []
    for value in values:
        state = 0
        for bit, ch in enumerate(channels):
            if value & (1 << ch):
                state |= 1 << bit
        states.append(state)
    return states


def channel_stats(values: list[int], channels: list[int]) -> list[dict[str, object]]:
    stats: list[dict[str, object]] = []
    total = len(values)
    for bit, ch in enumerate(channels):
        mask = 1 << ch
        edge_count = 0
        if total >= 2:
            edge_count = sum(1 for left, right in zip(values, values[1:])
                             if (left ^ right) & mask)
        high_count = sum(1 for value in values if value & mask)
        stats.append({
            "bit": bit,
            "channel": ch,
            "edge_count": edge_count,
            "high_count": high_count,
            "high_pct": (100.0 * high_count / total) if total else 0.0,
            "first": 1 if (total and (values[0] & mask)) else 0,
            "last": 1 if (total and (values[-1] & mask)) else 0,
        })
    return stats


def make_runs(states: list[int], start: int, end: int) -> list[tuple[int, int, int, int]]:
    if start >= end:
        return []
    runs: list[tuple[int, int, int, int]] = []
    run_start = start
    current = states[start]
    for idx in range(start + 1, end):
        if states[idx] != current:
            runs.append((run_start, idx, current, idx - run_start))
            run_start = idx
            current = states[idx]
    runs.append((run_start, end, current, end - run_start))
    return runs


def analyze(args: argparse.Namespace) -> dict[str, object]:
    values, unitsize, sample_rate = read_sr(Path(args.sr_file))
    channels = parse_channels(args.channels)
    states = extract_states(values, channels)
    start = max(0, int(args.skip_samples))
    end = len(states) - max(0, int(args.skip_tail_samples))
    end = max(start, min(end, len(states)))
    runs = make_runs(states, start, end)

    state_count = 1 << len(channels)
    expected_step = int(args.expected_step) % state_count
    transition_errors = []
    for idx, (left, right) in enumerate(zip(runs, runs[1:])):
        expected = (left[2] + expected_step) % state_count
        if right[2] != expected:
            transition_errors.append({
                "run_index": idx,
                "sample": right[0],
                "from": left[2],
                "to": right[2],
                "expected": expected,
                "left_len": left[3],
                "right_len": right[3],
            })

    if args.counter_hz and sample_rate:
        expected_run = sample_rate / float(args.counter_hz)
    else:
        expected_run = float(args.expected_run_samples)
    max_good = int(args.max_run_samples or round(expected_run * args.max_run_factor))
    min_good = int(args.min_run_samples if args.min_run_samples is not None else 1)
    long_runs = [
        {"start": r[0], "end": r[1], "state": r[2], "length": r[3]}
        for r in runs if r[3] > max_good
    ]
    short_runs = [
        {"start": r[0], "end": r[1], "state": r[2], "length": r[3]}
        for r in runs if r[3] < min_good
    ]

    lengths = [r[3] for r in runs]
    result = {
        "file": str(args.sr_file),
        "unitsize": unitsize,
        "sample_rate_hz": sample_rate,
        "channels": channels,
        "samples_total": len(values),
        "analysis_start": start,
        "analysis_end": end,
        "samples_analyzed": end - start,
        "state_count": state_count,
        "expected_step": expected_step,
        "expected_run_samples": expected_run,
        "run_count": len(runs),
        "run_min": min(lengths) if lengths else 0,
        "run_avg": (sum(lengths) / len(lengths)) if lengths else 0.0,
        "run_max": max(lengths) if lengths else 0,
        "transition_error_count": len(transition_errors),
        "long_run_count": len(long_runs),
        "short_run_count": len(short_runs),
        "first_runs": [
            {"start": r[0], "end": r[1], "state": r[2], "length": r[3]}
            for r in runs[: int(args.show)]
        ],
        "first_transition_errors": transition_errors[: int(args.show)],
        "first_long_runs": long_runs[: int(args.show)],
        "first_short_runs": short_runs[: int(args.show)],
        "channel_stats": channel_stats(values[start:end], channels),
    }
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sr_file")
    parser.add_argument("--channels", default="0,1,2,3",
                        help="comma-separated channel numbers, LSB first")
    parser.add_argument("--counter-hz", type=float, default=0.0)
    parser.add_argument("--expected-run-samples", type=float, default=4.0)
    parser.add_argument("--expected-step", type=int, default=1)
    parser.add_argument("--max-run-factor", type=float, default=2.5)
    parser.add_argument("--max-run-samples", type=int, default=0)
    parser.add_argument("--min-run-samples", type=int)
    parser.add_argument("--skip-samples", type=int, default=0)
    parser.add_argument("--skip-tail-samples", type=int, default=0)
    parser.add_argument("--show", type=int, default=12)
    parser.add_argument("--json-output")
    parser.add_argument("--fail-on-errors", action="store_true",
                        help="exit non-zero when transition or run-length errors are found")
    args = parser.parse_args()

    result = analyze(args)
    print(
        "counter-gap-summary:",
        f"file={result['file']}",
        f"sample_rate={result['sample_rate_hz']}",
        f"channels={result['channels']}",
        f"samples={result['samples_analyzed']}",
        f"runs={result['run_count']}",
        f"run_min/avg/max={result['run_min']}/{result['run_avg']:.3f}/{result['run_max']}",
        f"expected_run={result['expected_run_samples']:.3f}",
        f"transition_errors={result['transition_error_count']}",
        f"long_runs={result['long_run_count']}",
        f"short_runs={result['short_run_count']}",
    )
    for item in result["first_transition_errors"]:
        print("transition-error:", item)
    for item in result["first_long_runs"]:
        print("long-run:", item)
    for item in result["channel_stats"]:
        print(
            "channel-stat:",
            f"bit={item['bit']}",
            f"ch={item['channel']}",
            f"edges={item['edge_count']}",
            f"high={item['high_count']}",
            f"high_pct={item['high_pct']:.3f}",
            f"first={item['first']}",
            f"last={item['last']}",
        )
    if args.json_output:
        with open(args.json_output, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=2, sort_keys=True)
            f.write("\n")
    if args.fail_on_errors and (
        result["transition_error_count"] or
        result["long_run_count"] or
        result["short_run_count"]
    ):
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
