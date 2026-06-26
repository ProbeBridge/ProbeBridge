#!/usr/bin/env python3
"""Capture raw 16-bit PARLIO RX samples before BitScrambler and check lanes.

This tool intentionally does not import hbprobe_bulk.py. It validates the
PARLIO RX-only debug path independently from the product capture host path.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from pathlib import Path

import usb.core


VID = 0x0D28
PID = 0x0205
CTRL_OUT = 0x40
CTRL_IN = 0xC0


REQ_LA_PARLIO_RAW_DEBUG_CONFIG = 0x6A
REQ_LA_PARLIO_RAW_DEBUG_START = 0x6B
REQ_LA_PARLIO_RAW_DEBUG_INFO = 0x6C
REQ_LA_PARLIO_RAW_DEBUG_READ = 0x6D
REQ_LA_PARLIO_RAW_DEBUG_CLEAR = 0x6E

INFO_FMT = "<IHH" + ("I" * 16)
INFO_MAGIC = 0x4C415244
MAX_READ = 4096
RAW_BLOCK_BYTES = 32256
WINDOWS_RX_CLK_GPIO = 47
MACOS_RX_CLK_GPIO = 16


def resolve_pinmap(name: str) -> str:
    if name == "auto":
        return "windows" if sys.platform.startswith("win") else "macos"
    return name


def default_rx_clk_gpio(pinmap: str) -> int:
    return WINDOWS_RX_CLK_GPIO if pinmap == "windows" else MACOS_RX_CLK_GPIO


def ctrl_config(dev, selector: int, value: int, timeout_ms: int) -> None:
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PARLIO_RAW_DEBUG_CONFIG,
                      w_value, w_index, None, timeout_ms)


def ctrl_start(dev, sample_rate_hz: int, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PARLIO_RAW_DEBUG_START,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None, timeout_ms)


def ctrl_info(dev, timeout_ms: int) -> dict[str, int]:
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_PARLIO_RAW_DEBUG_INFO,
                                  0, 0, struct.calcsize(INFO_FMT),
                                  timeout_ms))
    values = struct.unpack(INFO_FMT, raw)
    keys = (
        "magic", "version", "state", "sample_rate_hz",
        "requested_samples", "captured_samples", "captured_bytes",
        "done", "overflow", "stop_requested", "last_error", "rx_clk_gpio",
        "sample_edge", "data_width", "buffer_bytes", "bytes_observed",
        "partial_callback_count", "partial_min_bytes", "partial_max_bytes",
    )
    info = dict(zip(keys, values))
    if info["magic"] != INFO_MAGIC:
        raise RuntimeError(f"bad raw debug info magic: 0x{info['magic']:08x}")
    return info


def ctrl_read(dev, offset: int, length: int, timeout_ms: int) -> bytes:
    return bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_PARLIO_RAW_DEBUG_READ,
                                   (offset >> 16) & 0xFFFF,
                                   offset & 0xFFFF, length, timeout_ms))


def ctrl_clear(dev, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PARLIO_RAW_DEBUG_CLEAR,
                      0, 0, None, timeout_ms)


def find_device():
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        raise RuntimeError(f"HBProbe device not found: {VID:04x}:{PID:04x}")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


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


def analyze_counter16_block(samples: list[int]) -> dict[str, object]:
    check = analyze_counter16(samples, 0)
    return {
        "samples": len(samples),
        "first": samples[0] if samples else None,
        "last": samples[-1] if samples else None,
        "checked_edges": check["checked_edges"],
        "bad_edges": check["bad_edges"],
        "first_bad_edge": check["first_bad_edge"],
    }


def analyze_raw_blocks(raw: bytes) -> dict[str, object]:
    blocks = []
    boundaries = []
    block_count = (len(raw) + RAW_BLOCK_BYTES - 1) // RAW_BLOCK_BYTES
    prev_last = None
    for block_index in range(block_count):
        start = block_index * RAW_BLOCK_BYTES
        end = min(start + RAW_BLOCK_BYTES, len(raw))
        samples = unpack_u16(raw[start:end])
        block = analyze_counter16_block(samples)
        block["index"] = block_index
        block["byte_offset"] = start
        block["bytes"] = end - start
        blocks.append(block)
        if prev_last is not None and samples:
            expected = (prev_last + 1) & 0xFFFF
            actual = samples[0] & 0xFFFF
            boundaries.append({
                "prev_block": block_index - 1,
                "next_block": block_index,
                "ok": actual == expected,
                "expected": expected,
                "actual": actual,
            })
        if samples:
            prev_last = samples[-1] & 0xFFFF
    return {
        "raw_block_bytes": RAW_BLOCK_BYTES,
        "samples_per_full_block": RAW_BLOCK_BYTES // 2,
        "blocks": blocks,
        "boundaries": boundaries,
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


def print_summary(info: dict[str, int], result: dict[str, object],
                  block_result: dict[str, object]) -> None:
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
        f"partial={info['partial_min_bytes']}/{info['partial_max_bytes']}",
        f"callbacks={info['partial_callback_count']}",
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
    for block in block_result["blocks"]:
        print(
            "raw_block:",
            f"index={block['index']}",
            f"byte_offset={block['byte_offset']}",
            f"bytes={block['bytes']}",
            f"samples={block['samples']}",
            f"bad={block['bad_edges']}/{block['checked_edges']}",
            f"first=0x{block['first']:04x}" if block["first"] is not None else "first=None",
            f"last=0x{block['last']:04x}" if block["last"] is not None else "last=None",
            f"first_bad={block['first_bad_edge']}",
        )
    for boundary in block_result["boundaries"]:
        print(
            "raw_boundary:",
            f"{boundary['prev_block']}->{boundary['next_block']}",
            f"ok={1 if boundary['ok'] else 0}",
            f"expected=0x{boundary['expected']:04x}",
            f"actual=0x{boundary['actual']:04x}",
        )


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sample-rate-hz", type=int, default=1_000_000)
    parser.add_argument("--samples", type=int, default=65536)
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

    dev = find_device()
    ctrl_clear(dev, args.timeout_ms)
    ctrl_config(dev, 1, args.samples, args.timeout_ms)
    ctrl_config(dev, 2, args.rx_clk_gpio, args.timeout_ms)
    ctrl_config(dev, 3, 0 if args.rx_sample_edge == "neg" else 1, args.timeout_ms)
    ctrl_config(dev, 4, 16, args.timeout_ms)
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
    block_result = analyze_raw_blocks(raw)
    print_summary(info, result, block_result)
    if args.json_output:
        out = {
            "info": info,
            "analysis": result,
            "raw_block_analysis": block_result,
        }
        Path(args.json_output).write_text(json.dumps(out, indent=2, sort_keys=True) + "\n")
    ctrl_clear(dev, args.timeout_ms)


if __name__ == "__main__":
    main()
