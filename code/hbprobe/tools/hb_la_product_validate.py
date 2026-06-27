#!/usr/bin/env python3
"""Final-product LA validation wrapper.

This script is intentionally narrow. It runs only the product capture path:

RP2350 TX -> PARLIO RX -> BitScrambler -> encoder -> PSRAM byte ring ->
dual USB IN -> PC PRLE decode/continuity validation.

It does not expose fake USB, single-endpoint mode, debug raw decode,
byte-offset, pair-rotation, or discard-based compensation controls.
"""

import argparse
import json
import subprocess
import sys
import time
from pathlib import Path


def parse_mask(value, name):
    if value is None:
        return None
    text = str(value).strip()
    if not text:
        return None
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


def mask_arg(mask):
    return f"0x{int(mask) & 0xFFFF:04x}"


def require_ok(condition, message, failures):
    if not condition:
        failures.append(message)


def product_summary_status(summary):
    if not isinstance(summary, dict):
        return {}, {}
    if isinstance(summary.get("capture_status"), dict):
        return summary, summary["capture_status"]
    product = summary.get("product_summary") or {}
    status = summary.get("status") or {}
    return product, status


def stream_stats(status):
    value = status.get("host_prle_stream_stats")
    return value if isinstance(value, dict) else {}


def continuity_info(status):
    value = status.get("host_prle_continuity")
    return value if isinstance(value, dict) else {}


def channel_map(status):
    value = status.get("host_prle_channel_map")
    return value if isinstance(value, dict) else {}


def validate_summary(path):
    summary = json.loads(Path(path).read_text(encoding="utf-8"))
    product, status = product_summary_status(summary)
    stream = stream_stats(status)
    continuity = continuity_info(status)
    chmap = channel_map(status)
    failures = []

    require_ok(product.get("result_class") != "capture-overflow",
               "product summary classified capture overflow", failures)
    require_ok(int(status.get("last_error") or 0) == 0,
               f"device last_error=0x{int(status.get('last_error') or 0):08x}",
               failures)
    require_ok(int(status.get("raw_overflow") or 0) == 0,
               f"raw_overflow={status.get('raw_overflow')}", failures)
    require_ok(int(status.get("encode_overflow") or 0) == 0,
               f"encode_overflow={status.get('encode_overflow')}", failures)
    require_ok(int(status.get("usb_stream_ep_count") or 0) == 2,
               f"usb_stream_ep_count={status.get('usb_stream_ep_count')}",
               failures)
    require_ok(int(status.get("direct_origin_valid") or 0) == 1,
               "product input did not report a real PARLIO origin", failures)
    require_ok(int(stream.get("bad_headers") or 0) == 0,
               f"stream bad_headers={stream.get('bad_headers')}", failures)
    require_ok(int(stream.get("sorted_sequence_errors") or 0) == 0,
               f"stream sorted_sequence_errors={stream.get('sorted_sequence_errors')}",
               failures)
    require_ok(int(stream.get("missing_sequences") or 0) == 0,
               f"stream missing_sequences={stream.get('missing_sequences')}",
               failures)
    require_ok(int(stream.get("duplicate_sequences") or 0) == 0,
               f"stream duplicate_sequences={stream.get('duplicate_sequences')}",
               failures)
    require_ok(int(stream.get("invalid_payload_lengths") or 0) == 0,
               "stream invalid payload lengths", failures)
    require_ok(bool(continuity.get("ok")),
               "host PRLE continuity failed", failures)
    require_ok(int(chmap.get("error") or 0) == 0,
               f"channel map error=0x{int(chmap.get('error') or 0):08x}",
               failures)

    by_ep = stream.get("async_completed_by_ep") or stream.get("by_ep") or {}
    ep0 = int(by_ep.get("133") or by_ep.get(133) or by_ep.get("0x85") or 0)
    ep1 = int(by_ep.get("134") or by_ep.get(134) or by_ep.get("0x86") or 0)
    require_ok(ep0 > 0 and ep1 > 0,
               f"dual EP async receive not balanced enough: 0x85={ep0} 0x86={ep1}",
               failures)

    return summary, failures


def main():
    parser = argparse.ArgumentParser(
        description="Final product LA dual-EP validation only")
    parser.add_argument("--sample-rate-hz", type=int, default=1_000_000)
    parser.add_argument("--target-bytes", type=lambda value: int(value, 0),
                        default=1 * 1024 * 1024)
    parser.add_argument("--seconds", type=float, default=1.0)
    parser.add_argument("--rx-clock", choices=("external",), default="external")
    parser.add_argument("--rx-clk-gpio", type=int, default=47)
    parser.add_argument("--rx-sample-edge", choices=("pos", "neg"),
                        default="pos")
    parser.add_argument("--counter-kind", choices=("counter16", "gray16"),
                        default="counter16")
    parser.add_argument("--enabled-channels",
                        help="physical enabled mask, hex or channel list")
    parser.add_argument("--raw-channels",
                        help="physical raw mask, hex or channel list")
    parser.add_argument("--psram-buffer-bytes", type=lambda value: int(value, 0),
                        default=4 * 1024 * 1024)
    parser.add_argument("--product-storage-bytes",
                        type=lambda value: int(value, 0),
                        default=4 * 1024 * 1024)
    parser.add_argument("--stream-chunk-size", type=int, default=65024)
    parser.add_argument("--stream-timeout-ms", type=int, default=50)
    parser.add_argument("--stream-drain-seconds", type=float, default=2.0)
    parser.add_argument("--async-depth", type=int, default=1)
    parser.add_argument("--output-dir", default="artifacts/gate4")
    parser.add_argument("--name")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()

    enabled_mask = parse_mask(args.enabled_channels, "--enabled-channels")
    raw_mask = parse_mask(args.raw_channels, "--raw-channels")

    output_dir = Path(args.output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    name = args.name or f"product_{args.counter_kind}_{args.sample_rate_hz}hz_{stamp}"
    base = output_dir / name
    summary_json = str(base.with_suffix(".summary.json"))
    prle_output = str(base.with_suffix(".prle"))

    bulk = Path(__file__).with_name("hbprobe_bulk.py")
    cmd = [
        sys.executable,
        str(bulk),
        "la-product-capture",
        "--sample-rate-hz", str(args.sample_rate_hz),
        "--target-bytes", str(args.target_bytes),
        "--seconds", str(args.seconds),
        "--rx-clock", args.rx_clock,
        "--rx-clk-gpio", str(args.rx_clk_gpio),
        "--rx-sample-edge", args.rx_sample_edge,
        "--psram-buffer-bytes", str(args.psram_buffer_bytes),
        "--product-storage-bytes", str(args.product_storage_bytes),
        "--stream-usb",
        "--stream-ep-count", "2",
        "--prle-async-stream",
        "--async-depth", str(args.async_depth),
        "--stream-chunk-size", str(args.stream_chunk_size),
        "--stream-timeout-ms", str(args.stream_timeout_ms),
        "--stream-drain-seconds", str(args.stream_drain_seconds),
        "--validate-prle-continuity",
        "--counter-kind", args.counter_kind,
        "--counter-mask", "auto",
        "--counter-max-repeat", "1",
        "--prle-output", prle_output,
        "--summary-json", summary_json,
    ]
    if args.quiet:
        cmd.append("--quiet")
    if enabled_mask is not None:
        cmd += ["--enabled-channels", mask_arg(enabled_mask)]
    if raw_mask is not None:
        cmd += ["--raw-channels", mask_arg(raw_mask)]

    print("product-validate-command:", " ".join(cmd))
    proc = subprocess.run(cmd)
    if proc.returncode != 0:
        raise SystemExit(proc.returncode)

    summary, failures = validate_summary(summary_json)
    product, status = product_summary_status(summary)
    stream = stream_stats(status)
    continuity = continuity_info(status)
    chmap = channel_map(status)

    print(
        "product-validate-result:",
        f"summary={summary_json}",
        f"prle={prle_output}",
        f"class={product.get('result_class')}",
        f"frames={status.get('frame_count')}",
        f"raw_bytes={status.get('bytes_observed')}",
        f"written={status.get('bytes_written')}",
        f"usb_completed={status.get('usb_stream_bytes_completed')}",
        f"async_completed={stream.get('async_completed')}",
        f"continuity_ok={continuity.get('ok')}",
        f"valid_logical=0x{int(chmap.get('valid_logical_mask') or 0):04x}",
    )
    if failures:
        print("product-validate-failures:")
        for failure in failures:
            print(f"  - {failure}")
        raise SystemExit(2)


if __name__ == "__main__":
    main()
