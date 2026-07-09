#!/usr/bin/env python3
"""Convert sigrok .sr captures to DSView native .dsl files.

DSView does not load .dsl through sigrok's srzip reader. Its source code expects:

- zip member "header" with [version] and [header] sections
- optional "decoders" and "session" JSON members
- one file per logic channel named L-<channel>/<block>
- each logic channel file bit-packs one channel, 8 samples per byte

This tool reads a sigrok srzip .sr capture and emits that DSView layout.

Decoder presets can be embedded, for example:

  python3 skill/sr_to_dsview_fast.py capture.sr --decoder swd \
    --map swclk=CH9 --map swdio=CH8 --force

By default, captures that contain CH5/CH6/CH7/CH8 get the QSPI command-phase
SPI decoder preset embedded as dq1=CH5, dq0=CH6, sck=CH7 and cs=CH8. Captures
that contain CH8 and CH9 get the SWD decoder preset embedded as swdio=CH8 and
swclk=CH9.
"""

from __future__ import annotations

import argparse
import configparser
import json
import math
import sys
import time
import zipfile
from pathlib import Path


DECODER_CONFIG_VERSION = 2


SPI_SHOW = {
    "1:spi": True,
    "1:spi: MISO bits": False,
    "1:spi: MISO data": True,
    "1:spi: MISO transfer": True,
    "1:spi: MOSI bits": False,
    "1:spi: MOSI data": True,
    "1:spi: MOSI transfer": True,
    "1:spi: Other": True,
}


DECODER_PRESETS = {
    "swd": {
        "id": "swd",
        "label": "SWD",
        "required": ("swclk", "swdio"),
        "optional": (),
        "defaults": {"swclk": ("CH9", 1), "swdio": ("CH8", 0)},
        "options": {"strict_start": "no"},
    },
    "spi": {
        "id": "1:spi",
        "label": "SPI",
        "required": ("clk",),
        "optional": ("miso", "mosi", "cs"),
        "defaults": {"clk": ("CH0", 0), "miso": ("CH1", 1), "mosi": ("CH2", 2), "cs": ("CH3", 3)},
        "options": {
            "cs_polarity": "active-low",
            "cpol": 0,
            "cpha": 0,
            "bitorder": "msb-first",
            "wordsize": 8,
            "frame": "yes",
        },
        "show": SPI_SHOW,
    },
    "qspi": {
        "id": "1:spi",
        "label": "QSPI CMD",
        "required": ("clk", "mosi", "cs"),
        "optional": ("miso",),
        "defaults": {
            "clk": ("CH7", 3),
            "mosi": ("CH6", 2),
            "miso": ("CH5", 1),
            "cs": ("CH8", 4),
        },
        "options": {
            "cs_polarity": "active-low",
            "cpol": 0,
            "cpha": 0,
            "bitorder": "msb-first",
            "wordsize": 8,
            "frame": "yes",
        },
        "show": SPI_SHOW,
    },
    "i2c": {
        "id": "0:i2c",
        "label": "I2C",
        "required": ("scl", "sda"),
        "optional": (),
        "defaults": {"scl": ("CH0", 0), "sda": ("CH1", 1)},
        "options": {"address_format": "unshifted"},
    },
    "uart": {
        "id": "0:uart",
        "label": "UART",
        "required": ("rxtx",),
        "optional": (),
        "defaults": {"rxtx": ("CH0", 0)},
        "options": {
            "baudrate": 115200,
            "num_data_bits": 8,
            "parity_type": "none",
            "parity_check": "yes",
            "num_stop_bits": 1.0,
            "bit_order": "lsb-first",
            "format": "hex",
            "invert": "no",
            "anno_startstop": "no",
        },
    },
    "jtag": {
        "id": "jtag",
        "label": "JTAG",
        "required": ("tdi", "tdo", "tck", "tms"),
        "optional": ("trst", "srst", "rtck"),
        "defaults": {"tdi": ("CH0", 0), "tdo": ("CH1", 1), "tck": ("CH2", 2), "tms": ("CH3", 3)},
        "options": {},
    },
}


def default_output_path(input_path: Path) -> Path:
    return input_path.with_suffix(".dsl")


def parse_metadata(raw: bytes) -> configparser.ConfigParser:
    cfg = configparser.ConfigParser()
    cfg.optionxform = str
    cfg.read_string(raw.decode("utf-8", errors="replace"))
    return cfg


def active_probes(cfg: configparser.ConfigParser) -> list[tuple[int, str]]:
    dev = cfg["device 1"]
    probes: list[tuple[int, str]] = []
    total = int(dev.get("total probes", "0"))
    for idx in range(1, total + 1):
        name = dev.get(f"probe{idx}")
        if name:
            probes.append((idx - 1, name))
    if not probes:
        raise ValueError("metadata has no named probes")
    return probes


def sr_sample_count(zf: zipfile.ZipFile, logic_names: list[str], unitsize: int) -> int:
    total_bytes = sum(zf.getinfo(name).file_size for name in logic_names)
    if total_bytes % unitsize != 0:
        raise ValueError(f"logic byte count {total_bytes} is not aligned to unitsize {unitsize}")
    return total_bytes // unitsize


def make_dsview_header(sample_rate: str, sample_count: int, channel_names: list[str]) -> bytes:
    lines = [
        "[version]",
        "version = 3",
        "[header]",
        "driver = virtual-session",
        "device mode = 0",
        "capturefile = data",
        f"total samples = {sample_count}",
        f"total probes = {len(channel_names)}",
        "total blocks = 1",
        f"samplerate = {sample_rate}",
        f"trigger time = {int(time.time() * 1000)}",
        "trigger pos = 0",
    ]
    for idx, name in enumerate(channel_names):
        lines.append(f"probe{idx} = {name}")
    return ("\n".join(lines) + "\n").encode("utf-8")


def parse_key_value(items: list[str], name: str) -> dict[str, str]:
    parsed: dict[str, str] = {}
    for item in items:
        if "=" not in item:
            raise ValueError(f"{name} expects KEY=VALUE, got {item!r}")
        key, value = item.split("=", 1)
        key = key.strip()
        value = value.strip()
        if not key:
            raise ValueError(f"{name} has an empty key in {item!r}")
        parsed[key] = value
    return parsed


def parse_option_value(value: str) -> object:
    lowered = value.lower()
    if lowered == "true":
        return True
    if lowered == "false":
        return False
    try:
        if value.startswith(("0x", "0X")):
            return int(value, 16)
        return int(value)
    except ValueError:
        pass
    try:
        return float(value)
    except ValueError:
        return value


def resolve_channel(target: object, channel_names: list[str]) -> int:
    if isinstance(target, int):
        if 0 <= target < len(channel_names):
            return target
        raise ValueError(f"channel index {target} is outside 0..{len(channel_names) - 1}")

    text = str(target).strip()
    if text.isdigit():
        return resolve_channel(int(text), channel_names)

    lowered = text.lower()
    for idx, name in enumerate(channel_names):
        if name.lower() == lowered:
            return idx

    raise ValueError(f"channel {text!r} not found in capture channels: {', '.join(channel_names)}")


def default_channel_for(role: str, preset: dict[str, object], channel_names: list[str]) -> int | None:
    defaults = preset.get("defaults", {})
    if not isinstance(defaults, dict) or role not in defaults:
        return None
    for candidate in defaults[role]:
        try:
            return resolve_channel(candidate, channel_names)
        except ValueError:
            continue
    return None


def make_decoder_config(
    preset_name: str,
    channel_names: list[str],
    channel_map: dict[str, str],
    option_overrides: dict[str, str],
    view_index: int,
) -> dict[str, object]:
    preset = DECODER_PRESETS[preset_name]
    channels = []

    for role in preset["required"]:
        if role in channel_map:
            index = resolve_channel(channel_map[role], channel_names)
        else:
            index = default_channel_for(role, preset, channel_names)
        if index is None:
            raise ValueError(
                f"decoder {preset_name!r} needs channel role {role!r}; pass --map {role}=CHANNEL"
            )
        channels.append({role: index})

    for role in preset["optional"]:
        index = None
        if role in channel_map:
            index = resolve_channel(channel_map[role], channel_names)
        else:
            index = default_channel_for(role, preset, channel_names)
        if index is not None:
            channels.append({role: index})

    options = dict(preset["options"])
    for key, value in option_overrides.items():
        options[key] = parse_option_value(value)

    decoder_id = preset["id"]
    show = dict(preset.get("show", {decoder_id: True}))
    return {
        "id": decoder_id,
        "channel": channels,
        "options": options,
        "version": DECODER_CONFIG_VERSION,
        "label": preset["label"],
        "stacked decoders": [],
        "view_index": view_index,
        "show": show,
    }


def load_json_file(path: Path) -> object:
    with path.open("r", encoding="utf-8") as f:
        return json.load(f)


def make_decoders_json(
    presets: list[str],
    channel_names: list[str],
    channel_map: dict[str, str],
    option_overrides: dict[str, str],
    decoder_json_paths: list[Path],
) -> bytes:
    decoders: list[object] = []
    for view_index, preset_name in enumerate(presets):
        decoders.append(
            make_decoder_config(preset_name, channel_names, channel_map, option_overrides, view_index)
        )

    for path in decoder_json_paths:
        raw = load_json_file(path)
        if isinstance(raw, list):
            decoders.extend(raw)
        elif isinstance(raw, dict):
            decoders.append(raw)
        else:
            raise ValueError(f"decoder JSON must be an object or array: {path}")

    return json.dumps(decoders, indent=2, ensure_ascii=False).encode("utf-8")


def pack_logic_channels_legacy(
    zf: zipfile.ZipFile,
    logic_names: list[str],
    src_unitsize: int,
    probes: list[tuple[int, str]],
    sample_count: int,
) -> list[bytearray]:
    padded_samples = math.ceil(sample_count / 64) * 64
    channel_bytes = padded_samples // 8
    out = [bytearray(channel_bytes) for _ in probes]
    sample_index = 0
    pending_words: list[int] = []

    def flush_group(words: list[int], base_sample: int) -> None:
        byte_index = base_sample // 8
        for bit_in_byte, word in enumerate(words):
            for dst_ch, (src_bit, _) in enumerate(probes):
                if word & (1 << src_bit):
                    out[dst_ch][byte_index] |= 1 << bit_in_byte

    for name in logic_names:
        data = zf.read(name)
        for pos in range(0, len(data), src_unitsize):
            pending_words.append(int.from_bytes(data[pos:pos + src_unitsize], "little"))
            if len(pending_words) == 8:
                flush_group(pending_words, sample_index)
                sample_index += 8
                pending_words.clear()

    if pending_words:
        base = sample_index
        while len(pending_words) < 8:
            pending_words.append(0)
        flush_group(pending_words, base)

    return out


def pack_logic_channels_numpy(
    zf: zipfile.ZipFile,
    logic_names: list[str],
    src_unitsize: int,
    probes: list[tuple[int, str]],
    sample_count: int,
) -> list[bytearray]:
    import numpy as np

    dtype_by_unitsize = {
        1: np.uint8,
        2: np.dtype("<u2"),
        4: np.dtype("<u4"),
        8: np.dtype("<u8"),
    }
    dtype = dtype_by_unitsize.get(src_unitsize)
    if dtype is None:
        raise ValueError(f"numpy fast path does not support unitsize {src_unitsize}")

    padded_samples = math.ceil(sample_count / 64) * 64
    channel_bytes = padded_samples // 8
    out = [bytearray(channel_bytes) for _ in probes]
    masks = [1 << src_bit for src_bit, _ in probes]

    sample_index = 0
    pending = None
    for name in logic_names:
        data = zf.read(name)
        if len(data) % src_unitsize != 0:
            raise ValueError(f"logic chunk {name} is not aligned to unitsize {src_unitsize}")

        words = np.frombuffer(data, dtype=dtype)
        if pending is not None:
            words = np.concatenate((pending, words))
            pending = None

        whole_samples = (len(words) // 8) * 8
        if whole_samples != len(words):
            pending = words[whole_samples:].copy()
            words = words[:whole_samples]
        if len(words) == 0:
            continue

        byte_index = sample_index // 8
        byte_count = len(words) // 8
        for dst_ch, mask in enumerate(masks):
            bits = ((words & mask) != 0).astype(np.uint8, copy=False)
            out[dst_ch][byte_index:byte_index + byte_count] = np.packbits(
                bits,
                bitorder="little",
            ).tobytes()
        sample_index += len(words)

    if pending is not None and len(pending):
        padded = np.zeros(8, dtype=dtype)
        padded[:len(pending)] = pending
        byte_index = sample_index // 8
        for dst_ch, mask in enumerate(masks):
            bits = ((padded & mask) != 0).astype(np.uint8, copy=False)
            out[dst_ch][byte_index] = int(np.packbits(bits, bitorder="little")[0])

    return out


def pack_logic_channels(
    zf: zipfile.ZipFile,
    logic_names: list[str],
    src_unitsize: int,
    probes: list[tuple[int, str]],
    sample_count: int,
) -> list[bytearray]:
    try:
        return pack_logic_channels_numpy(zf, logic_names, src_unitsize, probes, sample_count)
    except ImportError:
        return pack_logic_channels_legacy(zf, logic_names, src_unitsize, probes, sample_count)
    except ValueError as exc:
        if "numpy fast path" not in str(exc):
            raise
        return pack_logic_channels_legacy(zf, logic_names, src_unitsize, probes, sample_count)


def convert(
    input_path: Path,
    output_path: Path,
    decoder_presets: list[str],
    channel_map: dict[str, str],
    option_overrides: dict[str, str],
    decoder_json_paths: list[Path],
    session_json_path: Path | None,
    default_decoders: bool,
) -> tuple[int, list[str], int, int]:
    with zipfile.ZipFile(input_path, "r") as zin:
        names = zin.namelist()
        if "metadata" not in names:
            raise ValueError("input is not a sigrok srzip session: missing metadata")
        cfg = parse_metadata(zin.read("metadata"))
        if "device 1" not in cfg:
            raise ValueError("metadata is missing [device 1]")

        probes = active_probes(cfg)
        channel_names = [name for _, name in probes]
        src_unitsize = int(cfg["device 1"].get("unitsize", "1"))
        sample_rate = cfg["device 1"].get("samplerate", "1 Hz")
        logic_names = sorted(
            (n for n in names if n.startswith("logic-1-")),
            key=lambda s: int(s.rsplit("-", 1)[1]),
        )
        if not logic_names:
            raise ValueError("input has no logic-1-* data chunks")

        raw_sample_count = sr_sample_count(zin, logic_names, src_unitsize)
        padded_sample_count = math.ceil(raw_sample_count / 64) * 64
        channel_data = pack_logic_channels(zin, logic_names, src_unitsize, probes, raw_sample_count)
        header = make_dsview_header(sample_rate, padded_sample_count, channel_names)
        active_decoder_presets = list(decoder_presets)
        if default_decoders and not active_decoder_presets and not decoder_json_paths:
            channel_name_set = set(channel_names)
            if {"CH5", "CH6", "CH7", "CH8"}.issubset(channel_name_set):
                active_decoder_presets.append("qspi")
            elif {"CH8", "CH9"}.issubset(channel_name_set):
                active_decoder_presets.append("swd")
        decoders = make_decoders_json(
            active_decoder_presets,
            channel_names,
            channel_map,
            option_overrides,
            decoder_json_paths,
        )
        session = (
            json.dumps(load_json_file(session_json_path), indent=2, ensure_ascii=False).encode("utf-8")
            if session_json_path
            else b"{}"
        )

    with zipfile.ZipFile(output_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as zout:
        zout.writestr("header", header)
        zout.writestr("decoders", decoders)
        zout.writestr("session", session)
        for idx, data in enumerate(channel_data):
            zout.writestr(f"L-{idx}/0", data)

    return padded_sample_count, channel_names, len(channel_data[0]) if channel_data else 0, len(json.loads(decoders))


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Convert a sigrok .sr session file to a DSView native .dsl file."
    )
    parser.add_argument("input", help="Input .sr capture file")
    parser.add_argument("-o", "--output", help="Output .dsl path. Defaults to the input path with .dsl suffix.")
    parser.add_argument("--force", action="store_true", help="Overwrite output file if it already exists.")
    parser.add_argument(
        "--decoder",
        action="append",
        choices=sorted(DECODER_PRESETS),
        default=[],
        help="Embed a DSView decoder preset. Repeatable. Choices: %(choices)s.",
    )
    parser.add_argument(
        "--map",
        action="append",
        default=[],
        metavar="ROLE=CHANNEL",
        help="Bind decoder role to capture channel index/name, e.g. --map swclk=CH9 --map swdio=CH8.",
    )
    parser.add_argument(
        "--decoder-option",
        action="append",
        default=[],
        metavar="KEY=VALUE",
        help="Override decoder option by option id, e.g. --decoder-option strict_start=yes.",
    )
    parser.add_argument(
        "--decoder-json",
        action="append",
        default=[],
        metavar="FILE",
        help="Append raw HBView/DSView decoder JSON object or array.",
    )
    parser.add_argument(
        "--no-default-decoders",
        action="store_true",
        help="Do not auto-embed default decoder presets for known channel sets.",
    )
    parser.add_argument(
        "--session-json",
        metavar="FILE",
        help="Embed raw HBView/DSView session JSON object instead of {}.",
    )
    args = parser.parse_args()

    input_path = Path(args.input).resolve()
    if not input_path.is_file():
        print(f"Input file not found: {input_path}", file=sys.stderr)
        return 2
    if input_path.suffix.lower() != ".sr":
        print(f"Warning: input suffix is not .sr: {input_path}", file=sys.stderr)

    output_path = Path(args.output).resolve() if args.output else default_output_path(input_path)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    if output_path.exists() and not args.force:
        print(f"Output already exists, pass --force to overwrite: {output_path}", file=sys.stderr)
        return 2

    try:
        sample_count, channel_names, channel_bytes, decoder_count = convert(
            input_path,
            output_path,
            args.decoder,
            parse_key_value(args.map, "--map"),
            parse_key_value(args.decoder_option, "--decoder-option"),
            [Path(p).resolve() for p in args.decoder_json],
            Path(args.session_json).resolve() if args.session_json else None,
            not args.no_default_decoders,
        )
    except Exception as exc:
        print(f"Conversion failed: {exc}", file=sys.stderr)
        return 1

    print(f"DSView DSL: {output_path}")
    print(f"Size: {output_path.stat().st_size} bytes")
    print(f"Sample count: {sample_count}")
    print(f"Channels: {', '.join(channel_names)}")
    print(f"Per-channel packed bytes: {channel_bytes}")
    print(f"Embedded decoders: {decoder_count}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
