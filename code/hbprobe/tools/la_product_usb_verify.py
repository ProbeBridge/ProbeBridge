#!/usr/bin/env python3
"""Verify the final LA PRLE product stream path with synthetic raw input.

This intentionally exposes only the product verification path:
fixed synthetic raw block -> encoder -> PSRAM byte ring -> USB stream on EP 0x85/0x86.
Debug-only variants such as fake completion or single-endpoint mode belong in separate tools.
"""

from __future__ import annotations

import argparse
import json
import math
import struct
import time
from typing import Any

import usb.core
import usb.util

import hbprobe_bulk as hb

RAW_BLOCK_BYTES = 32256
STREAM_CHUNK_BYTES = hb.LA_PRLE_PRODUCT_ASYNC_STREAM_CHUNK_SIZE
PRODUCT_STREAM_ENDPOINTS = (hb.EP_LA_IN0, hb.EP_LA_IN1)
DEFAULT_TARGET_BYTES = 64 * 1024 * 1024
DEFAULT_PSRAM_BYTES = 4 * 1024 * 1024
DEFAULT_SAMPLE_RATE_HZ = 10 * 1000 * 1000
DEFAULT_ASYNC_DEPTH = hb.LA_PRLE_PRODUCT_ASYNC_DEPTH
SYNTH_SEED = 0x6D2B79F5


def round_up_raw_blocks(value: int) -> int:
    if value <= 0:
        return RAW_BLOCK_BYTES
    blocks = (int(value) + RAW_BLOCK_BYTES - 1) // RAW_BLOCK_BYTES
    return blocks * RAW_BLOCK_BYTES


def synthetic_raw_block(length: int = RAW_BLOCK_BYTES) -> bytes:
    x = SYNTH_SEED
    out = bytearray(length)
    for i in range(length):
        x = (x * 1664525 + 1013904223) & 0xFFFFFFFF
        out[i] = (x >> 24) & 0xFF
    return bytes(out)


def logic_bytes_from_words(words: list[int]) -> bytes:
    out = bytearray(len(words) * 2)
    for i, word in enumerate(words):
        out[i * 2] = word & 0xFF
        out[i * 2 + 1] = (word >> 8) & 0xFF
    return bytes(out)


def new_stream_stats() -> dict[str, Any]:
    return {
        "bytes": 0,
        "payload_bytes": 0,
        "reads": 0,
        "blocks": 0,
        "bad_headers": 0,
        "sequence_errors": 0,
        "short_reads": 0,
        "payload_complete_blocks": 0,
        "payload_short_blocks": 0,
        "payload_extra_bytes": 0,
        "invalid_payload_lengths": 0,
        "stale_initial_sequences": 0,
        "stale_future_sequences": 0,
        "stale_future_sequence_gap": 1024,
        "require_sequence_zero": False,
        "expect_sequence_zero": True,
        "sequence_started": False,
        "last_sequence": None,
        "block_bytes": STREAM_CHUNK_BYTES,
        "by_ep": {},
        "capture_blocks": True,
        "blocks_by_sequence": {},
        "sequences": set(),
        "duplicate_sequences": 0,
        "sorted_sequence_errors": 0,
        "missing_sequences": 0,
        "reassemble_blocks": True,
        "reassembly_by_ep": {},
        "reassembly_pending_bytes": 0,
        "resync_bytes": 0,
        "bad_header_examples": [],
        "missing_sequence_examples": [],
        "chunk_reads": 0,
        "chunk_bytes": 0,
    }


def compact_status(status: dict[str, Any]) -> dict[str, Any]:
    keys = (
        "active", "done", "stop_requested", "stop_completed", "target_bytes",
        "bytes_observed", "raw_bytes_encoded", "bytes_written",
        "observed_bytes_per_sec", "encoded_bytes_per_sec", "written_bytes_per_sec",
        "frame_count", "rle_frame_count", "raw_frame_count",
        "last_raw_mask", "last_frame_bytes", "avg_frame_bytes", "max_frame_bytes",
        "encode_avg_us", "encode_max_us", "psram_write_avg_us", "psram_write_max_us",
        "total_avg_us", "total_max_us", "dma2d_write_avg_us", "dma2d_write_max_us",
        "raw_queue_high_watermark", "direct_block_worker0_queue_high_watermark",
        "direct_block_worker1_queue_high_watermark", "direct_block_worker0_pending",
        "direct_block_worker1_pending", "direct_block_worker0_consumed",
        "direct_block_worker1_consumed",
        "psram_block_count", "psram_block_ready_count",
        "psram_block_free_count", "psram_block_filling",
        "psram_block_finalized_count", "psram_block_overflow_count",
        "psram_block_header_error_count", "usb_stream_active",
        "usb_stream_ep_count", "usb_stream_ready_count",
        "usb_stream_inflight_count", "usb_stream_submit_count",
        "usb_stream_complete_count", "usb_stream_claim_fail_count",
        "usb_stream_xfer_fail_count", "usb_stream_stale_complete_count",
        "usb_stream_bytes_submitted", "usb_stream_bytes_completed",
        "usb_stream_bytes_per_sec", "usb_stream_cache_sync_count",
        "usb_stream_cache_sync_avg_us", "usb_stream_cache_sync_max_us", "last_error",
    )
    return {key: int(status.get(key) or 0) for key in keys if key in status}


def configure_product_run(dev: Any, args: argparse.Namespace, target_bytes: int) -> None:
    hb.ctrl_la_prle_bench_stop(dev)
    hb.ctrl_la_prle_stream_stop(dev, args.timeout_ms)
    hb.ctrl_la_prle_bench_config(dev, 2, int(args.psram_bytes))
    hb.ctrl_la_prle_bench_config(dev, 3, int(target_bytes))
    hb.ctrl_la_prle_bench_config(dev, 4, hb.LA_PRLE_MODES["direct-internal-block"])
    # Product verification does not expose a force-raw switch. Synthetic random input
    # naturally exercises the raw fallback path while keeping the command stable.



def libusb_prle_stream_start(handle: Any, timeout_ms: int) -> None:
    handle.controlWrite(
        hb.CTRL_OUT, hb.REQ_LA_PRLE_STREAM_START, 2, 0, b"",
        timeout=timeout_ms)


def libusb_prle_stream_stop(handle: Any, timeout_ms: int) -> None:
    handle.controlWrite(
        hb.CTRL_OUT, hb.REQ_LA_PRLE_STREAM_STOP, 0, 0, b"",
        timeout=timeout_ms)


def libusb_prle_bench_status(handle: Any, timeout_ms: int) -> dict[str, Any]:
    raw = bytes(handle.controlRead(
        hb.CTRL_IN, hb.REQ_LA_PRLE_BENCH_STATUS, 0, 0,
        struct.calcsize(hb.LA_PRLE_BENCH_FMT), timeout=timeout_ms))
    values = struct.unpack(hb.LA_PRLE_BENCH_FMT, raw)
    if values[0] != hb.LA_PRLE_BENCH_MAGIC:
        raise RuntimeError("bad LA PRLE benchmark magic")
    return dict(zip(hb.LA_PRLE_BENCH_KEYS, values))

def read_product_stream(dev: Any, args: argparse.Namespace) -> tuple[dict[str, Any], dict[str, Any], float]:
    stats = new_stream_stats()
    stats["async_enabled"] = 1
    stats["async_depth"] = int(args.async_depth)
    deadline = time.monotonic() + args.max_seconds
    next_status_at = 0.0
    last_status = hb.ctrl_la_prle_bench_status(dev, args.timeout_ms)
    usb.util.dispose_resources(dev)

    reader = hb.PrleAsyncStreamReader(
        PRODUCT_STREAM_ENDPOINTS, STREAM_CHUNK_BYTES,
        int(args.stream_timeout_ms), int(args.async_depth), stats)
    start = time.perf_counter()
    stream_started = False
    reader.start()
    try:
        libusb_prle_stream_start(reader.handle, int(args.timeout_ms))
        stream_started = True
        stream_drained = False
        while time.monotonic() < deadline:
            reader.pump_until(min(time.monotonic() + 0.02, deadline), parse=True)
            now = time.monotonic()
            if now >= next_status_at:
                last_status = libusb_prle_bench_status(reader.handle, int(args.timeout_ms))
                next_status_at = now + 0.05
                if (int(last_status.get("stop_completed") or 0) and
                        int(last_status.get("usb_stream_ready_count") or 0) == 0 and
                        int(last_status.get("usb_stream_inflight_count") or 0) == 0):
                    stream_drained = True
                    break
        if not stream_drained:
            raise RuntimeError(f"stream did not drain within {args.max_seconds:.1f}s")
        drain_deadline = min(time.monotonic() + 0.5, deadline + 0.5)
        expected_blocks = int(last_status.get("usb_stream_complete_count") or 0)
        while time.monotonic() < drain_deadline:
            reader.pump_until(min(time.monotonic() + 0.005, drain_deadline), parse=True)
            if expected_blocks and int(stats.get("blocks") or 0) >= expected_blocks:
                break
        reader.drain_pending()
    finally:
        if stream_started and reader.handle is not None:
            try:
                libusb_prle_stream_stop(reader.handle, int(args.timeout_ms))
                last_status = libusb_prle_bench_status(reader.handle, int(args.timeout_ms))
            except Exception:
                pass
        reader.close()

    hb.finalize_prle_stream_stats(stats)
    elapsed = max(time.perf_counter() - start, 1e-9)
    return stats, last_status, elapsed


def validate_blocks(blocks_by_sequence: dict[int, bytes], channel_map: dict[str, Any] | None) -> dict[str, Any]:
    expected_block_logic = logic_bytes_from_words(
        hb.decode_la_reordered_block(synthetic_raw_block()))
    expected_samples = len(expected_block_logic) // 2
    frames = 0
    blocks = 0
    frame_sequences = []

    for block_sequence in sorted(blocks_by_sequence):
        blocks += 1
        block = blocks_by_sequence[block_sequence]
        for block_header, frame_header, frame in hb.iter_prle_frames_from_block(block):
            logic, decoded_header = hb.decode_prle_pair_frame_to_sigrok_logic(
                frame, channel_map=channel_map)
            frame_sequence = int(decoded_header["sequence"])
            sample_count = int(decoded_header["sample_count"])
            if sample_count > expected_samples:
                raise RuntimeError(
                    f"frame {frame_sequence} sample_count {sample_count} exceeds synthetic block {expected_samples}")
            expected = expected_block_logic[:sample_count * 2]
            if logic != expected:
                for i, (actual_byte, expected_byte) in enumerate(zip(logic, expected)):
                    if actual_byte != expected_byte:
                        sample = i // 2
                        actual_word = logic[sample * 2] | (logic[sample * 2 + 1] << 8)
                        expected_word = expected[sample * 2] | (expected[sample * 2 + 1] << 8)
                        raise RuntimeError(
                            "data mismatch: "
                            f"block_seq={block_sequence} frame_seq={frame_sequence} "
                            f"sample={sample} expected=0x{expected_word:04x} "
                            f"actual=0x{actual_word:04x} xor=0x{expected_word ^ actual_word:04x}")
                raise RuntimeError(f"data mismatch: frame {frame_sequence} length differs")
            frame_sequences.append(frame_sequence)
            frames += 1

    duplicates = frames - len(set(frame_sequences))
    missing = []
    if frame_sequences:
        expected = set(range(min(frame_sequences), max(frame_sequences) + 1))
        missing = sorted(expected - set(frame_sequences))
        if min(frame_sequences) != 0:
            missing = list(range(0, min(frame_sequences))) + missing
    if duplicates or missing:
        raise RuntimeError(
            f"frame sequence set failed: duplicates={duplicates} "
            f"missing={missing[:16]} total_missing={len(missing)}")
    return {
        "blocks": blocks,
        "frames": frames,
        "first_frame": min(frame_sequences) if frame_sequences else None,
        "last_frame": max(frame_sequences) if frame_sequences else None,
        "samples_per_frame": expected_samples,
    }


def assert_pass(stream_stats: dict[str, Any], fw_status: dict[str, Any], validation: dict[str, Any], target_bytes: int) -> None:
    checks = {
        "bad_headers": int(stream_stats.get("bad_headers") or 0),
        "payload_short_blocks": int(stream_stats.get("payload_short_blocks") or 0),
        "invalid_payload_lengths": int(stream_stats.get("invalid_payload_lengths") or 0),
        "sorted_sequence_errors": int(stream_stats.get("sorted_sequence_errors") or 0),
        "missing_sequences": int(stream_stats.get("missing_sequences") or 0),
        "duplicate_sequences": int(stream_stats.get("duplicate_sequences") or 0),
        "reassembly_pending_bytes": int(stream_stats.get("reassembly_pending_bytes") or 0),
        "fw_claim_fail": int(fw_status.get("usb_stream_claim_fail_count") or 0),
        "fw_xfer_fail": int(fw_status.get("usb_stream_xfer_fail_count") or 0),
        "fw_block_header_error": int(fw_status.get("psram_block_header_error_count") or 0),
        "fw_block_overflow": int(fw_status.get("psram_block_overflow_count") or 0),
    }
    bad = {key: value for key, value in checks.items() if value != 0}
    if bad:
        raise RuntimeError(f"verification counters failed: {bad}")
    encoded = int(fw_status.get("raw_bytes_encoded") or 0)
    if encoded < target_bytes:
        raise RuntimeError(f"raw_bytes_encoded {encoded} < target_bytes {target_bytes}")
    expected_min_frames = math.ceil(target_bytes / RAW_BLOCK_BYTES)
    if int(validation["frames"]) < expected_min_frames:
        raise RuntimeError(
            f"decoded frames {validation['frames']} < expected {expected_min_frames}")


def print_summary(stream_stats: dict[str, Any], fw_status: dict[str, Any], validation: dict[str, Any], elapsed: float) -> None:
    by_ep = {f"0x{ep:02x}": int(count) for ep, count in sorted(stream_stats.get("by_ep", {}).items())}
    summary = {
        "result": "PASS",
        "elapsed_s": elapsed,
        "usb_bytes": int(stream_stats.get("bytes") or 0),
        "usb_bytes_per_sec": int((stream_stats.get("bytes") or 0) / elapsed),
        "payload_bytes": int(stream_stats.get("payload_bytes") or 0),
        "payload_bytes_per_sec": int((stream_stats.get("payload_bytes") or 0) / elapsed),
        "reads": int(stream_stats.get("reads") or 0),
        "chunks": int(stream_stats.get("chunk_reads") or 0),
        "blocks": int(stream_stats.get("blocks") or 0),
        "decoded": validation,
        "by_ep": by_ep,
        "firmware": compact_status(fw_status),
        "host_counters": {
            "bad_headers": int(stream_stats.get("bad_headers") or 0),
            "payload_short_blocks": int(stream_stats.get("payload_short_blocks") or 0),
            "invalid_payload_lengths": int(stream_stats.get("invalid_payload_lengths") or 0),
                "sorted_sequence_errors": int(stream_stats.get("sorted_sequence_errors") or 0),
            "missing_sequences": int(stream_stats.get("missing_sequences") or 0),
            "duplicates": int(stream_stats.get("duplicate_sequences") or 0),
            "resync_bytes": int(stream_stats.get("resync_bytes") or 0),
            "reassembly_pending_bytes": int(stream_stats.get("reassembly_pending_bytes") or 0),
        },
    }
    print(json.dumps(summary, indent=2, sort_keys=True))


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Verify final LA PRLE raw-sample-to-USB product stream on dual EPs.")
    parser.add_argument("--target-bytes", type=int, default=DEFAULT_TARGET_BYTES,
                        help="raw bytes to encode; rounded up to one raw block")
    parser.add_argument("--psram-bytes", type=int, default=DEFAULT_PSRAM_BYTES,
                        help="PSRAM byte-ring size used by firmware")
    parser.add_argument("--sample-rate-hz", type=int, default=DEFAULT_SAMPLE_RATE_HZ)
    parser.add_argument("--timeout-ms", type=int, default=1000,
                        help="control transfer timeout")
    parser.add_argument("--stream-timeout-ms", type=int, default=25,
                        help="async bulk transfer timeout per endpoint")
    parser.add_argument("--async-depth", type=int, default=DEFAULT_ASYNC_DEPTH,
                        help="queued async IN transfers per product endpoint")
    parser.add_argument("--max-seconds", type=float, default=30.0,
                        help="overall verification timeout")
    parser.add_argument("--no-reset", action="store_true",
                        help="skip LA reset before configuring the product run")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    target_bytes = round_up_raw_blocks(args.target_bytes)
    dev = hb.find_device(hb.INTERFACE_LA, claim=False, configure=False)
    cleanup_needed = True
    try:
        if not args.no_reset:
            hb.ctrl_la_reset(dev)
        configure_product_run(dev, args, target_bytes)
        channel_map = hb.ctrl_la_prle_channel_map(dev, args.timeout_ms)
        before = hb.ctrl_la_prle_bench_status(dev, args.timeout_ms)
        print("before:", json.dumps(compact_status(before), sort_keys=True))
        hb.ctrl_la_prle_bench_start(dev, args.sample_rate_hz, args.timeout_ms)
        stream_stats, final_status, elapsed = read_product_stream(dev, args)
        hb.ctrl_la_prle_bench_stop(dev)
        cleanup_needed = False
        validation = validate_blocks(stream_stats["blocks_by_sequence"], channel_map)
        assert_pass(stream_stats, final_status, validation, target_bytes)
        print_summary(stream_stats, final_status, validation, elapsed)
        return 0
    finally:
        if cleanup_needed:
            try:
                hb.ctrl_la_prle_stream_stop(dev, args.timeout_ms)
            except Exception:
                pass
            try:
                hb.ctrl_la_prle_bench_stop(dev)
            except Exception:
                pass
            try:
                usb.util.release_interface(dev, hb.INTERFACE_LA)
            except Exception:
                pass


if __name__ == "__main__":
    raise SystemExit(main())