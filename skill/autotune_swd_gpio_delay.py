#!/usr/bin/env python3
from __future__ import annotations

import argparse
import configparser
import io
import json
import math
import re
import shutil
import statistics
import struct
import subprocess
import sys
import time
import zipfile
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Iterable

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None


ROOT = Path(__file__).resolve().parents[1]
CAPTURE_DIR = ROOT / "skill" / "captures"

VID = 0x0D28
PID = 0x0205
INTERFACE_DAP = 2
EP_DAP_OUT = 0x01
EP_DAP_IN = 0x81

REQ_SET_SWD_IO_MODE = 0x0A
REQ_SET_SWD_DELAY = 0x0B
REQ_GET_SWD_DELAY = 0x0C

ID_DAP_CONNECT = 0x02
ID_DAP_DISCONNECT = 0x03
ID_DAP_TRANSFER_CONFIGURE = 0x04
ID_DAP_TRANSFER = 0x05
ID_DAP_SWJ_CLOCK = 0x11
ID_DAP_SWJ_SEQUENCE = 0x12
ID_DAP_SWD_CONFIGURE = 0x13
ID_DAP_SWD_SEQUENCE = 0x1D

DAP_PORT_SWD = 1
DAP_TRANSFER_OK = 0x01
DAP_TRANSFER_RNW = 1 << 1
DP_IDCODE = 0x00
DP_ABORT = 0x00
DP_SELECT = 0x08

IO_MODES = {
    "gpio": 0,
    "spi-split": 1,
    "spi-req": 2,
    "spi-rx32": 3,
    "spi-byte": 4,
    "spi-reqack-dummy": 10,
    "spi-reqack-rx": 11,
}

DELAY_SELECTORS = {
    "clear": 0,
    "line": 1,
    "write": 2,
    "read": 3,
    "cycle": 4,
    "all": 5,
}

PHASE_TO_SELECTOR = {
    "line_reset": "line",
    "request": "write",
    "write_data": "write",
    "write_parity": "write",
    "swd_sequence_out": "write",
    "ack": "read",
    "read_data": "read",
    "read_parity": "read",
    "swd_sequence_in": "read",
    "turnaround_host_to_target": "cycle",
    "turnaround_target_to_host": "cycle",
    "idle": "cycle",
}


@dataclass
class CaptureResult:
    sr: Path
    dsl: Path | None
    analysis_txt: Path
    analysis_json: Path
    stimulus_response: str
    summaries: dict[str, dict[str, float | int | None]]


def parse_samplerate_text(text: str) -> float:
    match = re.fullmatch(r"\s*(\d+(?:\.\d+)?)\s*([kKmMgG]?)\s*Hz\s*", text)
    if not match:
        raise SystemExit(f"unsupported samplerate: {text!r}")
    scale = {"": 1, "k": 1e3, "K": 1e3, "m": 1e6, "M": 1e6,
             "g": 1e9, "G": 1e9}[match.group(2)]
    return float(match.group(1)) * scale


def resolve_driver(driver: str) -> str:
    if driver != "auto":
        return driver
    cp = subprocess.run(["sigrok-cli", "--scan"], capture_output=True, text=True, timeout=10)
    text = (cp.stdout or "") + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=[^\s]+)", text)
    if not match:
        raise SystemExit("Kingst LA5016 not found by sigrok-cli --scan")
    selected = match.group(1)
    print(f"driver={selected}")
    return selected


def find_device(claim: bool = False):
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise SystemExit(f"USB device {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    if claim:
        usb.util.claim_interface(dev, INTERFACE_DAP)
    return dev


def control_set_swd_io_mode(mode: str, clock_khz: int, timeout_ms: int) -> None:
    dev = find_device()
    try:
        mode_value = IO_MODES[mode]
        value = (mode_value & 0x0F) | ((clock_khz >> 16) << 4)
        index = clock_khz & 0xFFFF
        dev.ctrl_transfer(0x40, REQ_SET_SWD_IO_MODE, value, index, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def control_set_delay(selector: str | int, delay: int, timeout_ms: int) -> None:
    dev = find_device()
    try:
        sel = DELAY_SELECTORS[selector] if isinstance(selector, str) else selector
        value = (sel & 0x0F) | ((delay >> 16) << 4)
        index = delay & 0xFFFF
        dev.ctrl_transfer(0x40, REQ_SET_SWD_DELAY, value, index, None, timeout=timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def parse_delay_status(data: bytes) -> dict[str, int]:
    if len(data) < 24:
        raise RuntimeError(f"short delay status: {data.hex()}")
    magic, nominal, line, write, read, cycle = struct.unpack("<6I", data[:24])
    status = {
        "magic": magic,
        "nominal_delay": nominal,
        "line_delay": line,
        "write_delay": write,
        "read_delay": read,
        "cycle_delay": cycle,
    }
    if len(data) >= 60:
        fields = struct.unpack("<15I", data[:60])
        status.update({
            "requested_hz": fields[6],
            "auto_line_delay": fields[7],
            "auto_write_delay": fields[8],
            "auto_read_delay": fields[9],
            "auto_cycle_delay": fields[10],
            "effective_line_delay": fields[11],
            "effective_write_delay": fields[12],
            "effective_read_delay": fields[13],
            "effective_cycle_delay": fields[14],
        })
    if len(data) >= 64:
        status["fast_clock"] = struct.unpack("<I", data[60:64])[0]
    return status


def control_get_delay_from_device(dev, timeout_ms: int) -> dict[str, int]:
    data = bytes(dev.ctrl_transfer(0xC0, REQ_GET_SWD_DELAY, 0, 0, 64, timeout=timeout_ms))
    return parse_delay_status(data)


def control_get_delay(timeout_ms: int) -> dict[str, int]:
    dev = find_device()
    try:
        return control_get_delay_from_device(dev, timeout_ms)
    finally:
        usb.util.dispose_resources(dev)


def dap_xfer(dev, payload: bytes | list[int], timeout_ms: int) -> bytes:
    packet = bytes(payload)
    dev.write(EP_DAP_OUT, packet, timeout=timeout_ms)
    return bytes(dev.read(EP_DAP_IN, 512, timeout=timeout_ms))


def expect_ok(resp: bytes, command: int) -> None:
    if len(resp) < 2 or resp[0] != command or resp[1] != 0:
        raise RuntimeError(f"DAP command 0x{command:02x} failed: {resp[:32].hex()}")


def expect_connect(resp: bytes) -> None:
    if len(resp) < 2 or resp[0] != ID_DAP_CONNECT or resp[1] != DAP_PORT_SWD:
        raise RuntimeError(f"DAP_Connect failed: {resp[:32].hex()}")


def dap_swj_sequence(dev, bit_count: int, data: bytes | int, timeout_ms: int) -> None:
    encoded_count = bit_count & 0xFF
    byte_count = (bit_count + 7) // 8
    if isinstance(data, int):
        body = bytes([data & 0xFF] * byte_count)
    else:
        body = data[:byte_count]
        if len(body) < byte_count:
            body = body + bytes(byte_count - len(body))
    expect_ok(dap_xfer(dev, bytes([ID_DAP_SWJ_SEQUENCE, encoded_count]) + body, timeout_ms),
              ID_DAP_SWJ_SEQUENCE)


def dap_swd_sequence(dev, bit_count: int, direction: str, data: bytes | int, timeout_ms: int) -> bytes:
    encoded_count = bit_count & 0x3F
    if encoded_count == 0 and bit_count != 64:
        raise ValueError("DAP_SWD_Sequence only encodes 1..64 clocks per sequence")
    byte_count = (bit_count + 7) // 8
    if direction == "in":
        payload = bytes([ID_DAP_SWD_SEQUENCE, 1, 0x80 | encoded_count])
    else:
        if isinstance(data, int):
            body = bytes([data & 0xFF] * byte_count)
        else:
            body = data[:byte_count]
            if len(body) < byte_count:
                body = body + bytes(byte_count - len(body))
        payload = bytes([ID_DAP_SWD_SEQUENCE, 1, encoded_count]) + body
    resp = dap_xfer(dev, payload, timeout_ms)
    expect_ok(resp, ID_DAP_SWD_SEQUENCE)
    return resp


def dap_setup(dev, clock_hz: int, idle_cycles: int, timeout_ms: int) -> None:
    expect_connect(dap_xfer(dev, [ID_DAP_CONNECT, DAP_PORT_SWD], timeout_ms))
    expect_ok(dap_xfer(dev, [ID_DAP_SWJ_CLOCK] + list(struct.pack("<I", clock_hz)), timeout_ms),
              ID_DAP_SWJ_CLOCK)
    expect_ok(dap_xfer(dev, [ID_DAP_SWD_CONFIGURE, 0x00], timeout_ms), ID_DAP_SWD_CONFIGURE)
    expect_ok(dap_xfer(dev, [ID_DAP_TRANSFER_CONFIGURE, idle_cycles & 0xFF, 0xFF, 0x00, 0x00, 0x00],
                       timeout_ms), ID_DAP_TRANSFER_CONFIGURE)

    dap_swj_sequence(dev, 64, 0xFF, timeout_ms)
    dap_swj_sequence(dev, 16, bytes([0x9E, 0xE7]), timeout_ms)
    dap_swj_sequence(dev, 64, 0xFF, timeout_ms)
    dap_swj_sequence(dev, 8, 0x00, timeout_ms)


def dap_transfer_read_idcode(dev, count: int, timeout_ms: int) -> bytes:
    request = DP_IDCODE | DAP_TRANSFER_RNW
    payload = bytearray([ID_DAP_TRANSFER, 0x00, count & 0xFF])
    payload.extend([request] * count)
    return dap_xfer(dev, payload, timeout_ms)


def dap_transfer_write_select(dev, count: int, timeout_ms: int) -> bytes:
    payload = bytearray([ID_DAP_TRANSFER, 0x00, count & 0xFF])
    for i in range(count):
        payload.append(DP_SELECT)
        payload.extend(struct.pack("<I", i & 0xFF))
    return dap_xfer(dev, payload, timeout_ms)


def run_stimulus(dev, stimulus: str, args: argparse.Namespace) -> bytes:
    if stimulus == "line":
        dap_swj_sequence(dev, args.line_bits, 0xFF, args.timeout_ms)
        return b"line"
    if stimulus == "sequence-out":
        return dap_swd_sequence(dev, args.sequence_bits, "out", args.sequence_fill, args.timeout_ms)
    if stimulus == "sequence-in":
        return dap_swd_sequence(dev, args.sequence_bits, "in", 0, args.timeout_ms)
    if stimulus == "transfer-read":
        return dap_transfer_read_idcode(dev, args.transfers, args.timeout_ms)
    if stimulus == "transfer-write":
        return dap_transfer_write_select(dev, args.transfers, args.timeout_ms)
    raise ValueError(f"unknown stimulus: {stimulus}")


def parse_sr(path: Path) -> tuple[float, dict[str, int], list[int]]:
    with zipfile.ZipFile(path) as zf:
        metadata = zf.read("metadata").decode("utf-8", errors="replace")
        parser = configparser.ConfigParser()
        parser.read_file(io.StringIO(metadata))
        dev = parser["device 1"]
        unitsize = int(dev.get("unitsize", "1"))
        samplerate = parse_samplerate_text(dev["samplerate"])
        probes: dict[str, int] = {}
        for key, value in dev.items():
            if key.startswith("probe"):
                probes[value] = int(key[5:]) - 1

        capture_name = dev.get("capturefile", "logic-1")
        prefix = capture_name + "-"
        chunks = [name for name in zf.namelist() if name.startswith(prefix) and name[len(prefix):].isdigit()]
        chunks.sort(key=lambda name: int(name[len(prefix):]))
        raw = b"".join(zf.read(name) for name in chunks)

    if unitsize == 1:
        samples = list(raw)
    elif unitsize == 2:
        samples = list(struct.unpack("<" + "H" * (len(raw) // 2), raw))
    elif unitsize == 4:
        samples = list(struct.unpack("<" + "I" * (len(raw) // 4), raw))
    else:
        raise SystemExit(f"unsupported SR unitsize: {unitsize}")
    return samplerate, probes, samples


def channel_edges(samples: list[int], bit: int) -> list[tuple[int, bool]]:
    mask = 1 << bit
    if not samples:
        return []
    prev = bool(samples[0] & mask)
    edges: list[tuple[int, bool]] = []
    for idx, sample in enumerate(samples[1:], start=1):
        cur = bool(sample & mask)
        if cur != prev:
            edges.append((idx, cur))
            prev = cur
    return edges


def level(samples: list[int], bit: int, idx: int) -> int:
    idx = max(0, min(idx, len(samples) - 1))
    return 1 if (samples[idx] & (1 << bit)) else 0


def add_labels(labels: list[str], name: str, count: int) -> None:
    labels.extend([name] * max(0, count))


def labels_for_stimulus(stimulus: str, transfers: int, idle_cycles: int,
                        line_bits: int, sequence_bits: int) -> list[str]:
    labels: list[str] = []
    if stimulus == "line":
        add_labels(labels, "line_reset", line_bits)
    elif stimulus == "sequence-out":
        add_labels(labels, "swd_sequence_out", sequence_bits)
    elif stimulus == "sequence-in":
        add_labels(labels, "swd_sequence_in", sequence_bits)
    elif stimulus == "transfer-read":
        for _ in range(transfers):
            add_labels(labels, "request", 8)
            add_labels(labels, "turnaround_host_to_target", 1)
            add_labels(labels, "ack", 3)
            add_labels(labels, "read_data", 32)
            add_labels(labels, "read_parity", 1)
            add_labels(labels, "turnaround_target_to_host", 1)
            add_labels(labels, "idle", idle_cycles)
    elif stimulus == "transfer-write":
        for _ in range(transfers):
            add_labels(labels, "request", 8)
            add_labels(labels, "turnaround_host_to_target", 1)
            add_labels(labels, "ack", 3)
            add_labels(labels, "turnaround_target_to_host", 1)
            add_labels(labels, "write_data", 32)
            add_labels(labels, "write_parity", 1)
            add_labels(labels, "idle", idle_cycles)
    else:
        raise ValueError(stimulus)
    return labels


def nearest_after(values: list[int], start_idx: int, threshold: int) -> int | None:
    for value in values[start_idx:]:
        if value > threshold:
            return value
    return None


def summarize_values(values: list[float]) -> dict[str, float | None]:
    if not values:
        return {"min": None, "median": None, "max": None}
    return {
        "min": min(values),
        "median": statistics.median(values),
        "max": max(values),
    }


def phase_summary_to_lines(summaries: dict[str, dict[str, float | int | None]]) -> list[str]:
    lines = []
    header = (
        "phase,bit_count,period_ns_min,period_ns_median,period_ns_max,"
        "low_ns_min,low_ns_median,low_ns_max,high_ns_min,high_ns_median,high_ns_max,"
        "duty_median_pct,freq_khz_median"
    )
    lines.append(header)
    for phase, summary in summaries.items():
        if "bit_count" not in summary:
            continue
        lines.append(
            f"{phase},{summary['bit_count']},"
            f"{fmt(summary['period_ns_min'])},{fmt(summary['period_ns_median'])},{fmt(summary['period_ns_max'])},"
            f"{fmt(summary['low_ns_min'])},{fmt(summary['low_ns_median'])},{fmt(summary['low_ns_max'])},"
            f"{fmt(summary['high_ns_min'])},{fmt(summary['high_ns_median'])},{fmt(summary['high_ns_max'])},"
            f"{fmt(summary['duty_median_pct'])},{fmt(summary['freq_khz_median'])}"
        )
    return lines


def fmt(value: float | int | None) -> str:
    if value is None:
        return ""
    if isinstance(value, int):
        return str(value)
    if math.isnan(value):
        return ""
    return f"{value:.3f}"


def analyze_capture(sr: Path, stimulus: str, args: argparse.Namespace) -> dict[str, dict[str, float | int | None]]:
    samplerate, probes, samples = parse_sr(sr)
    if args.swclk not in probes:
        raise SystemExit(f"{args.swclk} missing from capture probes={probes}")
    if args.swdio not in probes:
        raise SystemExit(f"{args.swdio} missing from capture probes={probes}")

    swclk_bit = probes[args.swclk]
    swdio_bit = probes[args.swdio]
    edges = channel_edges(samples, swclk_bit)
    rising = [idx for idx, high in edges if high]
    falling = [idx for idx, high in edges if not high]
    labels = labels_for_stimulus(stimulus, args.transfers, args.idle_cycles,
                                 args.line_bits, args.sequence_bits)
    usable_bits = min(len(labels), len(rising))
    summaries: dict[str, dict[str, float | int | None]] = {}
    if usable_bits == 0:
        return summaries

    fall_ptr = 0
    phase_periods: dict[str, list[float]] = {}
    phase_lows: dict[str, list[float]] = {}
    phase_highs: dict[str, list[float]] = {}
    phase_bits: dict[str, int] = {}

    for i in range(usable_bits):
        phase = labels[i]
        phase_bits[phase] = phase_bits.get(phase, 0) + 1
        rise = rising[i]
        while fall_ptr < len(falling) and falling[fall_ptr] < rise:
            fall_ptr += 1

        prev_fall = falling[fall_ptr - 1] if fall_ptr > 0 else None
        next_fall = falling[fall_ptr] if fall_ptr < len(falling) and falling[fall_ptr] > rise else None
        if i + 1 < len(rising):
            period_ns = (rising[i + 1] - rise) / samplerate * 1e9
            phase_periods.setdefault(phase, []).append(period_ns)
        if prev_fall is not None:
            low_ns = (rise - prev_fall) / samplerate * 1e9
            phase_lows.setdefault(phase, []).append(low_ns)
        if next_fall is not None:
            high_ns = (next_fall - rise) / samplerate * 1e9
            phase_highs.setdefault(phase, []).append(high_ns)

    order = [
        "line_reset",
        "swd_sequence_out",
        "swd_sequence_in",
        "request",
        "turnaround_host_to_target",
        "ack",
        "read_data",
        "read_parity",
        "turnaround_target_to_host",
        "write_data",
        "write_parity",
        "idle",
    ]
    for phase in order:
        if phase not in phase_bits:
            continue
        periods = summarize_values(phase_periods.get(phase, []))
        lows = summarize_values(phase_lows.get(phase, []))
        highs = summarize_values(phase_highs.get(phase, []))
        low_med = lows["median"]
        high_med = highs["median"]
        period_med = periods["median"]
        duty = None
        if isinstance(low_med, float) and isinstance(high_med, float) and (low_med + high_med) > 0:
            duty = high_med / (low_med + high_med) * 100.0
        freq = None
        if isinstance(period_med, float) and period_med > 0:
            freq = 1e6 / period_med
        summaries[phase] = {
            "bit_count": phase_bits[phase],
            "period_ns_min": periods["min"],
            "period_ns_median": periods["median"],
            "period_ns_max": periods["max"],
            "low_ns_min": lows["min"],
            "low_ns_median": lows["median"],
            "low_ns_max": lows["max"],
            "high_ns_min": highs["min"],
            "high_ns_median": highs["median"],
            "high_ns_max": highs["max"],
            "duty_median_pct": duty,
            "freq_khz_median": freq,
        }

    if stimulus.startswith("transfer") and len(rising) >= 12:
        ack_bits = [level(samples, swdio_bit, rising[i]) for i in range(9, min(12, len(rising)))]
        if len(ack_bits) == 3:
            ack = ack_bits[0] | (ack_bits[1] << 1) | (ack_bits[2] << 2)
            summaries.setdefault("_decode", {})["first_ack"] = ack
    return summaries


def convert_to_dsview(sr: Path) -> Path | None:
    script = ROOT / "skill" / "sr_to_dsview_fast.py"
    if not script.exists():
        return None
    cp = subprocess.run([sys.executable, str(script), str(sr), "--force"], text=True)
    if cp.returncode != 0:
        return None
    dsl = sr.with_suffix(".dsl")
    return dsl if dsl.exists() else None


def apply_delay_args(args: argparse.Namespace) -> None:
    if getattr(args, "clear_delay", False):
        control_set_delay("clear", 0, args.timeout_ms)
    if getattr(args, "all_delay", None) is not None:
        control_set_delay("all", args.all_delay, args.timeout_ms)
    for name in ("line", "write", "read", "cycle"):
        value = getattr(args, f"{name}_delay", None)
        if value is not None:
            control_set_delay(name, value, args.timeout_ms)


def capture_one(stimulus: str, args: argparse.Namespace, suffix: str = "") -> CaptureResult:
    CAPTURE_DIR.mkdir(parents=True, exist_ok=True)
    driver = resolve_driver(args.driver)
    stem = (
        f"swd_phase_{stimulus}_{args.clock // 1000}k"
        f"{('_' + suffix) if suffix else ''}_{datetime.now().strftime('%Y%m%d_%H%M%S')}"
    )
    sr = CAPTURE_DIR / f"{stem}.sr"

    control_set_swd_io_mode(args.io_mode, args.spi_khz, args.timeout_ms)
    apply_delay_args(args)

    dev = find_device(claim=True)
    stimulus_response = b""
    try:
        dap_setup(dev, args.clock, args.idle_cycles, args.timeout_ms)
        delay_status = control_get_delay_from_device(dev, args.timeout_ms)
        if stimulus == "transfer-write":
            dap_transfer_read_idcode(dev, 1, args.timeout_ms)
        capture_cmd = [
            "sigrok-cli",
            "--driver", driver,
            "--config", f"samplerate={args.samplerate}",
            "--config", f"voltage_threshold={args.threshold}",
            "--config", f"captureratio={args.capture_ratio}",
            "--channels", args.channels,
            "--samples", str(args.samples),
            "--output-file", str(sr),
        ]
        if args.trigger:
            capture_cmd.extend(["--triggers", args.trigger])

        proc = subprocess.Popen(capture_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            time.sleep(args.arm_delay)
            stimulus_response = run_stimulus(dev, stimulus, args)
            stdout, stderr = proc.communicate(timeout=args.capture_timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            stdout, stderr = proc.communicate()
            if stdout:
                print(stdout, end="")
            if stderr:
                print(stderr, end="")
            raise SystemExit(f"capture timed out waiting for trigger: {stimulus}")
        if stdout:
            print(stdout, end="")
        if stderr:
            print(stderr, end="")
        if proc.returncode != 0:
            raise SystemExit(proc.returncode)
    finally:
        try:
            dap_xfer(dev, [ID_DAP_DISCONNECT], args.timeout_ms)
        except Exception:
            pass
        try:
            usb.util.release_interface(dev, INTERFACE_DAP)
        finally:
            usb.util.dispose_resources(dev)

    if not sr.exists():
        raise SystemExit(f"capture did not create {sr}")

    dsl = convert_to_dsview(sr)
    summaries = analyze_capture(sr, stimulus, args)
    response_hex = stimulus_response[:96].hex()
    analysis_txt = sr.with_suffix(".phase.txt")
    analysis_json = sr.with_suffix(".phase.json")

    lines = [
        f"sr={sr}",
        f"dsl={dsl or ''}",
        f"stimulus={stimulus}",
        f"clock_hz={args.clock}",
        f"idle_cycles={args.idle_cycles}",
        f"transfers={args.transfers}",
        f"io_mode={args.io_mode}",
        f"delay_status={delay_status}",
        f"stimulus_response={response_hex}",
        "",
    ]
    lines.extend(phase_summary_to_lines(summaries))
    analysis_txt.write_text("\n".join(lines) + "\n", encoding="utf-8")
    analysis_json.write_text(json.dumps({
        "sr": str(sr),
        "dsl": str(dsl) if dsl else None,
        "stimulus": stimulus,
        "clock_hz": args.clock,
        "idle_cycles": args.idle_cycles,
        "transfers": args.transfers,
        "io_mode": args.io_mode,
        "delay_status": delay_status,
        "stimulus_response": response_hex,
        "summaries": summaries,
    }, indent=2), encoding="utf-8")

    print("\n".join(lines))
    return CaptureResult(sr, dsl, analysis_txt, analysis_json, response_hex, summaries)


def measure(args: argparse.Namespace) -> int:
    stimuli = ["line", "transfer-read", "transfer-write", "sequence-out", "sequence-in"] \
        if args.stimulus == "all" else [args.stimulus]
    results = [capture_one(stimulus, args) for stimulus in stimuli]
    summary = CAPTURE_DIR / f"swd_phase_measure_summary_{datetime.now().strftime('%Y%m%d_%H%M%S')}.json"
    summary.write_text(json.dumps([{
        "sr": str(result.sr),
        "dsl": str(result.dsl) if result.dsl else None,
        "analysis_txt": str(result.analysis_txt),
        "analysis_json": str(result.analysis_json),
        "stimulus_response": result.stimulus_response,
        "summaries": result.summaries,
    } for result in results], indent=2), encoding="utf-8")
    print(f"summary={summary}")
    return 0


def summarize_capture_for_verify(result: CaptureResult, clock_hz: int) -> dict[str, object]:
    meta = json.loads(result.analysis_json.read_text(encoding="utf-8"))
    return {
        "stimulus": meta["stimulus"],
        "clock_hz": clock_hz,
        "sr": str(result.sr),
        "dsl": str(result.dsl) if result.dsl else None,
        "analysis_txt": str(result.analysis_txt),
        "analysis_json": str(result.analysis_json),
        "delay_status": meta["delay_status"],
        "stimulus_response": result.stimulus_response,
        "summaries": result.summaries,
    }


def write_verify_markdown(path: Path, results: list[dict[str, object]]) -> None:
    lines = [
        "# SWD GPIO Auto Delay Verification",
        "",
        f"Generated: {datetime.now().isoformat(timespec='seconds')}",
        "",
        "## Effective Delay Table",
        "",
        "| Requested clock | fast | line | write | read | cycle |",
        "|---:|---:|---:|---:|---:|---:|",
    ]
    for clock_result in results:
        captures = clock_result.get("captures", [])
        status = captures[0]["delay_status"] if captures else {}
        lines.append(
            f"| {clock_result['clock_hz']} | "
            f"{status.get('fast_clock', '')} | "
            f"{status.get('effective_line_delay', '')} | "
            f"{status.get('effective_write_delay', '')} | "
            f"{status.get('effective_read_delay', '')} | "
            f"{status.get('effective_cycle_delay', '')} |"
        )

    lines.extend([
        "",
        "## Phase Timing",
        "",
        "| Clock | Stimulus | Phase | Bits | Period ns min/median/max | Low ns median | High ns median | Duty % median | Freq kHz median |",
        "|---:|---|---|---:|---:|---:|---:|---:|---:|",
    ])
    for clock_result in results:
        for capture in clock_result.get("captures", []):
            for phase, summary in capture.get("summaries", {}).items():
                if phase.startswith("_"):
                    continue
                period = (
                    f"{fmt(summary.get('period_ns_min'))}/"
                    f"{fmt(summary.get('period_ns_median'))}/"
                    f"{fmt(summary.get('period_ns_max'))}"
                )
                lines.append(
                    f"| {clock_result['clock_hz']} | {capture['stimulus']} | {phase} | "
                    f"{summary.get('bit_count', '')} | {period} | "
                    f"{fmt(summary.get('low_ns_median'))} | "
                    f"{fmt(summary.get('high_ns_median'))} | "
                    f"{fmt(summary.get('duty_median_pct'))} | "
                    f"{fmt(summary.get('freq_khz_median'))} |"
                )
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def verify_auto(args: argparse.Namespace) -> int:
    clocks = parse_clock_list(args.clocks)
    if not clocks:
        raise SystemExit("no clocks specified")

    run_id = datetime.now().strftime("%Y%m%d_%H%M%S")
    run_dir = CAPTURE_DIR / f"swd_auto_delay_verify_{run_id}"
    run_dir.mkdir(parents=True, exist_ok=True)
    stimuli = ["line", "transfer-read", "transfer-write", "sequence-out", "sequence-in"] \
        if args.stimulus == "all" else [args.stimulus]
    results: list[dict[str, object]] = []

    for clock_hz in clocks:
        print(f"=== verify-auto clock={clock_hz} Hz ===")
        clock_args = argparse.Namespace(**vars(args))
        clock_args.clock = clock_hz
        clock_args.clear_delay = True
        clock_args.all_delay = None
        clock_args.line_delay = None
        clock_args.write_delay = None
        clock_args.read_delay = None
        clock_args.cycle_delay = None

        captures = []
        for stimulus in stimuli:
            result = capture_one(stimulus, clock_args,
                                 suffix=f"auto_verify_{clock_hz // 1000}k")
            captures.append(summarize_capture_for_verify(result, clock_hz))
        results.append({
            "clock_hz": clock_hz,
            "captures": captures,
        })
        (run_dir / "verify_results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")

    result_path = run_dir / "verify_results.json"
    markdown_path = run_dir / "verify_summary.md"
    write_verify_markdown(markdown_path, results)
    print(f"verify_results={result_path}")
    print(f"verify_summary={markdown_path}")
    return 0


def median_freq_for_phase(result: CaptureResult, phase: str) -> float | None:
    summary = result.summaries.get(phase)
    if not summary:
        return None
    value = summary.get("freq_khz_median")
    return float(value) if isinstance(value, (int, float)) else None


def autotune(args: argparse.Namespace) -> int:
    phase = args.phase
    selector = args.selector
    if selector == "auto":
        if phase not in PHASE_TO_SELECTOR:
            raise SystemExit(f"cannot infer selector for phase {phase!r}")
        selector = PHASE_TO_SELECTOR[phase]

    if args.stimulus == "auto":
        if phase == "line_reset":
            args.stimulus = "line"
        elif phase in ("ack", "read_data", "read_parity", "turnaround_target_to_host", "idle"):
            args.stimulus = "transfer-read"
        elif phase in ("request", "write_data", "write_parity"):
            args.stimulus = "transfer-write"
        elif phase == "swd_sequence_out":
            args.stimulus = "sequence-out"
        elif phase == "swd_sequence_in":
            args.stimulus = "sequence-in"
        else:
            args.stimulus = "transfer-read"

    low = args.min_delay
    high = args.max_delay
    target = args.target_khz
    trials: list[dict[str, object]] = []
    best: dict[str, object] | None = None

    for trial in range(args.iterations):
        delay = (low + high) // 2
        control_set_delay(selector, delay, args.timeout_ms)
        setattr(args, f"{selector}_delay", delay)
        result = capture_one(args.stimulus, args, suffix=f"{phase}_delay{delay}")
        freq = median_freq_for_phase(result, phase)
        item = {
            "trial": trial,
            "selector": selector,
            "delay": delay,
            "phase": phase,
            "freq_khz_median": freq,
            "sr": str(result.sr),
            "analysis": str(result.analysis_txt),
        }
        trials.append(item)
        if freq is not None:
            error = abs(freq - target)
            if best is None or error < float(best["error_khz"]):
                best = {**item, "error_khz": error}
            if freq > target:
                low = delay + 1
            else:
                high = delay - 1
        else:
            low = delay + 1

    if best is not None:
        control_set_delay(selector, int(best["delay"]), args.timeout_ms)
    summary = CAPTURE_DIR / f"swd_delay_autotune_{phase}_{target:.0f}k_{datetime.now().strftime('%Y%m%d_%H%M%S')}.json"
    summary.write_text(json.dumps({
        "phase": phase,
        "selector": selector,
        "target_khz": target,
        "best": best,
        "trials": trials,
    }, indent=2), encoding="utf-8")
    print(f"autotune_summary={summary}")
    print(f"best={best}")
    return 0


def set_phase_delay_arg(args: argparse.Namespace, selector: str, delay: int | None) -> None:
    attr = f"{selector}_delay"
    if hasattr(args, attr):
        setattr(args, attr, delay)


def max_delay_for_clock(clock_hz: int) -> int:
    if clock_hz <= 0:
        return 2000
    # Enough for 100 kHz with margin, without wasting captures at high speed.
    target_khz = max(1, clock_hz // 1000)
    return max(64, min(8000, int((2000000 + target_khz - 1) // target_khz)))


def autotune_phase_once(base_args: argparse.Namespace, clock_hz: int, phase: str,
                        target_khz: float, iteration_count: int) -> dict[str, object]:
    selector = PHASE_TO_SELECTOR[phase]
    tune_args = argparse.Namespace(**vars(base_args))
    tune_args.clock = clock_hz
    tune_args.phase = phase
    tune_args.selector = selector
    tune_args.stimulus = "auto"
    tune_args.target_khz = target_khz
    tune_args.min_delay = 0
    tune_args.max_delay = max_delay_for_clock(clock_hz)
    tune_args.iterations = iteration_count
    set_phase_delay_arg(tune_args, selector, None)

    low = tune_args.min_delay
    high = tune_args.max_delay
    trials: list[dict[str, object]] = []
    best: dict[str, object] | None = None

    if tune_args.stimulus == "auto":
        if phase == "line_reset":
            tune_args.stimulus = "line"
        elif phase in ("ack", "read_data", "read_parity", "turnaround_target_to_host", "idle"):
            tune_args.stimulus = "transfer-read"
        elif phase in ("request", "write_data", "write_parity"):
            tune_args.stimulus = "transfer-write"
        elif phase == "swd_sequence_out":
            tune_args.stimulus = "sequence-out"
        elif phase == "swd_sequence_in":
            tune_args.stimulus = "sequence-in"
        else:
            tune_args.stimulus = "transfer-read"

    for trial in range(iteration_count):
        delay = (low + high) // 2
        control_set_delay(selector, delay, tune_args.timeout_ms)
        set_phase_delay_arg(tune_args, selector, delay)
        result = capture_one(tune_args.stimulus, tune_args,
                             suffix=f"sweep_{clock_hz // 1000}k_{phase}_delay{delay}")
        freq = median_freq_for_phase(result, phase)
        item = {
            "trial": trial,
            "selector": selector,
            "delay": delay,
            "phase": phase,
            "freq_khz_median": freq,
            "sr": str(result.sr),
            "dsl": str(result.dsl) if result.dsl else None,
            "analysis": str(result.analysis_txt),
        }
        trials.append(item)
        if freq is not None:
            error = abs(freq - target_khz)
            if best is None or error < float(best["error_khz"]):
                best = {**item, "error_khz": error}
            if freq > target_khz:
                low = delay + 1
            else:
                high = delay - 1
        else:
            low = delay + 1

    if best is not None:
        control_set_delay(selector, int(best["delay"]), tune_args.timeout_ms)
        set_phase_delay_arg(base_args, selector, int(best["delay"]))
    return {
        "clock_hz": clock_hz,
        "target_khz": target_khz,
        "phase": phase,
        "selector": selector,
        "best": best,
        "trials": trials,
    }


def parse_clock_list(text: str) -> list[int]:
    clocks: list[int] = []
    for part in text.split(","):
        part = part.strip()
        if not part:
            continue
        if part.lower().endswith("khz"):
            clocks.append(int(float(part[:-3]) * 1000))
        elif part.lower().endswith("mhz"):
            clocks.append(int(float(part[:-3]) * 1000000))
        else:
            clocks.append(int(part))
    return clocks


def sweep(args: argparse.Namespace) -> int:
    clocks = parse_clock_list(args.clocks)
    phases = [part.strip() for part in args.phases.split(",") if part.strip()]
    if not clocks:
        raise SystemExit("no clocks specified")
    if not phases:
        raise SystemExit("no phases specified")

    sweep_id = datetime.now().strftime("%Y%m%d_%H%M%S")
    run_dir = CAPTURE_DIR / f"swd_delay_sweep_{sweep_id}"
    run_dir.mkdir(parents=True, exist_ok=True)
    results: list[dict[str, object]] = []

    for clock_hz in clocks:
        print(f"=== sweep clock={clock_hz} Hz ===")
        args.clock = clock_hz
        control_set_delay("clear", 0, args.timeout_ms)
        for selector in ("line", "write", "read", "cycle"):
            set_phase_delay_arg(args, selector, None)
        target_khz = clock_hz / 1000.0
        clock_result: dict[str, object] = {
            "clock_hz": clock_hz,
            "target_khz": target_khz,
            "tunes": [],
        }
        for phase in phases:
            tune = autotune_phase_once(args, clock_hz, phase, target_khz, args.iterations)
            clock_result["tunes"].append(tune)
        final_stimuli = ["line", "transfer-read", "transfer-write", "sequence-out", "sequence-in"] \
            if args.final_stimulus == "all" else [args.final_stimulus]
        final_results = []
        for stimulus in final_stimuli:
            measured = capture_one(stimulus, args, suffix=f"sweep_final_{clock_hz // 1000}k")
            final_results.append({
                "stimulus": stimulus,
                "sr": str(measured.sr),
                "dsl": str(measured.dsl) if measured.dsl else None,
                "analysis_txt": str(measured.analysis_txt),
                "analysis_json": str(measured.analysis_json),
                "summaries": measured.summaries,
            })
        clock_result["final"] = {
            "delay_status": control_get_delay(args.timeout_ms),
            "captures": final_results,
        }
        results.append(clock_result)
        (run_dir / "sweep_results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")

    out = run_dir / "sweep_results.json"
    print(f"sweep_results={out}")
    return 0


def analyze_existing(args: argparse.Namespace) -> int:
    summaries = analyze_capture(Path(args.sr), args.stimulus, args)
    print("\n".join(phase_summary_to_lines(summaries)))
    return 0


def add_common_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--clock", type=int, default=1_000_000, help="DAP SWJ clock in Hz.")
    parser.add_argument("--io-mode", choices=tuple(IO_MODES), default="gpio")
    parser.add_argument("--spi-khz", type=int, default=1000)
    parser.add_argument("--idle-cycles", type=int, default=8)
    parser.add_argument("--transfers", type=int, default=4)
    parser.add_argument("--line-bits", type=int, default=128)
    parser.add_argument("--sequence-bits", type=int, default=64)
    parser.add_argument("--sequence-fill", type=lambda x: int(x, 0), default=0xA5)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--clear-delay", action="store_true")
    parser.add_argument("--all-delay", type=int)
    parser.add_argument("--line-delay", type=int)
    parser.add_argument("--write-delay", type=int)
    parser.add_argument("--read-delay", type=int)
    parser.add_argument("--cycle-delay", type=int)
    parser.add_argument("--swdio", default="CH8")
    parser.add_argument("--swclk", default="CH9")


def add_capture_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--samplerate", default="500MHz")
    parser.add_argument("--samples", default="20000000")
    parser.add_argument("--threshold", default="0.9-0.9")
    parser.add_argument("--capture-ratio", type=int, default=1)
    parser.add_argument("--channels", default="CH8,CH9,CH10,CH11")
    parser.add_argument("--trigger", default="CH9=r")
    parser.add_argument("--arm-delay", type=float, default=1.0)
    parser.add_argument("--capture-timeout", type=float, default=30.0)


def main(argv: Iterable[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Measure and autotune HB Probe GPIO bitbang SWD delays per phase."
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_set = sub.add_parser("set-delay", help="Set or clear runtime SWD delay override.")
    p_set.add_argument("selector", choices=tuple(DELAY_SELECTORS))
    p_set.add_argument("delay", type=int, nargs="?", default=0)
    p_set.add_argument("--timeout-ms", type=int, default=2000)

    p_status = sub.add_parser("status", help="Read runtime SWD delay status.")
    p_status.add_argument("--timeout-ms", type=int, default=2000)

    p_measure = sub.add_parser("measure", help="Capture and report phase timing.")
    p_measure.add_argument("--stimulus", choices=("all", "line", "sequence-out", "sequence-in",
                                                  "transfer-read", "transfer-write"), default="all")
    add_common_args(p_measure)
    add_capture_args(p_measure)

    p_verify_auto = sub.add_parser("verify-auto", help="Cross-platform multi-clock auto-delay verification.")
    p_verify_auto.add_argument("--clocks", default="100000,500000,1000000,2000000,5000000,10000000")
    p_verify_auto.add_argument("--stimulus", choices=("all", "line", "sequence-out", "sequence-in",
                                                      "transfer-read", "transfer-write"), default="all")
    add_common_args(p_verify_auto)
    add_capture_args(p_verify_auto)

    p_autotune = sub.add_parser("autotune", help="Binary-search one selector for one measured phase.")
    p_autotune.add_argument("--phase", required=True,
                            choices=tuple(PHASE_TO_SELECTOR) + ("request",))
    p_autotune.add_argument("--selector", choices=("auto", "line", "write", "read", "cycle"), default="auto")
    p_autotune.add_argument("--stimulus", choices=("auto", "line", "sequence-out", "sequence-in",
                                                   "transfer-read", "transfer-write"), default="auto")
    p_autotune.add_argument("--target-khz", type=float, required=True)
    p_autotune.add_argument("--min-delay", type=int, default=0)
    p_autotune.add_argument("--max-delay", type=int, default=2000)
    p_autotune.add_argument("--iterations", type=int, default=8)
    add_common_args(p_autotune)
    add_capture_args(p_autotune)

    p_sweep = sub.add_parser("sweep", help="Autotune selected phases across multiple SWJ clocks.")
    p_sweep.add_argument("--clocks", default="100000,500000,1000000,2000000,5000000,10000000")
    p_sweep.add_argument("--phases", default="read_data,write_data,idle,line_reset")
    p_sweep.add_argument("--iterations", type=int, default=6)
    p_sweep.add_argument("--final-stimulus", choices=("all", "line", "sequence-out", "sequence-in",
                                                      "transfer-read", "transfer-write"), default="all")
    add_common_args(p_sweep)
    add_capture_args(p_sweep)

    p_analyze = sub.add_parser("analyze", help="Analyze an existing sigrok .sr file.")
    p_analyze.add_argument("sr")
    p_analyze.add_argument("--stimulus", choices=("line", "sequence-out", "sequence-in",
                                                  "transfer-read", "transfer-write"), required=True)
    add_common_args(p_analyze)

    args = parser.parse_args(argv)
    if args.command == "set-delay":
        control_set_delay(args.selector, args.delay, args.timeout_ms)
        print(json.dumps(control_get_delay(args.timeout_ms), indent=2))
        return 0
    if args.command == "status":
        print(json.dumps(control_get_delay(args.timeout_ms), indent=2))
        return 0
    if args.command == "measure":
        return measure(args)
    if args.command == "verify-auto":
        return verify_auto(args)
    if args.command == "autotune":
        return autotune(args)
    if args.command == "sweep":
        return sweep(args)
    if args.command == "analyze":
        return analyze_existing(args)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
