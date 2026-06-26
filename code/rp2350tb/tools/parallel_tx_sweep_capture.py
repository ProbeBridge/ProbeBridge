#!/usr/bin/env python3
from __future__ import annotations

import argparse
import configparser
import csv
import json
import re
import subprocess
import sys
import time
import zipfile
from datetime import datetime
from pathlib import Path

import serial
from serial.tools import list_ports


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_CAPTURE_ROOT = ROOT / "capture"
DSL_CONVERTER = Path(r"G:\agent_test_project\daplinkv2_hw\skill\sr_to_dsview_fast.py")


def parse_rate(text: str) -> float:
    value = text.strip().replace(" ", "")
    match = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)(Hz|kHz|MHz|GHz|hz|khz|mhz|ghz)?", value)
    if not match:
        raise ValueError(f"unsupported samplerate: {text!r}")
    scale = {
        None: 1.0,
        "hz": 1.0,
        "khz": 1e3,
        "mhz": 1e6,
        "ghz": 1e9,
    }[match.group(2).lower() if match.group(2) else None]
    return float(match.group(1)) * scale


def resolve_serial_port(port: str) -> str:
    if port.lower() != "auto":
        return port
    for item in list_ports.comports():
        if item.vid == 0xCAFE and item.pid == 0x4010:
            return item.device
    raise SystemExit("parallel_tx_hid CDC port not found; expected VID_CAFE PID_4010")


def resolve_driver(driver: str) -> str:
    if driver.lower() != "auto":
        return driver
    cp = subprocess.run(["sigrok-cli", "--scan"], capture_output=True, text=True, timeout=10)
    text = (cp.stdout or "") + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=[^\s]+)", text)
    if not match:
        raise SystemExit("Kingst LA5016 not found by sigrok-cli --scan")
    return match.group(1)


def send_console_command(port: str, command: str, settle_s: float = 0.05) -> str:
    with serial.Serial(port, 115200, timeout=0.2) as ser:
        time.sleep(0.05)
        ser.reset_input_buffer()
        ser.write((command + "\n").encode("ascii"))
        ser.flush()
        time.sleep(settle_s)
        return ser.read(4096).decode("utf-8", "replace")


def configure_burst(port: str, *, edge: int, freq_hz: int, burst_words: int) -> str:
    log = []
    log.append(send_console_command(port, "stop", 0.05))
    log.append(send_console_command(port, f"cfg 0 {edge} {freq_hz} 1 0 {burst_words}", 0.05))
    log.append(send_console_command(port, "status", 0.10))
    return "".join(log)


def capture_sr(args: argparse.Namespace, driver: str, port: str, sr_path: Path, edge: int) -> tuple[str, str, str]:
    capture_samples = args.samples
    if args.counter_period_words:
        samplerate_hz = parse_rate(args.samplerate)
        freq_hz = int(round(args.current_freq_hz))
        samples_per_word = samplerate_hz / freq_hz
        post_trigger_ratio = max(0.01, (100.0 - float(args.capture_ratio)) / 100.0)
        capture_samples = int(args.counter_period_words * samples_per_word / post_trigger_ratio + args.sample_margin)
    cmd = [
        "sigrok-cli",
        "--driver",
        driver,
        "--config",
        f"samplerate={args.samplerate}",
        "--config",
        f"voltage_threshold={args.threshold}",
        "--config",
        f"captureratio={args.capture_ratio}",
        "--channels",
        args.channels,
        "--triggers",
        f"{args.trigger_channel}={args.trigger_edge}",
        "--samples",
        str(capture_samples),
        "--output-file",
        str(sr_path),
    ]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        serial_log = send_console_command(port, "start", args.post_start_delay)
        stdout, stderr = proc.communicate(timeout=args.capture_timeout)
    except Exception:
        proc.kill()
        proc.communicate()
        raise
    if proc.returncode != 0:
        raise RuntimeError(
            "sigrok capture failed\n"
            + "cmd=" + " ".join(cmd) + "\n"
            + (stdout or "")
            + (stderr or "")
        )
    if not sr_path.exists():
        raise RuntimeError(f"capture did not create {sr_path}")
    return stdout or "", stderr or "", serial_log


def channel_index(channel_names: list[str], channel: str) -> int:
    lowered = channel.lower()
    for idx, name in enumerate(channel_names):
        if name.lower() == lowered:
            return idx
    raise ValueError(f"channel {channel!r} not found in {channel_names}")


def default_data_channels(data_bits: int, data_first_bit: int) -> list[str]:
    return [f"CH{data_first_bit + bit}" for bit in range(data_bits)]


def parse_data_channels(text: str, data_bits: int, data_first_bit: int) -> list[str]:
    if not text.strip():
        return default_data_channels(data_bits, data_first_bit)
    channels = [item.strip() for item in text.split(",") if item.strip()]
    if len(channels) != data_bits:
        raise ValueError(f"--data-channels must provide exactly {data_bits} channels, got {len(channels)}")
    return channels


def expected_visible_word(counter_start: int, index: int, data_first_bit: int, data_bits: int) -> int:
    return ((counter_start + index) >> data_first_bit) & ((1 << data_bits) - 1)


def make_parallel_decoder_json(
    sr_path: Path,
    *,
    channel_names: list[str],
    clock_channel: str,
    data_channels: list[str],
    data_first_bit: int,
    data_bits: int,
    sample_edge: str,
) -> Path:
    clk = channel_index(channel_names, clock_channel)

    channels = [{"clk": clk}]
    for bit, data_channel in enumerate(data_channels):
        channels.append({f"d{bit}": channel_index(channel_names, data_channel)})
    decoders = [{
        "id": "parallel",
        "channel": channels,
        "options": {
            "clock_edge": sample_edge,
            "reset_polarity": "low-active",
            "wordsize": 0,
            "endianness": "little",
        },
        "version": 2,
        "label": f"Parallel TXD{data_first_bit}-TXD{data_first_bit + data_bits - 1}",
        "stacked decoders": [],
        "view_index": 0,
        "show": {"parallel": True},
    }]

    json_path = sr_path.with_suffix(".dsview_decoders.json")
    json_path.write_text(json.dumps(decoders, indent=2), encoding="utf-8")
    return json_path


def infer_edge_from_name(path: Path) -> str:
    if "_falling_" in path.stem:
        return "falling"
    return "rising"


def stable_sample_edge(data_change_edge: str) -> str:
    return "falling" if data_change_edge == "rising" else "rising"


def convert_to_dsl(
    sr_path: Path,
    *,
    clock_channel: str = "CH15",
    data_channels: list[str] | None = None,
    data_first_bit: int = 0,
    data_bits: int = 14,
    sample_edge: str | None = None,
) -> Path:
    dsl_path = sr_path.with_suffix(".dsl")
    _, probes, _ = load_sr(sr_path)
    active_data_channels = data_channels or default_data_channels(data_bits, data_first_bit)
    decoder_json = make_parallel_decoder_json(
        sr_path,
        channel_names=probes,
        clock_channel=clock_channel,
        data_channels=active_data_channels,
        data_first_bit=data_first_bit,
        data_bits=data_bits,
        sample_edge=sample_edge or stable_sample_edge(infer_edge_from_name(sr_path)),
    )
    subprocess.run(
        [
            sys.executable,
            str(DSL_CONVERTER),
            str(sr_path),
            "-o",
            str(dsl_path),
            "--force",
            "--no-default-decoders",
            "--decoder-json",
            str(decoder_json),
        ],
        cwd=ROOT,
        check=True,
    )
    return dsl_path


def load_sr(sr_path: Path) -> tuple[float, list[str], list[int]]:
    with zipfile.ZipFile(sr_path) as zf:
        cfg = configparser.ConfigParser()
        cfg.optionxform = str
        cfg.read_string(zf.read("metadata").decode("utf-8", "replace"))
        dev = cfg["device 1"]
        samplerate = parse_rate(dev["samplerate"])
        unitsize = int(dev["unitsize"])
        total_probes = int(dev["total probes"])
        probes = [dev[f"probe{i}"] for i in range(1, total_probes + 1)]
        logic_names = sorted(
            (name for name in zf.namelist() if name.startswith("logic-1-")),
            key=lambda name: int(name.rsplit("-", 1)[1]),
        )
        raw = b"".join(zf.read(name) for name in logic_names)

    samples = [
        int.from_bytes(raw[i:i + unitsize], "little")
        for i in range(0, len(raw) - (len(raw) % unitsize), unitsize)
    ]
    return samplerate, probes, samples


def verify_capture(
    sr_path: Path,
    *,
    clock_channel: str,
    marker_channel: str,
    data_channels: list[str],
    data_first_bit: int,
    data_bits: int,
    edge: int,
    sample_offset: int,
    expected_freq_hz: int,
    counter_start: int,
    skip_edges: int,
) -> dict[str, object]:
    samplerate, probes, samples = load_sr(sr_path)
    if clock_channel not in probes:
        raise RuntimeError(f"{clock_channel} not found in capture probes: {probes}")
    clk_bit = probes.index(clock_channel)
    marker_bit = probes.index(marker_channel) if marker_channel in probes else None
    data_channel_bits = [probes.index(channel) for channel in data_channels]
    data_mask = (1 << data_bits) - 1

    rising: list[int] = []
    falling: list[int] = []
    prev = (samples[0] >> clk_bit) & 1
    for idx, value in enumerate(samples[1:], start=1):
        cur = (value >> clk_bit) & 1
        if cur != prev:
            if cur:
                rising.append(idx)
            else:
                falling.append(idx)
            prev = cur

    raw_selected_edges = rising if edge == 0 else falling
    if marker_bit is None:
        selected_edges = raw_selected_edges
    else:
        selected_edges = [idx for idx in raw_selected_edges if ((samples[idx] >> marker_bit) & 1)]
    if skip_edges > 0:
        selected_edges = selected_edges[skip_edges:]

    periods = [selected_edges[i + 1] - selected_edges[i] for i in range(len(selected_edges) - 1)]
    median_period = sorted(periods)[len(periods) // 2] if periods else 0

    high_widths: list[int] = []
    low_widths: list[int] = []
    falling_pos = 0
    for rise in rising:
        if marker_bit is not None and ((samples[rise] >> marker_bit) & 1) == 0:
            continue
        while falling_pos < len(falling) and falling[falling_pos] <= rise:
            falling_pos += 1
        if falling_pos < len(falling):
            high_widths.append(falling[falling_pos] - rise)
    rising_pos = 0
    for fall in falling:
        if marker_bit is not None and ((samples[fall] >> marker_bit) & 1) == 0:
            continue
        while rising_pos < len(rising) and rising[rising_pos] <= fall:
            rising_pos += 1
        if rising_pos < len(rising):
            low_widths.append(rising[rising_pos] - fall)
    high_median = sorted(high_widths)[len(high_widths) // 2] if high_widths else 0
    low_median = sorted(low_widths)[len(low_widths) // 2] if low_widths else 0
    duty_pct = (
        high_median / (high_median + low_median) * 100.0
        if (high_median + low_median) > 0
        else 0.0
    )

    def sample_words(offset: int) -> list[int]:
        words: list[int] = []
        for edge_idx in selected_edges:
            sample_idx = edge_idx + offset
            if sample_idx < len(samples):
                sample = samples[sample_idx]
                word = 0
                for bit, channel_bit in enumerate(data_channel_bits):
                    if (sample >> channel_bit) & 1:
                        word |= 1 << bit
                words.append(word & data_mask)
        return words

    def count_increment_errors(words: list[int]) -> int:
        total = 0
        for idx in range(len(words) - 1):
            expected = expected_visible_word(counter_start, skip_edges + idx + 1, data_first_bit, data_bits)
            if words[idx + 1] != expected:
                total += 1
        return total

    offset_candidates: list[int]
    if sample_offset < 0 and median_period:
        offset_candidates = list(range(1, max(2, median_period)))
    elif sample_offset < 0:
        offset_candidates = [1]
    else:
        offset_candidates = [sample_offset]

    offset_scores = []
    for candidate in offset_candidates:
        candidate_words = sample_words(candidate)
        offset_scores.append({
            "sample_offset": candidate,
            "checked_words": len(candidate_words),
            "increment_errors": count_increment_errors(candidate_words),
        })
    best_score = min(
        offset_scores,
        key=lambda row: (row["increment_errors"], -row["checked_words"], abs(row["sample_offset"] - (median_period // 2 if median_period else 1))),
    )
    effective_sample_offset = int(best_score["sample_offset"])
    words = sample_words(effective_sample_offset)

    errors = []
    increment_errors = 0
    for idx in range(len(words) - 1):
        expected = expected_visible_word(counter_start, skip_edges + idx + 1, data_first_bit, data_bits)
        if words[idx + 1] != expected:
            increment_errors += 1
            if len(errors) >= 16:
                continue
            errors.append({
                "index": idx,
                "word": words[idx],
                "next": words[idx + 1],
                "expected_next": expected,
            })

    counter_errors = 0
    first_counter_errors = []
    bit_errors = [0 for _ in range(data_bits)]
    for idx, word in enumerate(words):
        expected_word = expected_visible_word(counter_start, skip_edges + idx, data_first_bit, data_bits)
        mismatch = word ^ expected_word
        if mismatch:
            counter_errors += 1
            if len(first_counter_errors) < 16:
                first_counter_errors.append({
                    "index": idx,
                    "word": word,
                    "expected": expected_word,
                    "xor": mismatch,
                })
            for bit in range(data_bits):
                if mismatch & (1 << bit):
                    bit_errors[bit] += 1

    if len(selected_edges) >= 2:
        measured_freq = (len(selected_edges) - 1) * samplerate / (selected_edges[-1] - selected_edges[0])
    else:
        measured_freq = 0.0
    freq_error_pct = ((measured_freq - expected_freq_hz) / expected_freq_hz * 100.0) if expected_freq_hz else 0.0
    top_bit_errors = [
        {"bit": bit, "errors": count}
        for bit, count in sorted(enumerate(bit_errors), key=lambda item: item[1], reverse=True)
        if count
    ][:8]

    result = {
        "sr": str(sr_path),
        "samplerate_hz": samplerate,
        "sample_count": len(samples),
        "probes": probes,
        "clock_channel": clock_channel,
        "marker_channel": marker_channel,
        "data_channels": data_channels,
        "data_first_bit": data_first_bit,
        "edge": "rising" if edge == 0 else "falling",
        "expected_freq_hz": expected_freq_hz,
        "measured_freq_hz": measured_freq,
        "freq_error_pct": freq_error_pct,
        "selected_edge_count": len(selected_edges),
        "raw_selected_edge_count": len(raw_selected_edges),
        "skip_edges": skip_edges,
        "sample_offset": effective_sample_offset,
        "offset_scores": offset_scores[:32],
        "checked_words": len(words),
        "increment_errors": increment_errors,
        "first_errors": errors,
        "counter_start": counter_start,
        "counter_errors": counter_errors,
        "first_counter_errors": first_counter_errors,
        "bit_errors": bit_errors,
        "top_bit_errors": top_bit_errors,
        "first_words_hex": [f"0x{word:04x}" for word in words[:16]],
        "period_samples_min": min(periods) if periods else None,
        "period_samples_median": median_period if periods else None,
        "period_samples_max": max(periods) if periods else None,
        "period_ns_median": median_period / samplerate * 1e9 if periods else None,
        "high_samples_median": high_median if high_widths else None,
        "low_samples_median": low_median if low_widths else None,
        "duty_cycle_pct": duty_pct if high_widths and low_widths else None,
        "high_ns_median": high_median / samplerate * 1e9 if high_widths else None,
        "low_ns_median": low_median / samplerate * 1e9 if low_widths else None,
        "pass": len(words) >= 16 and increment_errors == 0 and abs(freq_error_pct) <= 2.0,
    }
    sr_path.with_suffix(".verify.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def run_sigrok_parallel_half(
    sr_path: Path,
    *,
    clock_channel: str,
    data_channels: list[str],
    edge_name: str,
) -> list[dict[str, int]]:
    decoder_parts = [f"parallel:clk={clock_channel}"]
    for bit, data_channel in enumerate(data_channels):
        decoder_parts.append(f"d{bit}={data_channel}")
    decoder_parts.append(f"clock_edge={edge_name}")
    decoder_spec = ":".join(decoder_parts)
    cp = subprocess.run(
        [
            "sigrok-cli",
            "-i",
            str(sr_path),
            "-P",
            decoder_spec,
            "--protocol-decoder-samplenum",
        ],
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=60,
    )
    text = (cp.stdout or "") + (cp.stderr or "")
    rows: list[dict[str, int]] = []
    for line in text.splitlines():
        match = re.search(r"(\d+)-(\d+)\s+parallel-\d+:\s+([0-9a-fA-F]+)", line)
        if not match:
            continue
        rows.append({
            "start_sample": int(match.group(1)),
            "end_sample": int(match.group(2)),
            "value": int(match.group(3), 16),
        })
    if not rows:
        raise RuntimeError(f"sigrok parallel decoder produced no rows for {sr_path}\n{text}")
    return rows


def sigrok_parallel_decode_verify(
    sr_path: Path,
    *,
    clock_channel: str,
    data_channels: list[str],
    data_first_bit: int,
    data_bits: int,
    sample_edge: str,
    counter_start: int,
) -> dict[str, object]:
    low_bits = min(data_bits, 8)
    high_bits = max(0, data_bits - low_bits)
    low_rows = run_sigrok_parallel_half(
        sr_path,
        clock_channel=clock_channel,
        data_channels=data_channels[:low_bits],
        edge_name=sample_edge,
    )
    if high_bits:
        high_rows = run_sigrok_parallel_half(
            sr_path,
            clock_channel=clock_channel,
            data_channels=data_channels[low_bits:],
            edge_name=sample_edge,
        )
    else:
        high_rows = [{"start_sample": row["start_sample"], "end_sample": row["end_sample"], "value": 0} for row in low_rows]

    count = min(len(low_rows), len(high_rows))
    data_mask = (1 << data_bits) - 1
    words = [
        (low_rows[idx]["value"] | (high_rows[idx]["value"] << 8)) & data_mask
        for idx in range(count)
    ]

    alignment_scores = []
    max_skip = min(8, max(0, count - 16))
    for skip in range(max_skip + 1):
        counter_error_count = 0
        increment_error_count = 0
        for idx, word in enumerate(words[skip:]):
            expected = expected_visible_word(counter_start, idx, data_first_bit, data_bits)
            if word != expected:
                counter_error_count += 1
        for idx in range(skip, count - 1):
            expected_next = expected_visible_word(counter_start, idx + 1 - skip, data_first_bit, data_bits)
            if words[idx + 1] != expected_next:
                increment_error_count += 1
        alignment_scores.append({
            "skip_rows": skip,
            "counter_errors": counter_error_count,
            "increment_errors": increment_error_count,
        })
    best_alignment = min(
        alignment_scores,
        key=lambda row: (row["counter_errors"], row["increment_errors"], row["skip_rows"]),
    )
    skip_rows = int(best_alignment["skip_rows"])

    rows = []
    increment_errors = int(best_alignment["increment_errors"])
    counter_errors = int(best_alignment["counter_errors"])
    first_errors = []
    for idx, word in enumerate(words):
        used = idx >= skip_rows
        expected = (
            expected_visible_word(counter_start, idx - skip_rows, data_first_bit, data_bits)
            if used
            else None
        )
        ok = bool(used and word == expected)
        if used and not ok and len(first_errors) < 16:
            first_errors.append({
                "index": idx,
                "word": word,
                "expected": expected,
            })
        rows.append({
            "index": idx,
            "start_sample": low_rows[idx]["start_sample"],
            "end_sample": low_rows[idx]["end_sample"],
            "low": low_rows[idx]["value"],
            "high": high_rows[idx]["value"],
            "word": word,
            "expected": expected,
            "used": used,
            "pass": ok,
        })

    csv_path = sr_path.with_suffix(".parallel_decode.csv")
    with csv_path.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(
            f,
            fieldnames=["index", "start_sample", "end_sample", "low", "high", "word", "expected", "used", "pass"],
        )
        writer.writeheader()
        writer.writerows(rows)

    result = {
        "sr": str(sr_path),
        "clock_channel": clock_channel,
        "data_channels": data_channels,
        "data_first_bit": data_first_bit,
        "data_bits": data_bits,
        "data_change_edge": infer_edge_from_name(sr_path),
        "sample_edge": sample_edge,
        "low_decoder_bits": low_bits,
        "high_decoder_bits": high_bits,
        "note": "data_change_edge is the firmware edge where data changes; sample_edge is the sigrok/DSView parallel decoder clock_edge. data_first_bit identifies which TXD bit is mapped to decoder d0. sigrok-cli parallel decoder is run as halves to avoid this local decoder build's >8-bit binary output overflow; DSView DSL embeds one parallel decoder for the selected data bus.",
        "low_rows": len(low_rows),
        "high_rows": len(high_rows),
        "checked_words": count,
        "used_words": count - skip_rows,
        "skip_rows": skip_rows,
        "alignment_scores": alignment_scores,
        "increment_errors": increment_errors,
        "counter_errors": counter_errors,
        "first_errors": first_errors,
        "first_words_hex": [f"0x{row['word']:04x}" for row in rows[:16]],
        "csv": str(csv_path),
        "pass": count >= 16 and increment_errors == 0 and counter_errors == 0,
    }
    json_path = sr_path.with_suffix(".parallel_decode.json")
    json_path.write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def write_summary(out_dir: Path, rows: list[dict[str, object]]) -> None:
    json_path = out_dir / "summary.json"
    csv_path = out_dir / "summary.csv"
    md_path = out_dir / "summary.md"
    json_path.write_text(json.dumps(rows, indent=2), encoding="utf-8")

    fields = [
        "freq_mhz",
        "edge",
        "pass",
        "checked_words",
        "increment_errors",
        "counter_errors",
        "top_bit_errors",
        "measured_freq_hz",
        "freq_error_pct",
        "period_samples_median",
        "period_ns_median",
        "high_samples_median",
        "low_samples_median",
        "duty_cycle_pct",
        "sr",
        "dsl",
    ]
    with csv_path.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=fields, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)

    passed = sum(1 for row in rows if row.get("pass"))
    lines = [
        "# Parallel TX Sweep Summary",
        "",
        f"Cases: {len(rows)}",
        f"Passed: {passed}",
        f"Failed: {len(rows) - passed}",
        "",
        "| MHz | Edge | Pass | Checked | Errors | Measured Hz |",
        "| ---: | --- | --- | ---: | ---: | ---: |",
    ]
    for row in rows:
        lines.append(
            f"| {row['freq_mhz']} | {row['edge']} | {row['pass']} | "
            f"{row['checked_words']} | {row['increment_errors']} | "
            f"{float(row['measured_freq_hz']):.1f} |"
        )
    md_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def reanalyze_existing(args: argparse.Namespace, out_dir: Path) -> int:
    edge_map = {"rising": 0, "falling": 1}
    rows: list[dict[str, object]] = []
    for sr_path in sorted(out_dir.glob("parallel_tx_*_*mhz.sr")):
        match = re.fullmatch(r"parallel_tx_(rising|falling)_([0-9]+)mhz", sr_path.stem)
        if not match:
            continue
        edge_name = match.group(1)
        mhz = int(match.group(2))
        dsl_path = sr_path.with_suffix(".dsl")
        if args.regenerate_dsl or not dsl_path.exists():
            dsl_path = convert_to_dsl(
                sr_path,
                clock_channel=args.clock_channel,
                data_channels=args.data_channels_list,
                data_first_bit=args.data_first_bit,
                data_bits=args.data_bits,
                sample_edge=stable_sample_edge(edge_name),
            )
        result = verify_capture(
            sr_path,
            clock_channel=args.clock_channel,
            marker_channel=args.marker_channel,
            data_channels=args.data_channels_list,
            data_first_bit=args.data_first_bit,
            data_bits=args.data_bits,
            edge=edge_map[edge_name],
            sample_offset=args.sample_offset,
            expected_freq_hz=mhz * 1_000_000,
            counter_start=args.counter_start,
            skip_edges=args.skip_edges,
        )
        if args.sigrok_parallel_verify:
            result["sigrok_parallel"] = sigrok_parallel_decode_verify(
                sr_path,
                clock_channel=args.clock_channel,
                data_channels=args.data_channels_list,
                data_first_bit=args.data_first_bit,
                data_bits=args.data_bits,
                sample_edge=stable_sample_edge(edge_name),
                counter_start=args.counter_start,
            )
        rows.append({
            "freq_mhz": mhz,
            "edge": edge_name,
            "dsl": str(dsl_path),
            **result,
        })
        print(
            f"[reanalyze {edge_name} {mhz}MHz] pass={result['pass']} "
            f"checked={result['checked_words']} inc_errors={result['increment_errors']} "
            f"counter_errors={result['counter_errors']} bits={result['top_bit_errors']}"
        )
    rows.sort(key=lambda row: (row["edge"], int(row["freq_mhz"])))
    write_summary(out_dir, rows)
    failed = [row for row in rows if not row.get("pass")]
    print(f"summary={out_dir / 'summary.md'}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Sweep RP2350 parallel TX frequency/edge and verify captures.")
    parser.add_argument("--port", default="auto")
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--start-mhz", type=int, default=1)
    parser.add_argument("--stop-mhz", type=int, default=50)
    parser.add_argument("--step-mhz", type=int, default=1)
    parser.add_argument("--edges", default="rising,falling")
    parser.add_argument("--samplerate", default="500MHz")
    parser.add_argument("--samples", type=int, default=200000)
    parser.add_argument(
        "--counter-period-words",
        type=int,
        default=0,
        help="override --samples to capture this many transmitted counter words, e.g. 65536 for one counter16 period",
    )
    parser.add_argument(
        "--sample-margin",
        type=int,
        default=4096,
        help="extra logic-analyzer samples added when --counter-period-words is used",
    )
    parser.add_argument("--burst-words", type=int, default=8192)
    parser.add_argument("--channels", default="CH0,CH1,CH2,CH3,CH4,CH5,CH6,CH7,CH8,CH9,CH10,CH11,CH12,CH13,CH14,CH15")
    parser.add_argument("--clock-channel", default="CH15")
    parser.add_argument("--trigger-channel", default="CH14")
    parser.add_argument("--marker-channel", default="CH14")
    parser.add_argument("--trigger-edge", default="r")
    parser.add_argument("--data-bits", type=int, default=14)
    parser.add_argument(
        "--data-first-bit",
        type=int,
        default=0,
        help="TXD bit number mapped to decoder d0; use 2 when CH2..CH15 carry TXD2..TXD15",
    )
    parser.add_argument(
        "--data-channels",
        default="",
        help="comma-separated logic-analyzer channels mapped to decoder d0..dN; default is CH<data-first-bit> upward",
    )
    parser.add_argument("--threshold", default="0.9-0.9")
    parser.add_argument("--capture-ratio", type=int, default=10)
    parser.add_argument("--capture-timeout", type=float, default=15.0)
    parser.add_argument("--arm-delay", type=float, default=1.0)
    parser.add_argument("--post-start-delay", type=float, default=0.05)
    parser.add_argument("--sample-offset", type=int, default=-1,
                        help="samples after selected edge; -1 samples near middle of measured period")
    parser.add_argument("--counter-start", type=lambda x: int(x, 0), default=0)
    parser.add_argument("--skip-edges", type=int, default=0)
    parser.add_argument("--output-dir", default="")
    parser.add_argument("--reanalyze-dir", default="")
    parser.add_argument("--regenerate-dsl", action="store_true")
    parser.add_argument("--sigrok-parallel-verify", action="store_true")
    parser.add_argument("--parallel-decode-sr", default="")
    parser.add_argument(
        "--parallel-decode-edge",
        choices=["rising", "falling"],
        default="",
        help="sigrok/DSView parallel decoder sampling edge; this is not the firmware data-change edge",
    )
    args = parser.parse_args()
    args.data_channels_list = parse_data_channels(args.data_channels, args.data_bits, args.data_first_bit)

    if args.parallel_decode_sr:
        sr_path = Path(args.parallel_decode_sr)
        data_change_edge = infer_edge_from_name(sr_path)
        sample_edge = args.parallel_decode_edge or stable_sample_edge(data_change_edge)
        dsl_path = convert_to_dsl(
            sr_path,
            clock_channel=args.clock_channel,
            data_channels=args.data_channels_list,
            data_first_bit=args.data_first_bit,
            data_bits=args.data_bits,
            sample_edge=sample_edge,
        )
        result = sigrok_parallel_decode_verify(
            sr_path,
            clock_channel=args.clock_channel,
            data_channels=args.data_channels_list,
            data_first_bit=args.data_first_bit,
            data_bits=args.data_bits,
            sample_edge=sample_edge,
            counter_start=args.counter_start,
        )
        print(json.dumps({"dsl": str(dsl_path), **result}, indent=2))
        return 0 if result["pass"] else 1

    if args.reanalyze_dir:
        return reanalyze_existing(args, Path(args.reanalyze_dir))

    port = resolve_serial_port(args.port)
    driver = resolve_driver(args.driver)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = Path(args.output_dir) if args.output_dir else DEFAULT_CAPTURE_ROOT / f"parallel_tx_sweep_{stamp}"
    out_dir.mkdir(parents=True, exist_ok=True)

    edge_map = {"rising": 0, "falling": 1, "rise": 0, "fall": 1, "0": 0, "1": 1}
    edges = [edge_map[item.strip().lower()] for item in args.edges.split(",") if item.strip()]
    rows: list[dict[str, object]] = []

    print(f"serial_port={port}")
    print(f"driver={driver}")
    print(f"output_dir={out_dir}")

    for edge in edges:
        edge_name = "rising" if edge == 0 else "falling"
        for mhz in range(args.start_mhz, args.stop_mhz + 1, args.step_mhz):
            freq_hz = mhz * 1_000_000
            base = f"parallel_tx_{edge_name}_{mhz:02d}mhz"
            sr_path = out_dir / f"{base}.sr"

            print(f"[{edge_name} {mhz}MHz] configure")
            serial_log = configure_burst(port, edge=edge, freq_hz=freq_hz, burst_words=args.burst_words)
            (out_dir / f"{base}.serial.log").write_text(serial_log, encoding="utf-8")

            print(f"[{edge_name} {mhz}MHz] capture")
            args.current_freq_hz = freq_hz
            stdout, stderr, start_log = capture_sr(args, driver, port, sr_path, edge)
            with (out_dir / f"{base}.serial.log").open("a", encoding="utf-8") as f:
                f.write(start_log)
            (out_dir / f"{base}.sigrok.stdout.txt").write_text(stdout, encoding="utf-8")
            (out_dir / f"{base}.sigrok.stderr.txt").write_text(stderr, encoding="utf-8")

            print(f"[{edge_name} {mhz}MHz] convert dsl")
            dsl_path = convert_to_dsl(
                sr_path,
                clock_channel=args.clock_channel,
                data_channels=args.data_channels_list,
                data_first_bit=args.data_first_bit,
                data_bits=args.data_bits,
                sample_edge=stable_sample_edge(edge_name),
            )

            print(f"[{edge_name} {mhz}MHz] verify")
            result = verify_capture(
                sr_path,
                clock_channel=args.clock_channel,
                marker_channel=args.marker_channel,
                data_channels=args.data_channels_list,
                data_first_bit=args.data_first_bit,
                data_bits=args.data_bits,
                edge=edge,
                sample_offset=args.sample_offset,
                expected_freq_hz=freq_hz,
                counter_start=args.counter_start,
                skip_edges=args.skip_edges,
            )
            if args.sigrok_parallel_verify:
                result["sigrok_parallel"] = sigrok_parallel_decode_verify(
                    sr_path,
                    clock_channel=args.clock_channel,
                    data_channels=args.data_channels_list,
                    data_first_bit=args.data_first_bit,
                    data_bits=args.data_bits,
                    sample_edge=stable_sample_edge(edge_name),
                    counter_start=args.counter_start,
                )
            row = {
                "freq_mhz": mhz,
                "edge": edge_name,
                "dsl": str(dsl_path),
                **result,
            }
            rows.append(row)
            write_summary(out_dir, rows)
            print(f"[{edge_name} {mhz}MHz] pass={row['pass']} checked={row['checked_words']} errors={row['increment_errors']}")

    send_console_command(port, "stop", 0.05)
    write_summary(out_dir, rows)
    failed = [row for row in rows if not row.get("pass")]
    print(f"summary={out_dir / 'summary.md'}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
