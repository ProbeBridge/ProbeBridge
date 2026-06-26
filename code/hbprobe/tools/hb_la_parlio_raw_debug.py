#!/usr/bin/env python3
"""Capture raw 16-bit PARLIO RX samples before BitScrambler and check lanes."""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import hbprobe_bulk as hb  # noqa: E402


REQ_LA_PARLIO_RAW_DEBUG_CONFIG = 0x6A
REQ_LA_PARLIO_RAW_DEBUG_START = 0x6B
REQ_LA_PARLIO_RAW_DEBUG_INFO = 0x6C
REQ_LA_PARLIO_RAW_DEBUG_READ = 0x6D
REQ_LA_PARLIO_RAW_DEBUG_CLEAR = 0x6E

INFO_FMT = "<IHH" + ("I" * 11)
INFO_MAGIC = 0x4C415244
MAX_READ = 4096
WINDOWS_RX_CLK_GPIO = 47
MACOS_RX_CLK_GPIO = 16


def resolve_pinmap(name: str) -> str:
    if name == "auto":
        return "windows" if sys.platform.startswith("win") else "macos"
    return name


def default_rx_clk_gpio(pinmap: str) -> int:
    return WINDOWS_RX_CLK_GPIO if pinmap == "windows" else MACOS_RX_CLK_GPIO


def ctrl_config(dev, selector: int, value: int) -> None:
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(hb.CTRL_OUT, REQ_LA_PARLIO_RAW_DEBUG_CONFIG,
                      w_value, w_index, None)


def ctrl_start(dev, sample_rate_hz: int, timeout_ms: int) -> None:
    dev.ctrl_transfer(hb.CTRL_OUT, REQ_LA_PARLIO_RAW_DEBUG_START,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None, timeout_ms)


def ctrl_info(dev, timeout_ms: int) -> dict[str, int]:
    raw = bytes(dev.ctrl_transfer(hb.CTRL_IN, REQ_LA_PARLIO_RAW_DEBUG_INFO,
                                  0, 0, struct.calcsize(INFO_FMT),
                                  timeout_ms))
    values = struct.unpack(INFO_FMT, raw)
    keys = (
        "magic", "version", "state", "sample_rate_hz",
        "requested_samples", "captured_samples", "captured_bytes",
        "done", "overflow", "last_error", "rx_clk_gpio", "sample_edge",
        "data_width", "buffer_bytes",
    )
    info = dict(zip(keys, values))
    if info["magic"] != INFO_MAGIC:
        raise RuntimeError(f"bad raw debug info magic: 0x{info['magic']:08x}")
    return info


def ctrl_read(dev, offset: int, length: int, timeout_ms: int) -> bytes:
    return bytes(dev.ctrl_transfer(hb.CTRL_IN, REQ_LA_PARLIO_RAW_DEBUG_READ,
                                   (offset >> 16) & 0xFFFF,
                                   offset & 0xFFFF, length, timeout_ms))


def ctrl_clear(dev, timeout_ms: int) -> None:
    dev.ctrl_transfer(hb.CTRL_OUT, REQ_LA_PARLIO_RAW_DEBUG_CLEAR,
                      0, 0, None, timeout_ms)


def read_capture(dev, byte_count: int, timeout_ms: int) -> bytes:
    out = bytearray()
    offset = 0
    while offset < byte_count:
        chunk = ctrl_read(dev, offset, min(MAX_READ, byte_count - offset),
                          timeout_ms)
        if not chunk:
            break
        out.extend(chunk)
        offset += len(chunk)
    if len(out) != byte_count:
        raise RuntimeError(f"short raw debug read: expected {byte_count}, got {len(out)}")
    return bytes(out)


def unpack_u16(data: bytes) -> list[int]:
    data = data[:len(data) & ~1]
    if not data:
        return []
    return list(struct.unpack("<" + "H" * (len(data) // 2), data))


def gray_to_binary(value: int) -> int:
    value &= 0xFFFF
    shift = value >> 1
    while shift:
        value ^= shift
        shift >>= 1
    return value & 0xFFFF


def transition_summary(samples: list[int]) -> dict[str, object]:
    transition_counts = [0] * 16
    ones_counts = [0] * 16
    transition_mask = 0
    for sample in samples:
        for bit in range(16):
            ones_counts[bit] += (sample >> bit) & 1
    for prev, cur in zip(samples, samples[1:]):
        diff = (prev ^ cur) & 0xFFFF
        transition_mask |= diff
        for bit in range(16):
            transition_counts[bit] += (diff >> bit) & 1
    ranked = sorted(range(16), key=lambda bit: transition_counts[bit],
                    reverse=True)
    return {
        "transition_mask": transition_mask,
        "transition_counts": transition_counts,
        "ones_counts": ones_counts,
        "counter_transition_rank": ranked,
    }


def analyze_counter16(samples: list[int], discard: int) -> dict[str, int]:
    view = samples[discard:]
    bad = 0
    first_bad = -1
    for idx, (prev, cur) in enumerate(zip(view, view[1:]), start=discard):
        if ((prev + 1) & 0xFFFF) != cur:
            bad += 1
            if first_bad < 0:
                first_bad = idx
    return {
        "checked_edges": max(0, len(view) - 1),
        "bad_edges": bad,
        "first_bad_edge": first_bad,
    }


def analyze_gray16(samples: list[int], discard: int) -> dict[str, int]:
    view = samples[discard:]
    bad_step = 0
    bad_hamming = 0
    first_bad = -1
    decoded = [gray_to_binary(sample) for sample in view]
    for idx, (prev_raw, cur_raw) in enumerate(zip(view, view[1:]), start=discard):
        if ((prev_raw ^ cur_raw) & 0xFFFF).bit_count() != 1:
            bad_hamming += 1
    for idx, (prev, cur) in enumerate(zip(decoded, decoded[1:]), start=discard):
        if ((prev + 1) & 0xFFFF) != cur:
            bad_step += 1
            if first_bad < 0:
                first_bad = idx
    return {
        "checked_edges": max(0, len(view) - 1),
        "bad_gray_hamming_edges": bad_hamming,
        "bad_decoded_counter_edges": bad_step,
        "first_bad_edge": first_bad,
    }


def analyze_walking16(samples: list[int], discard: int) -> dict[str, int]:
    view = samples[discard:]
    bad_onehot = 0
    bad_step = 0
    first_bad = -1
    for idx, value in enumerate(view, start=discard):
        if value == 0 or (value & (value - 1)) != 0:
            bad_onehot += 1
            if first_bad < 0:
                first_bad = idx
    for idx, (prev, cur) in enumerate(zip(view, view[1:]), start=discard):
        expected = 1 if prev == 0x8000 else ((prev << 1) & 0xFFFF)
        if cur != expected:
            bad_step += 1
            if first_bad < 0:
                first_bad = idx
    return {
        "checked_samples": len(view),
        "bad_onehot_samples": bad_onehot,
        "checked_edges": max(0, len(view) - 1),
        "bad_step_edges": bad_step,
        "first_bad": first_bad,
    }


def analyze_static16(samples: list[int], discard: int, value: int) -> dict[str, int]:
    view = samples[discard:]
    bad = 0
    first_bad = -1
    expected = value & 0xFFFF
    for idx, sample in enumerate(view, start=discard):
        if sample != expected:
            bad += 1
            if first_bad < 0:
                first_bad = idx
    return {
        "checked_samples": len(view),
        "bad_samples": bad,
        "first_bad": first_bad,
        "expected": expected,
    }


def analyze(samples: list[int], args: argparse.Namespace) -> dict[str, object]:
    result: dict[str, object] = {
        "sample_count": len(samples),
        "preview": samples[:args.preview_samples],
    }
    result.update(transition_summary(samples))
    if args.pattern == "counter16":
        result["pattern_check"] = analyze_counter16(samples, args.discard_samples)
    elif args.pattern == "gray16":
        result["pattern_check"] = analyze_gray16(samples, args.discard_samples)
    elif args.pattern == "walking16":
        result["pattern_check"] = analyze_walking16(samples, args.discard_samples)
    elif args.pattern == "static16":
        result["pattern_check"] = analyze_static16(
            samples, args.discard_samples, int(args.static_value, 0))
    return result


def print_summary(info: dict[str, int], result: dict[str, object]) -> None:
    preview = " ".join(f"0x{value:04x}" for value in result["preview"])
    print(
        "parlio-raw-debug:",
        f"rate={info['sample_rate_hz']}",
        f"samples={info['captured_samples']}/{info['requested_samples']}",
        f"bytes={info['captured_bytes']}",
        f"clk_gpio={info['rx_clk_gpio']}",
        f"edge={'neg' if info['sample_edge'] == 0 else 'pos'}",
        f"done={info['done']}",
        f"overflow={info['overflow']}",
        f"err=0x{info['last_error']:08x}",
    )
    print(f"preview: {preview}")
    print(f"transition_mask=0x{int(result['transition_mask']):04x}")
    print(
        "counter_transition_rank:",
        ",".join(str(bit) for bit in result["counter_transition_rank"]),
    )
    print(
        "transition_counts:",
        ",".join(str(v) for v in result["transition_counts"]),
    )
    if "pattern_check" in result:
        print("pattern_check:", json.dumps(result["pattern_check"], sort_keys=True))


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sample-rate-hz", type=int, default=1_000_000)
    parser.add_argument("--samples", type=int, default=4096)
    parser.add_argument("--pinmap", choices=("auto", "windows", "macos"), default="auto")
    parser.add_argument("--rx-clk-gpio", type=int)
    parser.add_argument("--rx-sample-edge", choices=("neg", "pos"), default="neg")
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("--discard-samples", type=int, default=0)
    parser.add_argument("--preview-samples", type=int, default=32)
    parser.add_argument("--pattern",
                        choices=("none", "counter16", "gray16", "walking16", "static16"),
                        default="counter16")
    parser.add_argument("--static-value", default="0x0000")
    parser.add_argument("--raw-output", default="")
    parser.add_argument("--json-output", default="")
    args = parser.parse_args()

    pinmap = resolve_pinmap(args.pinmap)
    if args.rx_clk_gpio is None:
        args.rx_clk_gpio = default_rx_clk_gpio(pinmap)

    dev = hb.find_device(hb.INTERFACE_LA, claim=False, configure=False)
    ctrl_clear(dev, args.timeout_ms)
    ctrl_config(dev, 1, args.samples)
    ctrl_config(dev, 2, args.rx_clk_gpio)
    ctrl_config(dev, 3, 0 if args.rx_sample_edge == "neg" else 1)
    ctrl_config(dev, 4, 16)
    ctrl_start(dev, args.sample_rate_hz, args.timeout_ms)

    deadline = time.monotonic() + args.timeout_ms / 1000.0
    info = ctrl_info(dev, args.timeout_ms)
    while not info["done"] and time.monotonic() < deadline:
        time.sleep(0.01)
        info = ctrl_info(dev, args.timeout_ms)
    if not info["done"]:
        raise RuntimeError(f"raw debug capture timed out: {info}")

    raw = read_capture(dev, int(info["captured_bytes"]), args.timeout_ms)
    if args.raw_output:
        Path(args.raw_output).write_bytes(raw)
    samples = unpack_u16(raw)
    result = analyze(samples, args)
    print_summary(info, result)
    if args.json_output:
        out = {
            "info": info,
            "analysis": result,
        }
        Path(args.json_output).write_text(json.dumps(out, indent=2, sort_keys=True) + "\n")
    ctrl_clear(dev, args.timeout_ms)


if __name__ == "__main__":
    main()
