#!/usr/bin/env python3
"""Debug-only analyzer for product LA runtime BitScrambler channel-map output.

This is not a product validation script. It checks the product
hb_la_input debug capture path using the channel map reported by the device.

Host-side byte skipping, pair rotation, sample discard, or any other hidden
layout compensation is intentionally not implemented here. The device-reported
channel map is the only allowed decode authority.
"""

import argparse
import csv
import importlib.util
import json
import sys
import time
from pathlib import Path


def load_hbprobe_bulk():
    bulk_path = Path(__file__).with_name("hbprobe_bulk.py")
    spec = importlib.util.spec_from_file_location("hbprobe_bulk_debug_import",
                                                  bulk_path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


HB = load_hbprobe_bulk()


def decode_natural_order(raw):
    view = raw
    view = view[:len(view) & ~7]
    return HB.decode_la_reordered_block(view)


def validate_channel_map(channel_map):
    error = int(channel_map.get("error") or 0)
    if error:
        raise RuntimeError(f"device channel-map resolve failed: 0x{error:08x}")
    logical_to_physical = channel_map.get("logical_to_physical")
    if not isinstance(logical_to_physical, list) or len(logical_to_physical) != 16:
        raise RuntimeError("device channel map missing logical_to_physical[16]")


def logical_to_physical_samples(samples, channel_map):
    return [
        HB.remap_prle_logical_word_to_physical(value, channel_map)
        for value in samples
    ]


def score_invalid_logical_bits(samples, channel_map, max_errors):
    valid_mask = int(channel_map.get("valid_logical_mask") or 0xFFFF) & 0xFFFF
    errors = []
    bad = 0
    for index, value in enumerate(samples):
        invalid = (value & 0xFFFF) & ~valid_mask
        if invalid:
            bad += 1
            if len(errors) < max_errors:
                errors.append({
                    "index": index,
                    "actual": value & 0xFFFF,
                    "invalid_bits": invalid,
                })
    return {
        "ok": bad == 0,
        "valid_logical_mask": valid_mask,
        "bad_samples": bad,
        "errors": errors,
    }


def trim_samples(samples, trim_head, trim_tail):
    end = len(samples) - trim_tail if trim_tail else len(samples)
    if end < trim_head:
        return []
    return samples[trim_head:end]


def score_counter16(samples, max_errors):
    errors = []
    if len(samples) < 2:
        return {
            "ok": False,
            "checked_edges": 0,
            "bad_edges": 0,
            "first": samples[0] if samples else None,
            "last": samples[-1] if samples else None,
            "errors": errors,
        }
    bad = 0
    transition_mask = 0
    for index in range(1, len(samples)):
        prev = samples[index - 1] & 0xFFFF
        cur = samples[index] & 0xFFFF
        delta = (cur - prev) & 0xFFFF
        transition_mask |= (cur ^ prev) & 0xFFFF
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
        "ok": bad == 0,
        "checked_edges": len(samples) - 1,
        "bad_edges": bad,
        "first": samples[0] & 0xFFFF,
        "last": samples[-1] & 0xFFFF,
        "transition_mask": transition_mask,
        "errors": errors,
    }


def score_walking16(samples, max_errors):
    errors = []
    bad = 0
    transition_mask = 0
    for index, value in enumerate(samples):
        value &= 0xFFFF
        if value == 0 or (value & (value - 1)) != 0:
            bad += 1
            if len(errors) < max_errors:
                errors.append({
                    "index": index,
                    "kind": "not_onehot",
                    "actual": value,
                })
        if index > 0:
            prev = samples[index - 1] & 0xFFFF
            expected = ((prev << 1) & 0xFFFF) or 1
            transition_mask |= (value ^ prev) & 0xFFFF
            if value != expected:
                bad += 1
                if len(errors) < max_errors:
                    errors.append({
                        "index": index,
                        "kind": "step",
                        "prev": prev,
                        "actual": value,
                        "expected": expected,
                    })
    return {
        "ok": len(samples) > 0 and bad == 0,
        "checked_samples": len(samples),
        "bad_count": bad,
        "first": samples[0] & 0xFFFF if samples else None,
        "last": samples[-1] & 0xFFFF if samples else None,
        "transition_mask": transition_mask,
        "errors": errors,
    }


def score_samples(samples, pattern, trim_head, trim_tail, max_errors):
    scored_samples = trim_samples(samples, trim_head, trim_tail)
    if pattern == "counter16":
        score = score_counter16(scored_samples, max_errors)
    elif pattern == "walking16":
        score = score_walking16(scored_samples, max_errors)
    else:
        raise ValueError(f"unsupported pattern: {pattern}")
    score["trim_head"] = trim_head
    score["trim_tail"] = trim_tail
    score["scored_samples"] = len(scored_samples)
    return score


def read_device_channel_map(dev, args):
    channel_map = HB.ctrl_la_prle_channel_map(dev, args.timeout_ms)
    validate_channel_map(channel_map)
    return channel_map


def capture_product_debug(args):
    dev = HB.find_device(HB.INTERFACE_LA, claim=False, configure=False)
    channel_map = read_device_channel_map(dev, args)
    HB.ctrl_la_debug_capture_clear(dev)
    HB.ctrl_la_raw_mem_set_clock(dev, args.rx_clock, args.rx_clk_gpio,
                                 args.rx_sample_edge)
    HB.ctrl_la_debug_capture_start(dev, args.sample_rate_hz)
    deadline = time.perf_counter() + args.timeout_ms / 1000.0
    info = HB.ctrl_la_debug_capture_info(dev)
    while not info["captured"] and time.perf_counter() < deadline:
        time.sleep(0.01)
        info = HB.ctrl_la_debug_capture_info(dev)
    if not info["captured"]:
        raise RuntimeError(f"product debug capture timed out: {info}")
    raw = HB.read_la_debug_capture(dev, info["captured_len"],
                                   args.control_chunk_size)
    return info, raw, channel_map


def read_input_with_device_map(args):
    dev = HB.find_device(HB.INTERFACE_LA, claim=False, configure=False)
    channel_map = read_device_channel_map(dev, args)
    return Path(args.input).read_bytes(), channel_map


def write_decoded_csv(path, logical_samples, physical_samples):
    with open(path, "w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow(["index", "logical_sample_hex", "physical_sample_hex"])
        for index, value in enumerate(logical_samples):
            physical = physical_samples[index]
            writer.writerow([
                index,
                f"0x{value & 0xFFFF:04x}",
                f"0x{physical & 0xFFFF:04x}",
            ])


def main():
    parser = argparse.ArgumentParser(
        description=(
            "Debug-only product runtime channel-map analyzer. "
            "Host byte skipping and pair rotation are forbidden; decode uses "
            "only the device-reported channel map."))
    parser.add_argument("--input", help="analyze an existing raw capture")
    parser.add_argument("--capture", action="store_true",
                        help="capture through product LA debug path first")
    parser.add_argument("--sample-rate-hz", type=int, default=1000000)
    parser.add_argument("--rx-clock", choices=("internal", "external"),
                        default="external")
    parser.add_argument("--rx-clk-gpio", type=int, default=47)
    parser.add_argument("--rx-sample-edge", choices=("neg", "pos"),
                        default="pos")
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("--control-chunk-size", type=int, default=4096)
    parser.add_argument("--pattern", choices=("counter16", "walking16"),
                        required=True)
    parser.add_argument("--trim-head-samples", type=int, default=0)
    parser.add_argument("--trim-tail-samples", type=int, default=4)
    parser.add_argument("--max-errors", type=int, default=8)
    parser.add_argument("--raw-output")
    parser.add_argument("--decoded-output")
    parser.add_argument("--json-output")
    args = parser.parse_args()

    if not args.capture and not args.input:
        raise SystemExit("provide --capture or --input")

    info = None
    if args.capture:
        info, raw, channel_map = capture_product_debug(args)
    else:
        raw, channel_map = read_input_with_device_map(args)

    if args.raw_output:
        Path(args.raw_output).write_bytes(raw)

    logical_samples = decode_natural_order(raw)
    physical_samples = logical_to_physical_samples(logical_samples, channel_map)
    pattern_score = score_samples(physical_samples, args.pattern,
                                  args.trim_head_samples,
                                  args.trim_tail_samples,
                                  args.max_errors)
    map_score = score_invalid_logical_bits(logical_samples, channel_map,
                                           args.max_errors)
    ok = bool(pattern_score["ok"] and map_score["ok"])

    if args.decoded_output:
        write_decoded_csv(args.decoded_output, logical_samples,
                          physical_samples)

    result = {
        "capture_info": info,
        "raw_len": len(raw),
        "pattern": args.pattern,
        "decode_rule": (
            "natural BitScrambler output order; no host layout compensation; "
            "device channel map is authoritative"),
        "channel_map": channel_map,
        "trim_head_samples": args.trim_head_samples,
        "trim_tail_samples": args.trim_tail_samples,
        "sample_count": len(logical_samples),
        "logical_preview_hex": [
            f"0x{value & 0xFFFF:04x}" for value in logical_samples[:16]
        ],
        "physical_preview_hex": [
            f"0x{value & 0xFFFF:04x}" for value in physical_samples[:16]
        ],
        "pattern_score": pattern_score,
        "map_score": map_score,
        "ok": ok,
    }
    if args.json_output:
        Path(args.json_output).write_text(json.dumps(result, indent=2),
                                          encoding="utf-8")

    print("runtime-format-debug:")
    if info is not None:
        print(f"  capture={info}")
    print(f"  raw_len={len(raw)} pattern={args.pattern} samples={len(logical_samples)}")
    print(
        "  channel_map "
        f"version={channel_map.get('map_version')} "
        f"valid_logical=0x{int(channel_map.get('valid_logical_mask') or 0):04x} "
        f"raw_pair=0x{int(channel_map.get('raw_pair_mask') or 0):02x} "
        f"logical_to_physical={channel_map.get('logical_to_physical')}")
    bad = pattern_score.get("bad_edges", pattern_score.get("bad_count", 0))
    print(f"  pattern bad={bad} ok={pattern_score['ok']}")
    print(
        "  map "
        f"invalid_logical_bad={map_score['bad_samples']} "
        f"ok={map_score['ok']}")
    print("  logical_preview:", " ".join(result["logical_preview_hex"]))
    print("  physical_preview:", " ".join(result["physical_preview_hex"]))
    first_errors = pattern_score["errors"] or map_score["errors"]
    if first_errors:
        print("  first_errors:", json.dumps(first_errors, ensure_ascii=False))
    if not ok:
        sys.exit(1)


if __name__ == "__main__":
    main()
