#!/usr/bin/env python3
"""Verify PARLIO RX -> dynamic BitScrambler channel mapping.

This tool intentionally does not import hbprobe_bulk.py. It uses local USB
request definitions plus a direct serial connection to the TX testbench.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from dataclasses import dataclass
from pathlib import Path

import usb.core
import serial
from serial.tools import list_ports


REQ_BS_VERIFY_CONFIG = 0x6F
REQ_BS_VERIFY_START = 0x70
REQ_BS_VERIFY_INFO = 0x71
REQ_BS_VERIFY_READ = 0x72
REQ_BS_VERIFY_CLEAR = 0x73

INFO_MAGIC = 0x4C425356
INFO_FMT = "<IHH" + ("I" * 26) + "16B16B"
MAX_READ = 4096
RAW_BLOCK_BYTES = 32256
VID = 0x0D28
PID = 0x0205
CTRL_OUT = 0x40
CTRL_IN = 0xC0
DEFAULT_TB_JTAG_SERIAL = "30:ED:A0:E3:10:EF"
WINDOWS_RX_CLK_GPIO = 47
MACOS_RX_CLK_GPIO = 16


def resolve_pinmap(name: str) -> str:
    if name == "auto":
        return "windows" if sys.platform.startswith("win") else "macos"
    return name


def default_rx_clk_gpio(pinmap: str) -> int:
    return WINDOWS_RX_CLK_GPIO if pinmap == "windows" else MACOS_RX_CLK_GPIO


@dataclass
class TbSerial:
    port: str
    baud: int
    timeout: float

    def __enter__(self) -> "TbSerial":
        self.ser = serial.Serial()
        self.ser.port = self.port
        self.ser.baudrate = self.baud
        self.ser.timeout = 0.02
        self.ser.write_timeout = 1.0
        self.ser.dtr = False
        self.ser.rts = False
        self.ser.open()
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self.ser.close()

    def command(self, command: str) -> str:
        self.ser.reset_input_buffer()
        self.ser.write((command.strip() + "\n").encode("ascii"))
        self.ser.flush()
        deadline = time.monotonic() + self.timeout
        out = bytearray()
        while time.monotonic() < deadline:
            chunk = self.ser.read(4096)
            if chunk:
                out.extend(chunk)
                if b"tb> " in out:
                    break
            else:
                time.sleep(0.005)
        text = out.decode("utf-8", errors="replace")
        if "error " in text:
            raise RuntimeError(f"TX command failed: {command!r}: {text.strip()}")
        return text


def resolve_tb_port(requested: str | None, serial_number: str) -> str:
    if requested:
        return requested
    matches = [
        port.device
        for port in list_ports.comports()
        if (port.serial_number or "").upper() == serial_number.upper()
    ]
    if len(matches) == 1:
        return matches[0]
    if not matches:
        raise RuntimeError(f"TX serial {serial_number} not found; pass --tb-port")
    raise RuntimeError(f"multiple TX ports for serial {serial_number}: {matches}")


def ctrl_config(dev, selector: int, value: int, timeout_ms: int) -> None:
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_BS_VERIFY_CONFIG, w_value, w_index,
                      None, timeout_ms)


def ctrl_start(dev, sample_rate_hz: int, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_BS_VERIFY_START,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None, timeout_ms)


def ctrl_info(dev, timeout_ms: int) -> dict[str, object]:
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_BS_VERIFY_INFO, 0, 0,
                                  struct.calcsize(INFO_FMT), timeout_ms))
    values = struct.unpack(INFO_FMT, raw)
    keys = (
        "magic", "version", "state", "sample_rate_hz", "requested_samples",
        "captured_samples", "captured_bytes", "done", "overflow",
        "stop_requested", "last_error", "rx_clk_gpio", "sample_edge",
        "data_width", "buffer_bytes", "bytes_observed",
        "partial_callback_count", "partial_min_bytes", "partial_max_bytes",
        "requested_enabled_mask", "requested_raw_mask",
        "resolved_enabled_mask", "resolved_raw_mask", "valid_logical_mask",
        "padding_logical_mask", "active_channels", "raw_pair_mask",
        "map_version", "map_error",
    )
    info = dict(zip(keys, values[:len(keys)]))
    idx = len(keys)
    info["logical_to_physical"] = list(values[idx:idx + 16])
    idx += 16
    info["physical_to_logical"] = list(values[idx:idx + 16])
    if info["magic"] != INFO_MAGIC:
        raise RuntimeError(f"bad bs verify info magic: 0x{info['magic']:08x}")
    return info


def ctrl_read(dev, offset: int, length: int, timeout_ms: int) -> bytes:
    return bytes(dev.ctrl_transfer(CTRL_IN, REQ_BS_VERIFY_READ,
                                   (offset >> 16) & 0xFFFF,
                                   offset & 0xFFFF, length, timeout_ms))


def ctrl_clear(dev, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_BS_VERIFY_CLEAR, 0, 0, None, timeout_ms)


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
        raise RuntimeError(f"short bs verify read: expected {byte_count}, got {len(out)}")
    return bytes(out)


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


def analyze_counter16_blocks(samples: list[int],
                             info: dict[str, object]) -> dict[str, object]:
    samples_per_block = RAW_BLOCK_BYTES // 2
    blocks: list[dict[str, object]] = []
    boundaries: list[dict[str, object]] = []
    if not samples:
        return {
            "raw_block_bytes": RAW_BLOCK_BYTES,
            "samples_per_full_block": samples_per_block,
            "blocks": blocks,
            "boundaries": boundaries,
        }

    enabled = int(info["resolved_enabled_mask"])
    base = reconstruct_physical(samples[0], info)
    prev_last = None
    block_count = (len(samples) + samples_per_block - 1) // samples_per_block
    for block_index in range(block_count):
        start = block_index * samples_per_block
        end = min(start + samples_per_block, len(samples))
        block_samples = samples[start:end]
        bad = 0
        first_bad = -1
        first = reconstruct_physical(block_samples[0], info)
        last = reconstruct_physical(block_samples[-1], info)
        for local_idx, value in enumerate(block_samples):
            global_idx = start + local_idx
            phys = reconstruct_physical(value, info)
            expected = (base + global_idx) & 0xFFFF
            if (phys & enabled) != (expected & enabled):
                bad += 1
                if first_bad < 0:
                    first_bad = global_idx
        blocks.append({
            "index": block_index,
            "byte_offset": start * 2,
            "bytes": (end - start) * 2,
            "samples": end - start,
            "first": first,
            "last": last,
            "bad_samples": bad,
            "first_bad_sample": first_bad,
        })
        if prev_last is not None:
            expected = (prev_last + 1) & 0xFFFF
            boundaries.append({
                "prev_block": block_index - 1,
                "next_block": block_index,
                "ok": first == expected,
                "expected": expected,
                "actual": first,
            })
        prev_last = last
    return {
        "raw_block_bytes": RAW_BLOCK_BYTES,
        "samples_per_full_block": samples_per_block,
        "blocks": blocks,
        "boundaries": boundaries,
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


def start_tx_if_requested(args: argparse.Namespace) -> None:
    if args.tx_pattern == "none":
        return
    tb_port = resolve_tb_port(args.tb_port, args.tb_serial)
    if args.tx_pattern == "static16":
        cmd = (f"static16 {int(args.static_value, 0)} {args.frequency_hz} "
               f"{args.data_drive} {args.clk_drive}")
    else:
        cmd = (f"{args.tx_pattern} {args.frequency_hz} "
               f"{args.data_drive} {args.clk_drive}")
    print(f"tx: {tb_port} {cmd}")
    with TbSerial(tb_port, args.baud, args.command_timeout) as tb:
        time.sleep(args.open_settle_seconds)
        text = tb.command(cmd)
        if text:
            print(text, end="" if text.endswith("\n") else "\n")


def print_summary(info: dict[str, object], map_result: dict[str, object],
                  pattern_result: dict[str, object],
                  block_result: dict[str, object] | None,
                  samples: list[int]) -> None:
    l2p = ",".join(str(v) if v < 16 else "pad" for v in info["logical_to_physical"])
    print(
        "bs-verify:",
        f"rate={info['sample_rate_hz']}",
        f"samples={info['captured_samples']}/{info['requested_samples']}",
        f"bytes={info['captured_bytes']}",
        f"edge={'neg' if info['sample_edge'] == 0 else 'pos'}",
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
    print("pattern_check:", json.dumps(pattern_result, sort_keys=True))
    if block_result is not None:
        for block in block_result["blocks"]:
            print(
                "raw_block:",
                f"index={block['index']}",
                f"byte_offset={block['byte_offset']}",
                f"bytes={block['bytes']}",
                f"samples={block['samples']}",
                f"bad={block['bad_samples']}",
                f"first=0x{block['first']:04x}",
                f"last=0x{block['last']:04x}",
                f"first_bad={block['first_bad_sample']}",
            )
        for boundary in block_result["boundaries"]:
            print(
                "raw_boundary:",
                f"{boundary['prev_block']}->{boundary['next_block']}",
                f"ok={1 if boundary['ok'] else 0}",
                f"expected=0x{boundary['expected']:04x}",
                f"actual=0x{boundary['actual']:04x}",
            )
    preview = " ".join(f"0x{value:04x}" for value in samples[:16])
    print(f"logical_preview: {preview}")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sample-rate-hz", type=int, default=1_000_000)
    parser.add_argument("--frequency-hz", type=int, default=1_000_000)
    parser.add_argument("--samples", type=int, default=65_536)
    parser.add_argument("--pinmap", choices=("auto", "windows", "macos"), default="auto")
    parser.add_argument("--rx-clk-gpio", type=int)
    parser.add_argument("--rx-sample-edge", choices=("neg", "pos"), default="neg")
    parser.add_argument("--enabled-mask", type=lambda v: int(v, 0), default=0xFFFF)
    parser.add_argument("--raw-mask", type=lambda v: int(v, 0), default=0xFFFF)
    parser.add_argument("--pattern",
                        choices=("none", "counter16", "walking16", "gray16", "static16"),
                        default="counter16")
    parser.add_argument("--tx-pattern",
                        choices=("none", "counter16", "walking16", "gray16", "static16"),
                        default="counter16")
    parser.add_argument("--static-value", default="0x0000")
    parser.add_argument("--discard-samples", type=int, default=0)
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("--tb-port")
    parser.add_argument("--tb-serial", default=DEFAULT_TB_JTAG_SERIAL)
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--command-timeout", type=float, default=0.5)
    parser.add_argument("--open-settle-seconds", type=float, default=0.8)
    parser.add_argument("--data-drive", type=int, choices=(0, 1, 2, 3), default=1)
    parser.add_argument("--clk-drive", type=int, choices=(0, 1, 2, 3), default=1)
    parser.add_argument("--raw-output", default="")
    parser.add_argument("--json-output", default="")
    args = parser.parse_args()

    pinmap = resolve_pinmap(args.pinmap)
    if args.rx_clk_gpio is None:
        args.rx_clk_gpio = default_rx_clk_gpio(pinmap)

    start_tx_if_requested(args)
    dev = find_device()
    ctrl_clear(dev, args.timeout_ms)
    ctrl_config(dev, 1, args.samples, args.timeout_ms)
    ctrl_config(dev, 2, args.rx_clk_gpio, args.timeout_ms)
    ctrl_config(dev, 3, 0 if args.rx_sample_edge == "neg" else 1, args.timeout_ms)
    ctrl_config(dev, 4, args.enabled_mask, args.timeout_ms)
    ctrl_config(dev, 5, args.raw_mask, args.timeout_ms)
    ctrl_start(dev, args.sample_rate_hz, args.timeout_ms)

    deadline = time.monotonic() + args.timeout_ms / 1000.0
    info = ctrl_info(dev, args.timeout_ms)
    while not info["done"] and time.monotonic() < deadline:
        time.sleep(0.01)
        info = ctrl_info(dev, args.timeout_ms)
    if not info["done"]:
        raise RuntimeError(f"bs verify timed out: {info}")

    raw = read_capture(dev, int(info["captured_bytes"]), args.timeout_ms)
    if args.raw_output:
        Path(args.raw_output).write_bytes(raw)
    samples = decode_logical_samples(raw, int(info["captured_samples"]),
                                     int(info["active_channels"]))
    map_result = check_map(info)
    pattern_result = analyze_pattern(samples, info, args)
    block_result = (analyze_counter16_blocks(samples, info)
                    if args.pattern == "counter16" else None)
    print_summary(info, map_result, pattern_result, block_result, samples)
    output = {
        "info": info,
        "map_check": map_result,
        "pattern_check": pattern_result,
        "raw_block_analysis": block_result,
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
    if block_result is not None:
        failed = failed or any(block["bad_samples"]
                               for block in block_result["blocks"])
        failed = failed or any(not boundary["ok"]
                               for boundary in block_result["boundaries"])
    if failed:
        raise SystemExit(3)
    print("bs-verify PASS")


if __name__ == "__main__":
    main()
