#!/usr/bin/env python3
"""Debug-only product LA BitScrambler channel-map validator.

This is a Gate 3.7 debug tool. It configures the product LA channel map through
existing device control requests, captures the product input debug raw block,
and validates it using only the channel map reported by the device.

Host-side byte skipping, pair rotation, sample discard, or hidden layout
compensation is not allowed here.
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

CASES = {
    "identity-full": {
        "enabled": 0xFFFF,
        "raw": 0x0000,
        "description": "all channels enabled, all mix policy",
    },
    "all-raw-full": {
        "enabled": 0xFFFF,
        "raw": 0xFFFF,
        "description": "all channels enabled, all raw policy",
    },
    "raw-high-mix-low": {
        "enabled": 0xFFFF,
        "raw": 0xFF00,
        "description": "raw channels 8..15 precede mix channels 0..7",
    },
    "sparse-even": {
        "enabled": 0xC3A5,
        "raw": 0x8001,
        "description": "8 enabled physical channels, even raw subset",
    },
    "sparse-odd": {
        "enabled": 0xC1A5,
        "raw": 0x8021,
        "description": "7 enabled physical channels, odd raw subset with padding lane",
    },
}


def parse_mask(value, name):
    if value is None:
        return None
    text = str(value).strip()
    if not text:
        raise SystemExit(f"{name} must not be empty")
    if text.lower().startswith("0x"):
        return int(text, 0) & 0xFFFF
    mask = 0
    for token in text.split(","):
        token = token.strip()
        if not token:
            continue
        ch = int(token, 0)
        if ch < 0 or ch >= 16:
            raise SystemExit(f"{name} channel {ch} outside physical D0..D15")
        mask |= 1 << ch
    return mask & 0xFFFF


def mask_channels(mask):
    return [ch for ch in range(16) if mask & (1 << ch)]


def append_lane(lanes, physical):
    if len(lanes) >= 16:
        raise ValueError("channel map has more than 16 logical lanes")
    lanes.append(int(physical) if physical is not None else 0xFF)


def expected_map(enabled, raw):
    enabled &= 0xFFFF
    raw &= enabled
    if enabled == 0:
        raise ValueError("enabled mask is empty")
    mix = enabled & ~raw
    lanes = []
    valid = 0
    padding = 0
    physical_to_logical = [0xFF] * 16

    for ch in mask_channels(raw):
        append_lane(lanes, ch)

    if len(lanes) & 1:
        if enabled.bit_count() >= 16 and mix:
            stolen = mask_channels(mix)[0]
            mix &= ~(1 << stolen)
            raw |= 1 << stolen
            append_lane(lanes, stolen)
        else:
            append_lane(lanes, None)

    raw_pairs = len(lanes) // 2

    for ch in mask_channels(mix):
        append_lane(lanes, ch)

    while len(lanes) < 2 or (len(lanes) & 1):
        append_lane(lanes, None)

    if len(lanes) > 16:
        raise ValueError("resolved channel map exceeds 16 logical lanes")

    logical_to_physical = lanes + [0xFF] * (16 - len(lanes))
    for logical, physical in enumerate(logical_to_physical):
        if 0 <= physical < 16:
            valid |= 1 << logical
            physical_to_logical[physical] = logical
        elif logical < len(lanes):
            padding |= 1 << logical

    raw_pair_mask = (1 << raw_pairs) - 1 if raw_pairs else 0
    return {
        "requested_enabled_mask": enabled,
        "requested_raw_mask": raw,
        "resolved_enabled_mask": enabled,
        "resolved_raw_mask": raw,
        "valid_logical_mask": valid,
        "padding_logical_mask": padding,
        "active_channels": len(lanes),
        "raw_pair_mask": raw_pair_mask,
        "logical_to_physical": logical_to_physical,
        "physical_to_logical": physical_to_logical,
    }


def compare_channel_map(actual, expected, max_errors):
    fields = (
        "requested_enabled_mask", "requested_raw_mask",
        "resolved_enabled_mask", "resolved_raw_mask",
        "valid_logical_mask", "padding_logical_mask",
        "active_channels", "raw_pair_mask",
    )
    errors = []
    for field in fields:
        if int(actual.get(field) or 0) != int(expected[field]):
            errors.append({
                "field": field,
                "actual": int(actual.get(field) or 0),
                "expected": int(expected[field]),
            })
    for field in ("logical_to_physical", "physical_to_logical"):
        actual_list = [int(v) for v in actual.get(field, [])]
        if actual_list != expected[field]:
            errors.append({
                "field": field,
                "actual": actual_list,
                "expected": expected[field],
            })
    return {
        "ok": not errors,
        "errors": errors[:max_errors],
        "error_count": len(errors),
    }


def validate_device_map(channel_map):
    error = int(channel_map.get("error") or 0)
    if error:
        raise RuntimeError(f"device channel-map resolve failed: 0x{error:08x}")
    l2p = channel_map.get("logical_to_physical")
    if not isinstance(l2p, list) or len(l2p) != 16:
        raise RuntimeError("device channel map missing logical_to_physical[16]")


def decode_natural_order(raw):
    view = raw[:len(raw) & ~7]
    return HB.decode_la_reordered_block(view)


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
        "bad_samples": bad,
        "valid_logical_mask": valid_mask,
        "errors": errors,
    }


def trim_samples(samples, trim_tail):
    if trim_tail <= 0:
        return samples
    if trim_tail >= len(samples):
        return []
    return samples[:-trim_tail]


def score_counter_masked(samples, enabled_mask, max_errors):
    mask = enabled_mask & 0xFFFF
    samples = [value & mask for value in samples]
    if len(samples) < 2:
        return {
            "ok": False,
            "bad_edges": 0,
            "checked_edges": 0,
            "errors": [],
        }

    first = samples[0]
    candidates = [base for base in range(0x10000) if (base & mask) == first]
    best = None
    for base in candidates:
        bad = 0
        errors = []
        for index, actual in enumerate(samples):
            expected = (base + index) & mask
            if actual != expected:
                bad += 1
                if len(errors) < max_errors:
                    errors.append({
                        "index": index,
                        "actual": actual,
                        "expected": expected,
                        "base": base,
                    })
        candidate = (bad, base, errors)
        if best is None or candidate[0] < best[0]:
            best = candidate
            if bad == 0:
                break

    bad, base, errors = best
    return {
        "ok": bad == 0,
        "bad_edges": bad,
        "checked_edges": len(samples),
        "enabled_mask": mask,
        "inferred_base": base,
        "first": samples[0],
        "last": samples[-1],
        "errors": errors,
    }


def score_walking_masked(samples, enabled_mask, max_errors):
    mask = enabled_mask & 0xFFFF
    samples = [value & mask for value in samples]
    best = None
    for phase in range(16):
        bad = 0
        errors = []
        for index, actual in enumerate(samples):
            expected = (1 << ((phase + index) & 15)) & mask
            if actual != expected:
                bad += 1
                if len(errors) < max_errors:
                    errors.append({
                        "index": index,
                        "actual": actual,
                        "expected": expected,
                        "phase": phase,
                    })
        candidate = (bad, phase, errors)
        if best is None or candidate[0] < best[0]:
            best = candidate
            if bad == 0:
                break
    bad, phase, errors = best
    return {
        "ok": bad == 0,
        "bad_count": bad,
        "checked_samples": len(samples),
        "enabled_mask": mask,
        "inferred_phase": phase,
        "first": samples[0] if samples else None,
        "last": samples[-1] if samples else None,
        "errors": errors,
    }


def score_pattern(samples, pattern, enabled_mask, trim_tail, max_errors):
    samples = trim_samples(samples, trim_tail)
    if pattern == "counter16":
        score = score_counter_masked(samples, enabled_mask, max_errors)
    elif pattern == "walking16":
        score = score_walking_masked(samples, enabled_mask, max_errors)
    else:
        raise ValueError(f"unsupported pattern: {pattern}")
    score["trim_tail"] = trim_tail
    score["scored_samples"] = len(samples)
    return score


def configure_channel_map(dev, enabled, raw, args):
    HB.ctrl_la_debug_capture_clear(dev)
    HB.ctrl_la_raw_mem_set_clock(dev, args.rx_clock, args.rx_clk_gpio,
                                 args.rx_sample_edge)
    HB.ctrl_la_prle_bench_config(dev, 10, enabled)
    HB.ctrl_la_prle_bench_config(dev, 11, raw)
    channel_map = HB.ctrl_la_prle_channel_map(dev, args.timeout_ms)
    validate_device_map(channel_map)
    return channel_map


def capture_product_debug(dev, args):
    HB.ctrl_la_debug_capture_clear(dev)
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
    channel_map = HB.ctrl_la_prle_channel_map(dev, args.timeout_ms)
    validate_device_map(channel_map)
    return info, raw, channel_map


def write_csv(path, logical_samples, physical_samples):
    with open(path, "w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow(["index", "logical_sample_hex", "physical_sample_hex"])
        for index, value in enumerate(logical_samples):
            writer.writerow([
                index,
                f"0x{value & 0xFFFF:04x}",
                f"0x{physical_samples[index] & 0xFFFF:04x}",
            ])


def run_case(case_name, enabled, raw, args):
    expected = expected_map(enabled, raw)
    dev = HB.find_device(HB.INTERFACE_LA, claim=False, configure=False)
    configured_map = configure_channel_map(dev, enabled, raw, args)
    configured_map_score = compare_channel_map(
        configured_map, expected, args.max_errors)

    info, raw_block, capture_map = capture_product_debug(dev, args)
    capture_map_score = compare_channel_map(
        capture_map, expected, args.max_errors)

    logical_samples = decode_natural_order(raw_block)
    physical_samples = logical_to_physical_samples(logical_samples, capture_map)
    enabled_mask = int(capture_map.get("resolved_enabled_mask") or 0) & 0xFFFF
    pattern_score = score_pattern(physical_samples, args.pattern,
                                  enabled_mask, args.trim_tail_samples,
                                  args.max_errors)
    map_score = score_invalid_logical_bits(logical_samples, capture_map,
                                           args.max_errors)
    ok = bool(info.get("captured") and
              int(info.get("overflow") or 0) == 0 and
              int(info.get("last_error") or 0) == 0 and
              configured_map_score["ok"] and
              capture_map_score["ok"] and
              pattern_score["ok"] and
              map_score["ok"])

    result = {
        "case": case_name,
        "description": CASES.get(case_name, {}).get("description", "custom"),
        "pattern": args.pattern,
        "requested": {
            "enabled_mask": enabled,
            "raw_mask": raw,
        },
        "expected_channel_map": expected,
        "configured_channel_map": configured_map,
        "capture_channel_map": capture_map,
        "configured_map_score": configured_map_score,
        "capture_map_score": capture_map_score,
        "capture_info": info,
        "raw_len": len(raw_block),
        "decode_rule": (
            "natural BitScrambler output order; no host layout compensation; "
            "device channel map is authoritative"),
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

    stem = args.output_prefix
    if stem:
        prefix = Path(stem)
        prefix.parent.mkdir(parents=True, exist_ok=True)
        case_prefix = prefix.with_name(f"{prefix.name}_{case_name}_{args.pattern}")
        Path(f"{case_prefix}.raw").write_bytes(raw_block)
        Path(f"{case_prefix}.json").write_text(json.dumps(result, indent=2),
                                               encoding="utf-8")
        write_csv(f"{case_prefix}.csv", logical_samples, physical_samples)

    bad = pattern_score.get("bad_edges", pattern_score.get("bad_count", 0))
    print(
        f"channel-map-debug case={case_name} pattern={args.pattern} "
        f"enabled=0x{enabled:04x} raw=0x{raw:04x}")
    print(
        "  map "
        f"active={capture_map.get('active_channels')} "
        f"valid=0x{int(capture_map.get('valid_logical_mask') or 0):04x} "
        f"padding=0x{int(capture_map.get('padding_logical_mask') or 0):04x} "
        f"raw_pairs=0x{int(capture_map.get('raw_pair_mask') or 0):02x}")
    print(f"  logical_to_physical={capture_map.get('logical_to_physical')}")
    print(f"  capture={info}")
    print(
        f"  configured_map_ok={configured_map_score['ok']} "
        f"capture_map_ok={capture_map_score['ok']} "
        f"pattern_bad={bad} pattern_ok={pattern_score['ok']} "
        f"invalid_logical_bad={map_score['bad_samples']} ok={ok}")
    print("  physical_preview:", " ".join(result["physical_preview_hex"]))
    errors = (configured_map_score["errors"] or capture_map_score["errors"] or
              pattern_score["errors"] or map_score["errors"])
    if errors:
        print("  first_errors:", json.dumps(errors, ensure_ascii=False))
    return result


def main():
    parser = argparse.ArgumentParser(
        description=(
            "Gate 3.7 debug-only product BitScrambler channel-map validator. "
            "No byte offset, pair rotation, sample discard, or hidden "
            "compensation is implemented."))
    parser.add_argument("--case", choices=tuple(CASES), default="identity-full")
    parser.add_argument("--enabled-mask",
                        help="custom physical enabled mask, hex or channel list")
    parser.add_argument("--raw-mask",
                        help="custom physical raw mask, hex or channel list")
    parser.add_argument("--pattern", choices=("counter16", "walking16"),
                        required=True)
    parser.add_argument("--sample-rate-hz", type=int, default=1000000)
    parser.add_argument("--rx-clock", choices=("internal", "external"),
                        default="external")
    parser.add_argument("--rx-clk-gpio", type=int, default=47)
    parser.add_argument("--rx-sample-edge", choices=("neg", "pos"),
                        default="pos")
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("--control-chunk-size", type=int, default=4096)
    parser.add_argument("--trim-tail-samples", type=int, default=4)
    parser.add_argument("--max-errors", type=int, default=8)
    parser.add_argument("--output-prefix")
    args = parser.parse_args()

    preset = CASES[args.case]
    enabled = parse_mask(args.enabled_mask, "--enabled-mask")
    raw = parse_mask(args.raw_mask, "--raw-mask")
    if enabled is None:
        enabled = preset["enabled"]
    if raw is None:
        raw = preset["raw"]
    if enabled == 0:
        raise SystemExit("enabled mask must not be zero")
    raw &= enabled

    result = run_case(args.case, enabled, raw, args)
    if not result["ok"]:
        sys.exit(1)


if __name__ == "__main__":
    main()
