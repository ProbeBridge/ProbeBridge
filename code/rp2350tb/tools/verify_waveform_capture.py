#!/usr/bin/env python3
from __future__ import annotations

import argparse
import configparser
import csv
import json
import re
import struct
import subprocess
import zipfile
from pathlib import Path


def parse_rate(text: str) -> float:
    value = text.strip().replace(" ", "")
    match = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)(Hz|kHz|MHz|GHz|hz|khz|mhz|ghz)?", value)
    if not match:
        raise ValueError(f"unsupported samplerate: {text!r}")
    scale = {
        None: 1.0,
        "hz": 1.0,
        "khz": 1e3,
        "mhz": 1e6,
        "ghz": 1e9,
    }[match.group(2).lower() if match.group(2) else None]
    return float(match.group(1)) * scale


def load_sr_metadata(sr_path: Path) -> tuple[float, list[str], int]:
    with zipfile.ZipFile(sr_path) as zf:
        cfg = configparser.ConfigParser()
        cfg.optionxform = str
        cfg.read_string(zf.read("metadata").decode("utf-8", "replace"))
        dev = cfg["device 1"]
        samplerate = parse_rate(dev["samplerate"])
        total_probes = int(dev["total probes"])
        probes = [dev[f"probe{i}"] for i in range(1, total_probes + 1)]
        unitsize = int(dev["unitsize"])
        logic_names = [name for name in zf.namelist() if name.startswith("logic-1-")]
        sample_count = sum(zf.getinfo(name).file_size for name in logic_names) // unitsize
    return samplerate, probes, sample_count


def load_sr_samples(sr_path: Path) -> tuple[float, list[str], list[int]]:
    with zipfile.ZipFile(sr_path) as zf:
        cfg = configparser.ConfigParser()
        cfg.optionxform = str
        cfg.read_string(zf.read("metadata").decode("utf-8", "replace"))
        dev = cfg["device 1"]
        samplerate = parse_rate(dev["samplerate"])
        unitsize = int(dev["unitsize"])
        total_probes = int(dev["total probes"])
        probes = [dev[f"probe{i}"] for i in range(1, total_probes + 1)]
        logic_names = sorted(
            (name for name in zf.namelist() if name.startswith("logic-1-")),
            key=lambda name: int(name.rsplit("-", 1)[1]),
        )
        raw = b"".join(zf.read(name) for name in logic_names)
    samples = [
        int.from_bytes(raw[i:i + unitsize], "little")
        for i in range(0, len(raw) - (len(raw) % unitsize), unitsize)
    ]
    return samplerate, probes, samples


def load_expected(path: Path) -> list[int]:
    data = path.read_bytes()
    if len(data) % 2:
        raise ValueError("expected waveform bin must contain uint16 little-endian samples")
    return [item[0] for item in struct.iter_unpack("<H", data)]


def decode_raw_edges(
    sr_path: Path,
    *,
    clock_channel: str,
    data_channels: list[str],
    sample_edge: str,
    data_bits: int,
) -> tuple[float, int, list[dict[str, int]]]:
    samplerate, probes, samples = load_sr_samples(sr_path)
    clk_bit = probes.index(clock_channel)
    sample_bits = [probes.index(channel) for channel in data_channels]
    rows: list[dict[str, int]] = []
    prev = (samples[0] >> clk_bit) & 1
    for index, value in enumerate(samples[1:], start=1):
        cur = (value >> clk_bit) & 1
        if cur != prev:
            if (sample_edge == "rising" and cur == 1) or (sample_edge == "falling" and cur == 0):
                word = 0
                for bit, sample_bit in enumerate(sample_bits):
                    if (value >> sample_bit) & 1:
                        word |= 1 << bit
                rows.append({"start_sample": index, "end_sample": index, "value": word & ((1 << data_bits) - 1)})
            prev = cur
    return samplerate, len(samples), rows


def run_sigrok_parallel(
    sr_path: Path,
    *,
    clock_channel: str,
    data_channels: list[str],
    sample_edge: str,
    timeout: int,
) -> list[dict[str, int]]:
    decoder_parts = [f"parallel:clk={clock_channel}"]
    for bit, data_channel in enumerate(data_channels):
        decoder_parts.append(f"d{bit}={data_channel}")
    decoder_parts.append(f"clock_edge={sample_edge}")
    cp = subprocess.run(
        [
            "sigrok-cli",
            "-i",
            str(sr_path),
            "-P",
            ":".join(decoder_parts),
            "--protocol-decoder-samplenum",
        ],
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    text = (cp.stdout or "") + (cp.stderr or "")
    rows: list[dict[str, int]] = []
    for line in text.splitlines():
        match = re.search(r"(\d+)-(\d+)\s+parallel-\d+:\s+([0-9a-fA-F]+)", line)
        if match:
            rows.append({
                "start_sample": int(match.group(1)),
                "end_sample": int(match.group(2)),
                "value": int(match.group(3), 16),
            })
    if not rows:
        raise RuntimeError(f"sigrok parallel decoder produced no rows for {sr_path}\n{text}")
    return rows


def decode_sigrok_parallel(
    sr_path: Path,
    *,
    clock_channel: str,
    data_channels: list[str],
    sample_edge: str,
    data_bits: int,
    timeout: int,
) -> tuple[float, int, list[dict[str, int]]]:
    samplerate, _probes, sample_count = load_sr_metadata(sr_path)
    low_bits = min(data_bits, 8)
    high_bits = max(0, data_bits - low_bits)
    low_rows = run_sigrok_parallel(
        sr_path,
        clock_channel=clock_channel,
        data_channels=data_channels[:low_bits],
        sample_edge=sample_edge,
        timeout=timeout,
    )
    if high_bits:
        high_rows = run_sigrok_parallel(
            sr_path,
            clock_channel=clock_channel,
            data_channels=data_channels[low_bits:],
            sample_edge=sample_edge,
            timeout=timeout,
        )
    else:
        high_rows = [{"start_sample": row["start_sample"], "end_sample": row["end_sample"], "value": 0} for row in low_rows]

    count = min(len(low_rows), len(high_rows))
    mask = (1 << data_bits) - 1
    rows = []
    for idx in range(count):
        rows.append({
            "start_sample": low_rows[idx]["start_sample"],
            "end_sample": low_rows[idx]["end_sample"],
            "value": (low_rows[idx]["value"] | (high_rows[idx]["value"] << 8)) & mask,
        })
    return samplerate, sample_count, rows


def compare_words(
    words: list[int],
    expected: list[int],
    *,
    mask: int,
    max_align_skip: int,
) -> dict[str, object]:
    alignments = []
    for skip in range(min(max_align_skip, max(0, len(words) - 1)) + 1):
        for expected_start in range(max_align_skip + 1):
            checked = min(len(words) - skip, len(expected) - expected_start)
            errors = 0
            first_errors = []
            for idx in range(checked):
                got = words[skip + idx]
                want = expected[expected_start + idx] & mask
                if got != want:
                    errors += 1
                    if len(first_errors) < 16:
                        first_errors.append({
                            "index": idx,
                            "got": got,
                            "expected": want,
                            "xor": got ^ want,
                        })
            alignments.append({
                "skip_edges": skip,
                "expected_start": expected_start,
                "checked": checked,
                "errors": errors,
                "first_errors": first_errors,
            })
    return min(alignments, key=lambda row: (row["errors"], row["skip_edges"], row["expected_start"], -row["checked"]))


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify a captured custom waveform against a uint16 expected image.")
    parser.add_argument("sr", type=Path)
    parser.add_argument("--expected-bin", type=Path, required=True)
    parser.add_argument("--clock-channel", default="CH15")
    parser.add_argument("--data-channels", default="CH0,CH1,CH2,CH3,CH4,CH5,CH6,CH7,CH8,CH9,CH10,CH11,CH12,CH13,CH14")
    parser.add_argument("--sample-edge", choices=["rising", "falling"], default="rising")
    parser.add_argument("--data-bits", type=int, default=15)
    parser.add_argument("--max-align-skip", type=int, default=16)
    parser.add_argument("--decode-method", choices=["sigrok", "raw"], default="sigrok")
    parser.add_argument("--sigrok-timeout", type=int, default=60)
    args = parser.parse_args()

    expected = load_expected(args.expected_bin)
    data_channels = [item.strip() for item in args.data_channels.split(",") if item.strip()]
    if len(data_channels) != args.data_bits:
        raise SystemExit(f"--data-channels count must equal --data-bits ({args.data_bits})")

    if args.decode_method == "sigrok":
        samplerate, sample_count, rows = decode_sigrok_parallel(
            args.sr,
            clock_channel=args.clock_channel,
            data_channels=data_channels,
            sample_edge=args.sample_edge,
            data_bits=args.data_bits,
            timeout=args.sigrok_timeout,
        )
    else:
        samplerate, sample_count, rows = decode_raw_edges(
            args.sr,
            clock_channel=args.clock_channel,
            data_channels=data_channels,
            sample_edge=args.sample_edge,
            data_bits=args.data_bits,
        )

    mask = (1 << args.data_bits) - 1
    words = [row["value"] & mask for row in rows]
    best = compare_words(words, expected, mask=mask, max_align_skip=args.max_align_skip)

    csv_path = args.sr.with_suffix(".waveform_decode.csv")
    with csv_path.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=["index", "sample", "word", "expected", "pass"])
        writer.writeheader()
        skip = int(best["skip_edges"])
        expected_start = int(best["expected_start"])
        checked = int(best["checked"])
        for idx in range(checked):
            got = words[skip + idx]
            want = expected[expected_start + idx] & mask
            writer.writerow({
                "index": idx,
                "sample": rows[skip + idx]["start_sample"],
                "word": got,
                "expected": want,
                "pass": got == want,
            })

    result = {
        "sr": str(args.sr),
        "expected_bin": str(args.expected_bin),
        "samplerate_hz": samplerate,
        "sample_count": sample_count,
        "decode_method": args.decode_method,
        "clock_channel": args.clock_channel,
        "data_channels": data_channels,
        "sample_edge": args.sample_edge,
        "decoded_edges": len(words),
        "best_alignment": best,
        "first_words_hex": [f"0x{word:04x}" for word in words[:16]],
        "csv": str(csv_path),
        "pass": best["checked"] >= 16 and best["errors"] == 0,
    }
    json_path = args.sr.with_suffix(".waveform_verify.json")
    json_path.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))
    return 0 if result["pass"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
