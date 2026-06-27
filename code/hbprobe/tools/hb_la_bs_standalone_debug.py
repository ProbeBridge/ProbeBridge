#!/usr/bin/env python3
"""Standalone debug bench for PARLIO RX -> BitScrambler low-speed validation.

This tool intentionally does not import hbprobe_bulk.py. It uses only local USB
request definitions so PARLIO/BitScrambler validation stays independent from the
product capture host path.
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


REQ_BS_STANDALONE_DEBUG_CONFIG = 0x74
REQ_BS_STANDALONE_DEBUG_START = 0x75
REQ_BS_STANDALONE_DEBUG_INFO = 0x76
REQ_BS_STANDALONE_DEBUG_READ = 0x77
REQ_BS_STANDALONE_DEBUG_CLEAR = 0x78

INFO_MAGIC = 0x4C425344
INFO_FMT = "<IHH" + ("I" * 49) + "16B16B"
MAX_READ = 4096
WINDOWS_RX_CLK_GPIO = 47
MACOS_RX_CLK_GPIO = 16
READ_SOURCES = {
    "fixed": 0,
    "compact": 1,
    "partial-log": 2,
}


def resolve_pinmap(name: str) -> str:
    if name == "auto":
        return "windows" if sys.platform.startswith("win") else "macos"
    return name


def default_rx_clk_gpio(pinmap: str) -> int:
    return WINDOWS_RX_CLK_GPIO if pinmap == "windows" else MACOS_RX_CLK_GPIO


def ctrl_config(dev, selector: int, value: int, timeout_ms: int) -> None:
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_BS_STANDALONE_DEBUG_CONFIG, w_value, w_index,
                      None, timeout_ms)


def ctrl_start(dev, sample_rate_hz: int, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_BS_STANDALONE_DEBUG_START,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None, timeout_ms)


def ctrl_info(dev, timeout_ms: int) -> dict[str, object]:
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_BS_STANDALONE_DEBUG_INFO, 0, 0,
                                  struct.calcsize(INFO_FMT), timeout_ms))
    values = struct.unpack(INFO_FMT, raw)
    keys = (
        "magic", "version", "state", "sample_rate_hz", "requested_samples",
        "captured_samples", "captured_bytes", "done", "overflow",
        "stop_requested", "last_error", "rx_clk_gpio", "sample_edge",
        "data_width", "buffer_bytes", "bytes_observed",
        "partial_callback_count", "partial_min_bytes", "partial_max_bytes",
        "compact_bytes", "partial_log_count", "partial_log_overflow",
        "requested_enabled_mask", "requested_raw_mask",
        "resolved_enabled_mask", "resolved_raw_mask", "valid_logical_mask",
        "padding_logical_mask", "active_channels", "raw_pair_mask",
        "map_version", "map_error", "start_order", "program_shape",
        "program_prefetch", "program_eof_on", "program_trailing_bits",
        "eof_bytes", "program_bytes",
        "bs_rx_ctrl_after_load", "bs_rx_state_after_load",
        "bs_rx_ctrl_after_reset", "bs_rx_state_after_reset",
        "bs_rx_ctrl_after_start", "bs_rx_state_after_start",
        "bs_rx_ctrl_last_partial", "bs_rx_state_last_partial",
        "bs_rx_ctrl_at_stop", "bs_rx_state_at_stop", "bs_rx_tail_bits",
        "bs_rx_eof_get_cnt_last", "bs_rx_eof_overload_seen",
    )
    info = dict(zip(keys, values[:len(keys)]))
    idx = len(keys)
    info["logical_to_physical"] = list(values[idx:idx + 16])
    idx += 16
    info["physical_to_logical"] = list(values[idx:idx + 16])
    if info["magic"] != INFO_MAGIC:
        raise RuntimeError(f"bad bs standalone debug info magic: 0x{info['magic']:08x}")
    return info


def ctrl_read(dev, offset: int, length: int, timeout_ms: int) -> bytes:
    return bytes(dev.ctrl_transfer(CTRL_IN, REQ_BS_STANDALONE_DEBUG_READ,
                                   (offset >> 16) & 0xFFFF,
                                   offset & 0xFFFF, length, timeout_ms))


def ctrl_clear(dev, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_BS_STANDALONE_DEBUG_CLEAR, 0, 0, None, timeout_ms)


def parse_bool(value: str) -> int:
    if value in ("1", "true", "yes", "on"):
        return 1
    if value in ("0", "false", "no", "off"):
        return 0
    raise argparse.ArgumentTypeError(f"invalid boolean value: {value}")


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
        raise RuntimeError(f"short bs standalone debug read: expected {byte_count}, got {len(out)}")
    return bytes(out)


def read_source(dev, source: str, byte_count: int, timeout_ms: int) -> bytes:
    ctrl_config(dev, 12, READ_SOURCES[source], timeout_ms)
    return read_capture(dev, byte_count, timeout_ms)


def parse_partial_log(data: bytes) -> list[dict[str, int]]:
    records = []
    for offset in range(0, len(data) - 11, 12):
        payload_offset, recv_bytes, observed_before = struct.unpack_from(
            "<III", data, offset
        )
        records.append({
            "index": len(records),
            "payload_offset": payload_offset,
            "recv_bytes": recv_bytes,
            "observed_before": observed_before,
        })
    return records


def expected_map(enabled_mask: int, raw_mask: int) -> dict[str, object]:
    enabled = enabled_mask & 0xFFFF
    raw = raw_mask & enabled
    if enabled == 0:
        raise RuntimeError("enabled mask is zero")
    mix = enabled & ~raw
    logical_to_physical = [0xFF] * 16
    physical_to_logical = [0xFF] * 16
    valid = 0
    padding = 0
    logical = 0

    def append(physical: int) -> None:
        nonlocal logical, valid, padding
        if logical >= 16:
            raise RuntimeError("map overflow")
        logical_to_physical[logical] = physical
        if physical < 16:
            physical_to_logical[physical] = logical
            valid |= 1 << logical
        else:
            padding |= 1 << logical
        logical += 1

    for ch in range(16):
        if raw & (1 << ch):
            append(ch)
    if logical & 1:
        if enabled.bit_count() >= 16 and mix:
            stolen = next(ch for ch in range(16) if mix & (1 << ch))
            mix &= ~(1 << stolen)
            raw |= 1 << stolen
            append(stolen)
        else:
            append(0xFF)
    raw_pairs = logical // 2
    for ch in range(16):
        if mix & (1 << ch):
            append(ch)
    while logical < 2 or (logical & 1):
        append(0xFF)
    raw_pair_mask = (1 << min(raw_pairs, 8)) - 1 if raw_pairs else 0
    return {
        "resolved_enabled_mask": enabled,
        "resolved_raw_mask": raw & enabled,
        "valid_logical_mask": valid,
        "padding_logical_mask": padding,
        "active_channels": logical,
        "raw_pair_mask": raw_pair_mask,
        "logical_to_physical": logical_to_physical,
        "physical_to_logical": physical_to_logical,
    }


def check_map(info: dict[str, object]) -> dict[str, object]:
    exp = expected_map(int(info["requested_enabled_mask"]),
                       int(info["requested_raw_mask"]))
    mismatches = {}
    for key, expected in exp.items():
        if info[key] != expected:
            mismatches[key] = {"expected": expected, "actual": info[key]}
    return {
        "pass": not mismatches,
        "expected": exp,
        "mismatches": mismatches,
    }


def decode_logical_samples(data: bytes, sample_count: int,
                           active_channels: int) -> list[int]:
    groups = min(len(data) // 8, (sample_count + 3) // 4)
    samples: list[int] = []
    for group in range(groups):
        row = data[group * 8:group * 8 + 8]
        for phase in range(4):
            if len(samples) >= sample_count:
                return samples
            value = 0
            for logical_ch in range(active_channels):
                pair = logical_ch // 2
                bit = ((logical_ch & 1) * 4) + phase
                value |= ((row[pair] >> bit) & 1) << logical_ch
            samples.append(value)
    return samples


def reconstruct_physical(logical_value: int, info: dict[str, object]) -> int:
    out = 0
    valid_mask = int(info["valid_logical_mask"])
    l2p = info["logical_to_physical"]
    for logical_ch, physical in enumerate(l2p):
        if not (valid_mask & (1 << logical_ch)):
            continue
        if physical >= 16:
            continue
        bit = (logical_value >> logical_ch) & 1
        out |= bit << int(physical)
    return out


def analyze_counter16(samples: list[int], info: dict[str, object],
                      discard: int) -> dict[str, object]:
    view = samples[discard:]
    if len(view) < 2:
        return {"checked_edges": 0, "bad_edges": 0, "first_bad_edge": -1}
    enabled = int(info["resolved_enabled_mask"])
    base = reconstruct_physical(view[0], info)
    bad = 0
    first_bad = -1
    for idx, value in enumerate(view):
        phys = reconstruct_physical(value, info)
        expected = (base + idx) & 0xFFFF
        if (phys & enabled) != (expected & enabled):
            bad += 1
            if first_bad < 0:
                first_bad = discard + idx
    return {
        "base": base,
        "checked_samples": len(view),
        "checked_edges": max(0, len(view) - 1),
        "bad_samples": bad,
        "first_bad_sample": first_bad,
    }


def analyze_walking16(samples: list[int], info: dict[str, object],
                      discard: int) -> dict[str, object]:
    view = samples[discard:]
    if not view:
        return {"checked_samples": 0, "bad_samples": 0, "first_bad_sample": -1}
    enabled = int(info["resolved_enabled_mask"])
    first = reconstruct_physical(view[0], info)
    if first == 0 or (first & (first - 1)) != 0:
        phase = 0
    else:
        phase = first.bit_length() - 1
    bad = 0
    first_bad = -1
    for idx, value in enumerate(view):
        phys = reconstruct_physical(value, info)
        expected = 1 << ((phase + idx) & 15)
        if (phys & enabled) != (expected & enabled):
            bad += 1
            if first_bad < 0:
                first_bad = discard + idx
    return {
        "phase": phase,
        "checked_samples": len(view),
        "bad_samples": bad,
        "first_bad_sample": first_bad,
    }


def gray_to_binary(value: int) -> int:
    value &= 0xFFFF
    shift = value >> 1
    while shift:
        value ^= shift
        shift >>= 1
    return value & 0xFFFF


def analyze_gray16(samples: list[int], info: dict[str, object],
                   discard: int) -> dict[str, object]:
    physical = [reconstruct_physical(v, info) for v in samples]
    decoded = [gray_to_binary(v) for v in physical]
    view = decoded[discard:]
    raw_view = physical[discard:]
    bad_step = 0
    bad_hamming = 0
    first_bad = -1
    for idx, (prev, cur) in enumerate(zip(view, view[1:]), start=discard):
        if ((prev + 1) & 0xFFFF) != cur:
            bad_step += 1
            if first_bad < 0:
                first_bad = idx
    for prev, cur in zip(raw_view, raw_view[1:]):
        if ((prev ^ cur) & int(info["resolved_enabled_mask"])).bit_count() != 1:
            bad_hamming += 1
    return {
        "checked_edges": max(0, len(view) - 1),
        "bad_decoded_counter_edges": bad_step,
        "bad_gray_hamming_edges": bad_hamming,
        "first_bad_edge": first_bad,
    }


def analyze_static16(samples: list[int], info: dict[str, object],
                     discard: int, expected: int) -> dict[str, object]:
    view = samples[discard:]
    enabled = int(info["resolved_enabled_mask"])
    bad = 0
    first_bad = -1
    for idx, value in enumerate(view, start=discard):
        phys = reconstruct_physical(value, info)
        if (phys & enabled) != (expected & enabled):
            bad += 1
            if first_bad < 0:
                first_bad = idx
    return {
        "checked_samples": len(view),
        "bad_samples": bad,
        "first_bad_sample": first_bad,
        "expected": expected & 0xFFFF,
    }


def analyze_pattern(samples: list[int], info: dict[str, object],
                    args: argparse.Namespace) -> dict[str, object]:
    if args.pattern == "counter16":
        return analyze_counter16(samples, info, args.discard_samples)
    if args.pattern == "walking16":
        return analyze_walking16(samples, info, args.discard_samples)
    if args.pattern == "gray16":
        return analyze_gray16(samples, info, args.discard_samples)
    if args.pattern == "static16":
        return analyze_static16(samples, info, args.discard_samples,
                                int(args.static_value, 0))
    return {}


def decode_bs_state(state: int) -> dict[str, object]:
    return {
        "raw": f"0x{state:08x}",
        "idle": bool(state & (1 << 0)),
        "run": bool(state & (1 << 1)),
        "wait": bool(state & (1 << 2)),
        "pause": bool(state & (1 << 3)),
        "fifo_full": bool(state & (1 << 4)),
        "eof_get_cnt": (state >> 16) & 0x3FFF,
        "eof_overload": bool((state >> 30) & 1),
    }


def bs_snapshot_summary(info: dict[str, object]) -> dict[str, object]:
    return {
        "ctrl_after_load": f"0x{int(info['bs_rx_ctrl_after_load']):08x}",
        "state_after_load": decode_bs_state(int(info["bs_rx_state_after_load"])),
        "ctrl_after_reset": f"0x{int(info['bs_rx_ctrl_after_reset']):08x}",
        "state_after_reset": decode_bs_state(int(info["bs_rx_state_after_reset"])),
        "ctrl_after_start": f"0x{int(info['bs_rx_ctrl_after_start']):08x}",
        "state_after_start": decode_bs_state(int(info["bs_rx_state_after_start"])),
        "ctrl_last_partial": f"0x{int(info['bs_rx_ctrl_last_partial']):08x}",
        "state_last_partial": decode_bs_state(int(info["bs_rx_state_last_partial"])),
        "ctrl_at_stop": f"0x{int(info['bs_rx_ctrl_at_stop']):08x}",
        "state_at_stop": decode_bs_state(int(info["bs_rx_state_at_stop"])),
        "tail_bits": int(info["bs_rx_tail_bits"]),
        "eof_get_cnt_last": int(info["bs_rx_eof_get_cnt_last"]),
        "eof_overload_seen": bool(info["bs_rx_eof_overload_seen"]),
    }


def print_summary(info: dict[str, object], map_result: dict[str, object],
                  pattern_result: dict[str, object], samples: list[int]) -> None:
    l2p = ",".join(str(v) if v < 16 else "pad" for v in info["logical_to_physical"])
    print(
        "bs-standalone-debug:",
        f"rate={info['sample_rate_hz']}",
        f"samples={info['captured_samples']}/{info['requested_samples']}",
        f"bytes={info['captured_bytes']}",
        f"edge={'neg' if info['sample_edge'] == 0 else 'pos'}",
        f"order={'legacy' if info['start_order'] else 'current'}",
        f"shape={'explicit-read' if info['program_shape'] else 'pipeline'}",
        f"prefetch={info['program_prefetch']}",
        f"eof_on={'upstream' if info['program_eof_on'] else 'downstream'}",
        f"trailing_bits={info['program_trailing_bits']}",
        f"eof_bytes={info['eof_bytes']}",
        f"program_bytes={info['program_bytes']}",
        f"compact_bytes={info['compact_bytes']}",
        f"partial={info['partial_min_bytes']}/{info['partial_max_bytes']}",
        f"callbacks={info['partial_callback_count']}",
        f"log={info['partial_log_count']}/{info['partial_log_overflow']}",
        f"done={info['done']}",
        f"overflow={info['overflow']}",
        f"err=0x{info['last_error']:08x}",
    )
    print(
        f"map: enabled=0x{info['resolved_enabled_mask']:04x} "
        f"raw=0x{info['resolved_raw_mask']:04x} "
        f"active={info['active_channels']} raw_pairs=0x{info['raw_pair_mask']:02x} "
        f"l2p={l2p}"
    )
    print("map_check:", json.dumps({"pass": map_result["pass"],
                                    "mismatches": map_result["mismatches"]},
                                   sort_keys=True))
    print("bs_state:", json.dumps(bs_snapshot_summary(info), sort_keys=True))
    print("pattern_check:", json.dumps(pattern_result, sort_keys=True))
    preview = " ".join(f"0x{value:04x}" for value in samples[:16])
    print(f"logical_preview: {preview}")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sample-rate-hz", type=int, default=1_000_000)
    parser.add_argument("--samples", type=int, default=65_536)
    parser.add_argument("--pinmap", choices=("auto", "windows", "macos"), default="auto")
    parser.add_argument("--rx-clk-gpio", type=int)
    parser.add_argument("--rx-sample-edge", choices=("neg", "pos"), default="neg")
    parser.add_argument("--enabled-mask", type=lambda v: int(v, 0), default=0xFFFF)
    parser.add_argument("--raw-mask", type=lambda v: int(v, 0), default=0xFFFF)
    parser.add_argument("--start-order", choices=("current", "legacy"),
                        default="current")
    parser.add_argument("--prefetch", type=parse_bool, default=1)
    parser.add_argument("--eof-on", choices=("downstream", "upstream"),
                        default="downstream")
    parser.add_argument("--program-shape", choices=("pipeline", "explicit-read"),
                        default="pipeline")
    parser.add_argument("--eof-bytes", type=lambda v: int(v, 0))
    parser.add_argument("--trailing-bytes", type=lambda v: int(v, 0),
                        default=0)
    parser.add_argument("--pattern",
                        choices=("none", "counter16", "walking16", "gray16", "static16"),
                        default="counter16")
    parser.add_argument("--static-value", default="0x0000")
    parser.add_argument("--discard-samples", type=int, default=0)
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("--compact", action="store_true")
    parser.add_argument("--read-source", choices=tuple(READ_SOURCES),
                        default="fixed")
    parser.add_argument("--raw-output", default="")
    parser.add_argument("--compact-output", default="")
    parser.add_argument("--partial-log-output", default="")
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
    ctrl_config(dev, 4, args.enabled_mask, args.timeout_ms)
    ctrl_config(dev, 5, args.raw_mask, args.timeout_ms)
    ctrl_config(dev, 6, 1 if args.start_order == "legacy" else 0, args.timeout_ms)
    ctrl_config(dev, 7, args.prefetch, args.timeout_ms)
    ctrl_config(dev, 8, 1 if args.eof_on == "upstream" else 0, args.timeout_ms)
    ctrl_config(dev, 9, 1 if args.program_shape == "explicit-read" else 0,
                args.timeout_ms)
    if args.eof_bytes is not None:
        ctrl_config(dev, 10, args.eof_bytes, args.timeout_ms)
    ctrl_config(dev, 11, args.trailing_bytes, args.timeout_ms)
    ctrl_config(dev, 13, 1 if args.compact else 0, args.timeout_ms)
    ctrl_start(dev, args.sample_rate_hz, args.timeout_ms)

    deadline = time.monotonic() + args.timeout_ms / 1000.0
    info = ctrl_info(dev, args.timeout_ms)
    while not info["done"] and time.monotonic() < deadline:
        time.sleep(0.01)
        info = ctrl_info(dev, args.timeout_ms)
    if not info["done"]:
        raise RuntimeError(f"bs standalone debug timed out: {info}")

    source_bytes = int(info["captured_bytes"])
    if args.read_source == "compact":
        source_bytes = int(info["compact_bytes"])
    elif args.read_source == "partial-log":
        source_bytes = min(int(info["partial_log_count"]), 128) * 12
    raw = read_source(dev, args.read_source, source_bytes, args.timeout_ms)
    if args.raw_output:
        Path(args.raw_output).write_bytes(raw)
    compact_raw = b""
    if args.compact_output:
        compact_raw = read_source(dev, "compact", int(info["compact_bytes"]),
                                  args.timeout_ms)
        Path(args.compact_output).write_bytes(compact_raw)
    partial_log = []
    if args.partial_log_output:
        log_raw = read_source(dev, "partial-log",
                              min(int(info["partial_log_count"]), 128) * 12,
                              args.timeout_ms)
        partial_log = parse_partial_log(log_raw)
        Path(args.partial_log_output).write_text(
            json.dumps(partial_log, indent=2, sort_keys=True) + "\n"
        )
    samples = decode_logical_samples(raw, int(info["requested_samples"]),
                                     int(info["active_channels"]))
    map_result = check_map(info)
    pattern_result = analyze_pattern(samples, info, args)
    print_summary(info, map_result, pattern_result, samples)
    output = {
        "info": info,
        "map_check": map_result,
        "pattern_check": pattern_result,
        "bs_state": bs_snapshot_summary(info),
        "read_source": args.read_source,
        "read_bytes": len(raw),
        "partial_log": partial_log,
        "logical_preview": samples[:64],
    }
    if args.json_output:
        Path(args.json_output).write_text(
            json.dumps(output, indent=2, sort_keys=True) + "\n"
        )
    ctrl_clear(dev, args.timeout_ms)

    failed = not map_result["pass"]
    for key, value in pattern_result.items():
        if key.startswith("bad_") and value:
            failed = True
    if failed:
        raise SystemExit(3)
    print("bs-standalone-debug PASS")


if __name__ == "__main__":
    main()
