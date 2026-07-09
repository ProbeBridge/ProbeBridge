#!/usr/bin/env python3
"""Capture DSLogic U2Pro16 and write both sigrok .sr and DSView .dsl files."""

from __future__ import annotations

import argparse
import configparser
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
HELPER = ROOT / "skill" / "hb-dslogic-capture" / "build" / "hb-dslogic-capture"
if os.name == "nt" and not HELPER.exists():
    HELPER = HELPER.with_suffix(".exe")
CONVERTER = ROOT / "skill" / "sr_to_dsview_fast.py"
RES_DIR = ROOT.parent / "HBView" / "DSView" / "res"


def parse_rate(text: str) -> int:
    value = text.strip().lower().replace(" ", "")
    match = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)(hz|khz|mhz|ghz|k|m|g)?", value)
    if not match:
        raise argparse.ArgumentTypeError(f"invalid rate: {text}")
    scale = {
        None: 1,
        "hz": 1,
        "khz": 1_000,
        "k": 1_000,
        "mhz": 1_000_000,
        "m": 1_000_000,
        "ghz": 1_000_000_000,
        "g": 1_000_000_000,
    }[match.group(2)]
    return int(float(match.group(1)) * scale + 0.5)


def parse_channels(text: str) -> list[int]:
    channels: list[int] = []
    for item in text.split(","):
        item = item.strip()
        if not item:
            continue
        if "-" in item:
            a, b = (int(x, 0) for x in item.split("-", 1))
            if b < a:
                raise argparse.ArgumentTypeError(f"invalid channel range: {item}")
            channels.extend(range(a, b + 1))
        else:
            channels.append(int(item, 0))
    if not channels:
        raise argparse.ArgumentTypeError("empty channel list")
    if any(ch < 0 or ch > 31 for ch in channels):
        raise argparse.ArgumentTypeError("channels must be 0..31")
    return channels


def default_output_path(path_text: str) -> Path:
    path = Path(path_text)
    if path.parent == Path("."):
        path = ROOT / "capture" / path
    if path.suffix.lower() != ".sr":
        path = path.with_suffix(".sr")
    if not path.name.startswith(("hb_", "ds_")):
        path = path.with_name(f"ds_{path.name}")
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def sr_samplerate_text(sample_rate_hz: int) -> str:
    return f"{sample_rate_hz} Hz"


def write_sigrok_sr_from_dslogic_raw(
    raw_path: Path,
    sr_path: Path,
    sample_rate_hz: int,
    channels: list[int],
) -> int:
    raw = raw_path.read_bytes()
    channel_count = len(channels)
    group_bytes = channel_count * 8
    if group_bytes <= 0:
        raise ValueError("channel_count must be positive")
    group_count = len(raw) // group_bytes
    raw = raw[:group_count * group_bytes]
    sample_count = group_count * 64
    unitsize = 1 if channel_count <= 8 else 2 if channel_count <= 16 else 4
    logic = bytearray(sample_count * unitsize)

    for group in range(group_count):
        group_base = group * group_bytes
        out_base = group * 64 * unitsize
        for local_ch in range(channel_count):
            ch_base = group_base + local_ch * 8
            mask = 1 << local_ch
            for byte_idx in range(8):
                value = raw[ch_base + byte_idx]
                if value == 0:
                    continue
                for bit in range(8):
                    if value & (1 << bit):
                        sample = byte_idx * 8 + bit
                        out = out_base + sample * unitsize
                        logic[out] |= mask & 0xFF
                        if unitsize > 1:
                            logic[out + 1] |= (mask >> 8) & 0xFF
                        if unitsize > 2:
                            logic[out + 2] |= (mask >> 16) & 0xFF
                            logic[out + 3] |= (mask >> 24) & 0xFF

    cfg = configparser.ConfigParser()
    cfg.optionxform = str
    cfg["global"] = {"sigrok version": "0.6.0"}
    dev = {
        "capturefile": "logic-1",
        "total probes": str(channel_count),
        "samplerate": sr_samplerate_text(sample_rate_hz),
        "unitsize": str(unitsize),
    }
    for idx, ch in enumerate(channels, start=1):
        dev[f"probe{idx}"] = f"CH{ch}"
    cfg["device 1"] = dev
    with tempfile.NamedTemporaryFile("w", delete=False, encoding="utf-8") as meta_file:
        cfg.write(meta_file, space_around_delimiters=False)
        meta_tmp = Path(meta_file.name)
    try:
        with zipfile.ZipFile(sr_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as zf:
            zf.writestr("version", "2")
            zf.write(meta_tmp, "metadata")
            zf.writestr("logic-1-1", bytes(logic))
    finally:
        meta_tmp.unlink(missing_ok=True)
    return sample_count


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--samplerate", required=True, help="sample rate, e.g. 1GHz")
    parser.add_argument("--samples", required=True, type=int, help="samples per enabled channel")
    parser.add_argument("--channels", required=True, help="e.g. 5,7 or 0-15")
    parser.add_argument("--out", required=True, help="output .sr path; bare names go under capture/")
    parser.add_argument("--threshold", default="1.8", help="logic threshold voltage")
    parser.add_argument("--channel-mode", default="24", help="DSLogic channel mode id")
    parser.add_argument("--device-index", type=int, help="DSLogic device index")
    parser.add_argument("--trigger", help="DSLogic trigger, e.g. CH8=f or 8=falling")
    parser.add_argument("--trigger-pos", default="10", help="trigger position percent")
    parser.add_argument(
        "--decoder",
        action="append",
        default=[],
        help="Embed a DSView/sigrok decoder preset in the .dsl file; repeatable.",
    )
    parser.add_argument(
        "--map",
        action="append",
        default=[],
        metavar="ROLE=CHANNEL",
        help="Bind decoder role to capture channel index/name, e.g. clk=CH7.",
    )
    parser.add_argument(
        "--decoder-option",
        action="append",
        default=[],
        metavar="KEY=VALUE",
        help="Override decoder option in the embedded .dsl decoder settings.",
    )
    parser.add_argument(
        "--decoder-json",
        action="append",
        default=[],
        metavar="FILE",
        help="Append raw DSView decoder JSON object or array to the .dsl file.",
    )
    parser.add_argument(
        "--no-default-decoders",
        action="store_true",
        help="Do not auto-embed default decoder presets for known channel sets.",
    )
    parser.add_argument(
        "--session-json",
        metavar="FILE",
        help="Embed raw DSView session JSON object in the .dsl file.",
    )
    parser.add_argument("--keep-raw", action="store_true", help="keep intermediate raw file")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    sample_rate_hz = parse_rate(args.samplerate)
    channels = parse_channels(args.channels)
    sr_path = default_output_path(args.out)
    raw_path = sr_path.with_suffix(".raw")
    env = os.environ.copy()
    if os.name == "nt":
        env["PATH"] = os.pathsep.join([
            r"C:\msys64\ucrt64\bin",
            r"C:\msys64\usr\bin",
            env.get("PATH", ""),
        ])

    cmd = [
        str(HELPER),
        "--res-dir", str(RES_DIR),
        "--samplerate", args.samplerate,
        "--samples", str(args.samples),
        "--channels", args.channels,
        "--channel-mode", str(args.channel_mode),
        "--threshold", str(args.threshold),
        "--raw-out", str(raw_path),
    ]
    if args.device_index is not None:
        cmd.extend(["--device-index", str(args.device_index)])
    if args.trigger:
        cmd.extend(["--trigger", args.trigger])
        cmd.extend(["--trigger-pos", str(args.trigger_pos)])
    if args.verbose:
        cmd.append("--verbose")
    subprocess.run(cmd, cwd=ROOT, env=env, check=True)

    sample_count = write_sigrok_sr_from_dslogic_raw(raw_path, sr_path, sample_rate_hz, channels)
    dsl_path = sr_path.with_suffix(".dsl")
    convert_cmd = [sys.executable, str(CONVERTER), str(sr_path), "-o", str(dsl_path), "--force"]
    for decoder in args.decoder:
        convert_cmd.extend(["--decoder", decoder])
    for mapping in args.map:
        convert_cmd.extend(["--map", mapping])
    for option in args.decoder_option:
        convert_cmd.extend(["--decoder-option", option])
    for decoder_json in args.decoder_json:
        convert_cmd.extend(["--decoder-json", decoder_json])
    if args.no_default_decoders:
        convert_cmd.append("--no-default-decoders")
    if args.session_json:
        convert_cmd.extend(["--session-json", args.session_json])
    subprocess.run(convert_cmd, cwd=ROOT, check=True)
    if not args.keep_raw:
        raw_path.unlink(missing_ok=True)
    print(f"dslogic-capture: samples={sample_count} sr={sr_path} dsl={dsl_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
