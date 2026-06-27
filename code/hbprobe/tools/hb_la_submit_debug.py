#!/usr/bin/env python3
"""Debug product LA submitted raw-block boundaries.

This script is intentionally standalone. It does not import or call
hbprobe_bulk.py, and it does not apply byte-offset or bit-rotation
compensation. Offset scores are diagnostic only; pass/fail is based on the
natural offset-0 group-major decode.
"""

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

REQ_LA_STOP = 0x31
REQ_LA_PRLE_BENCH_CONFIG = 0x5D
REQ_LA_RAW_MEM_SET_CLOCK = 0x68
REQ_LA_SUBMIT_DEBUG_CONFIG = 0x79
REQ_LA_SUBMIT_DEBUG_START = 0x7A
REQ_LA_SUBMIT_DEBUG_INFO = 0x7B
REQ_LA_SUBMIT_DEBUG_READ = 0x7C
REQ_LA_SUBMIT_DEBUG_CLEAR = 0x7D

HBPROBE_LA_SUBMIT_DEBUG_MAGIC = 0x4C415344
HB_LA_RX_CLOCK_EXTERNAL = 1
HB_LA_RX_SAMPLE_EDGE_NEG = 0
HB_LA_RX_SAMPLE_EDGE_POS = 1
HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS = 8

INFO_FMT = "<IHH" + ("I" * 17) + "Q" + (
    "I" * (3 + HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS * 3))
INFO_SIZE = struct.calcsize(INFO_FMT)

INFO_KEYS = (
    "magic", "version", "state", "sample_rate_hz", "requested_blocks",
    "captured_blocks", "capture_bytes_per_block", "raw_block_bytes",
    "direct_payload_bytes", "direct_block_count", "captured_len",
    "captured", "overflow", "last_error", "direct_origin_valid",
    "direct_origin_offset", "first_sequence", "last_sequence",
    "first_submit_offset", "last_submit_offset", "bytes_observed",
    "partial_callback_count", "partial_min_bytes", "partial_max_bytes",
)


def ctrl_out(dev, request, value=0, index=0, timeout_ms=5000):
    dev.ctrl_transfer(CTRL_OUT, request, value, index, None, timeout=timeout_ms)


def ctrl_in(dev, request, length, value=0, index=0, timeout_ms=5000):
    data = dev.ctrl_transfer(CTRL_IN, request, value, index, length,
                             timeout=timeout_ms)
    return bytes(data)


def config_value(dev, request, selector, value, timeout_ms):
    w_value = ((int(selector) & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    ctrl_out(dev, request, w_value, w_index, timeout_ms)


def split_u32(value):
    value = int(value) & 0xFFFFFFFF
    return (value >> 16) & 0xFFFF, value & 0xFFFF


def find_device():
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        raise RuntimeError(f"HBProbe device not found: {VID:04x}:{PID:04x}")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


def parse_info(raw):
    if len(raw) != INFO_SIZE:
        raise RuntimeError(f"short submit-debug info: {len(raw)} != {INFO_SIZE}")
    values = struct.unpack(INFO_FMT, raw)
    info = dict(zip(INFO_KEYS, values[:len(INFO_KEYS)]))
    base = len(INFO_KEYS)
    max_blocks = HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS
    info["block_index"] = list(values[base:base + max_blocks])
    base += max_blocks
    info["sequence"] = list(values[base:base + max_blocks])
    base += max_blocks
    info["submit_offset"] = list(values[base:base + max_blocks])
    if info["magic"] != HBPROBE_LA_SUBMIT_DEBUG_MAGIC:
        raise RuntimeError(
            f"bad submit-debug magic: 0x{info['magic']:08x}")
    return info


def read_info(dev, timeout_ms):
    return parse_info(ctrl_in(dev, REQ_LA_SUBMIT_DEBUG_INFO, INFO_SIZE,
                              timeout_ms=timeout_ms))


def read_capture(dev, length, chunk_size, timeout_ms):
    out = bytearray()
    offset = 0
    while offset < length:
        chunk = min(chunk_size, length - offset)
        value, index = split_u32(offset)
        data = ctrl_in(dev, REQ_LA_SUBMIT_DEBUG_READ, chunk, value, index,
                       timeout_ms)
        if not data:
            raise RuntimeError(f"submit-debug read stopped at {offset}/{length}")
        out.extend(data)
        offset += len(data)
    return bytes(out)


def decode_group_major(raw):
    view = raw[:len(raw) & ~7]
    samples = []
    for group in range(len(view) // 8):
        group_bytes = view[group * 8:(group + 1) * 8]
        for sample_phase in range(4):
            word = 0
            for channel in range(16):
                pair = channel >> 1
                shift = ((channel & 1) << 2) + sample_phase
                if (group_bytes[pair] >> shift) & 1:
                    word |= 1 << channel
            samples.append(word)
    return samples


def counter16_score(samples, max_errors):
    errors = []
    bad = 0
    transition_mask = 0
    if len(samples) < 2:
        return {
            "samples": len(samples),
            "checked_edges": 0,
            "bad_edges": 0,
            "ok": False,
            "first": samples[0] if samples else None,
            "last": samples[-1] if samples else None,
            "transition_mask": 0,
            "errors": errors,
        }
    for index in range(1, len(samples)):
        prev = samples[index - 1] & 0xFFFF
        cur = samples[index] & 0xFFFF
        transition_mask |= (prev ^ cur) & 0xFFFF
        delta = (cur - prev) & 0xFFFF
        if delta != 1:
            bad += 1
            if len(errors) < max_errors:
                errors.append({
                    "index": index,
                    "prev": prev,
                    "actual": cur,
                    "expected": (prev + 1) & 0xFFFF,
                    "delta": delta,
                })
    return {
        "samples": len(samples),
        "checked_edges": len(samples) - 1,
        "bad_edges": bad,
        "ok": bad == 0,
        "first": samples[0] & 0xFFFF,
        "last": samples[-1] & 0xFFFF,
        "transition_mask": transition_mask,
        "errors": errors,
    }


def analyze_block(raw, max_errors):
    offset_scores = []
    for offset in range(8):
        samples = decode_group_major(raw[offset:])
        score = counter16_score(samples, max_errors)
        offset_scores.append({
            "offset": offset,
            "samples": score["samples"],
            "checked_edges": score["checked_edges"],
            "bad_edges": score["bad_edges"],
            "ok": score["ok"],
            "first": score["first"],
            "last": score["last"],
            "transition_mask": score["transition_mask"],
        })
    natural_samples = decode_group_major(raw)
    natural = counter16_score(natural_samples, max_errors)
    return {
        "natural": natural,
        "offset_scores": offset_scores,
        "preview_hex": [f"0x{value & 0xFFFF:04x}"
                        for value in natural_samples[:16]],
    }


def analyze_boundaries(results):
    boundaries = []
    ok = True
    for index in range(1, len(results)):
        prev = results[index - 1]["natural"]
        cur = results[index]["natural"]
        expected = None
        actual = None
        boundary_ok = False
        if prev["last"] is not None and cur["first"] is not None:
            expected = (int(prev["last"]) + 1) & 0xFFFF
            actual = int(cur["first"]) & 0xFFFF
            boundary_ok = actual == expected
        ok = ok and boundary_ok
        boundaries.append({
            "prev_capture_block": results[index - 1]["capture_block"],
            "next_capture_block": results[index]["capture_block"],
            "prev_sequence": results[index - 1]["sequence"],
            "next_sequence": results[index]["sequence"],
            "prev_raw_block_index": results[index - 1]["raw_block_index"],
            "next_raw_block_index": results[index]["raw_block_index"],
            "expected_first": expected,
            "actual_first": actual,
            "ok": boundary_ok,
        })
    return ok, boundaries


def set_clock(dev, args):
    if args.rx_clock != "external":
        raise RuntimeError("submit-debug script currently supports external RX clock only")
    sample_edge = (HB_LA_RX_SAMPLE_EDGE_NEG if args.rx_sample_edge == "neg"
                   else HB_LA_RX_SAMPLE_EDGE_POS)
    value = HB_LA_RX_CLOCK_EXTERNAL | (sample_edge << 2)
    ctrl_out(dev, REQ_LA_RAW_MEM_SET_CLOCK, value, args.rx_clk_gpio,
             args.timeout_ms)


def run_capture(args):
    dev = find_device()
    ctrl_out(dev, REQ_LA_STOP, timeout_ms=args.timeout_ms)
    ctrl_out(dev, REQ_LA_SUBMIT_DEBUG_CLEAR, timeout_ms=args.timeout_ms)
    set_clock(dev, args)
    config_value(dev, REQ_LA_SUBMIT_DEBUG_CONFIG, 1, args.blocks,
                 args.timeout_ms)
    config_value(dev, REQ_LA_SUBMIT_DEBUG_CONFIG, 2, args.bytes_per_block,
                 args.timeout_ms)
    if args.direct_payload_bytes:
        config_value(dev, REQ_LA_PRLE_BENCH_CONFIG, 5,
                     args.direct_payload_bytes, args.timeout_ms)

    value, index = split_u32(args.sample_rate_hz)
    ctrl_out(dev, REQ_LA_SUBMIT_DEBUG_START, value, index, args.timeout_ms)

    deadline = time.monotonic() + args.timeout_ms / 1000.0
    info = read_info(dev, args.timeout_ms)
    while not info["captured"] and time.monotonic() < deadline:
        time.sleep(0.01)
        info = read_info(dev, args.timeout_ms)
    if not info["captured"]:
        ctrl_out(dev, REQ_LA_STOP, timeout_ms=args.timeout_ms)
        raise RuntimeError(f"submit-debug capture timed out: {info}")

    raw = read_capture(dev, info["captured_len"], args.control_chunk_size,
                       args.timeout_ms)
    return info, raw


def write_json(path, payload):
    if not path:
        return
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n",
                          encoding="utf-8")


def write_raw(path, raw):
    if not path:
        return
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(raw)


def main():
    parser = argparse.ArgumentParser(
        description="Capture product post-warmup submitted raw blocks without compensation.")
    parser.add_argument("--sample-rate-hz", type=int, default=1_000_000)
    parser.add_argument("--rx-clock", choices=("external",), default="external")
    parser.add_argument("--rx-clk-gpio", type=int, default=16)
    parser.add_argument("--rx-sample-edge", choices=("neg", "pos"), default="neg")
    parser.add_argument("--blocks", type=int, default=3)
    parser.add_argument("--bytes-per-block", type=int, default=4096)
    parser.add_argument("--direct-payload-bytes", type=lambda value: int(value, 0),
                        default=0)
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("--control-chunk-size", type=int, default=4096)
    parser.add_argument("--max-errors", type=int, default=8)
    parser.add_argument("--raw-output")
    parser.add_argument("--json-output")
    parser.add_argument("--allow-natural-mismatch", action="store_true",
                        help="return success even if offset-0 natural decode fails")
    args = parser.parse_args()

    if args.blocks < 1 or args.blocks > HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS:
        raise SystemExit(
            f"--blocks must be 1..{HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS}")
    if args.bytes_per_block <= 0 or args.bytes_per_block % 8:
        raise SystemExit("--bytes-per-block must be a positive 8-byte multiple")
    if args.control_chunk_size <= 0 or args.control_chunk_size > 4096:
        raise SystemExit("--control-chunk-size must be 1..4096")

    info, raw = run_capture(args)
    block_bytes = int(info["capture_bytes_per_block"])
    results = []
    natural_ok = True
    for block in range(int(info["captured_blocks"])):
        start = block * block_bytes
        block_raw = raw[start:start + block_bytes]
        analysis = analyze_block(block_raw, args.max_errors)
        natural_ok = natural_ok and bool(analysis["natural"]["ok"])
        result = {
            "capture_block": block,
            "sequence": info["sequence"][block],
            "raw_block_index": info["block_index"][block],
            "submit_offset": info["submit_offset"][block],
            **analysis,
        }
        results.append(result)
    boundary_ok, boundaries = analyze_boundaries(results)

    summary = {
        "info": info,
        "blocks": results,
        "natural_ok": natural_ok,
        "boundary_ok": boundary_ok,
        "boundaries": boundaries,
        "note": (
            "Offset scores are diagnostic only. The script does not apply "
            "offset or rotation compensation."
        ),
    }
    write_raw(args.raw_output, raw)
    write_json(args.json_output, summary)

    print(
        "submit-debug:",
        f"captured={info['captured_blocks']}/{info['requested_blocks']}",
        f"bytes_per_block={info['capture_bytes_per_block']}",
        f"origin={info['direct_origin_valid']}:{info['direct_origin_offset']}",
        f"bytes_observed={info['bytes_observed']}",
        f"partial={info['partial_min_bytes']}/{info['partial_max_bytes']}",
        f"natural_ok={int(natural_ok)}",
        f"boundary_ok={int(boundary_ok)}",
    )
    for result in results:
        natural = result["natural"]
        best = min(result["offset_scores"],
                   key=lambda item: (item["bad_edges"], item["offset"]))
        print(
            "block:",
            f"capture={result['capture_block']}",
            f"seq={result['sequence']}",
            f"raw_block={result['raw_block_index']}",
            f"submit_offset={result['submit_offset']}",
            f"preview={','.join(result['preview_hex'][:8])}",
            f"natural_bad={natural['bad_edges']}/{natural['checked_edges']}",
            f"best_offset={best['offset']}",
            f"best_bad={best['bad_edges']}/{best['checked_edges']}",
        )
        if natural.get("errors"):
            print(" first_errors:", natural["errors"])
    for boundary in boundaries:
        expected = boundary["expected_first"]
        actual = boundary["actual_first"]
        expected_hex = "none" if expected is None else f"0x{expected:04x}"
        actual_hex = "none" if actual is None else f"0x{actual:04x}"
        print(
            "boundary:",
            f"{boundary['prev_capture_block']}->{boundary['next_capture_block']}",
            f"seq={boundary['prev_sequence']}->{boundary['next_sequence']}",
            f"raw={boundary['prev_raw_block_index']}->{boundary['next_raw_block_index']}",
            f"ok={1 if boundary['ok'] else 0}",
            f"expected={expected_hex}",
            f"actual={actual_hex}",
        )

    if (not natural_ok or not boundary_ok) and not args.allow_natural_mismatch:
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
