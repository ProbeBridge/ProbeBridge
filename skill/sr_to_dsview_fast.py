#!/usr/bin/env python3
"""Convert sigrok .sr captures to DSView native .dsl files.

DSView does not load .dsl through sigrok's srzip reader. Its source code expects:

- zip member "header" with [version] and [header] sections
- optional "decoders" and "session" JSON members
- one file per logic channel named L-<channel>/<block>
- each logic channel file bit-packs one channel, 8 samples per byte

This tool reads a sigrok srzip .sr capture and emits that DSView layout.
"""

from __future__ import annotations

import argparse
import configparser
import math
import sys
import time
import zipfile
from pathlib import Path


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


def convert(input_path: Path, output_path: Path) -> tuple[int, list[str], int]:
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

    with zipfile.ZipFile(output_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as zout:
        zout.writestr("header", header)
        zout.writestr("decoders", b"[]")
        zout.writestr("session", b"{}")
        for idx, data in enumerate(channel_data):
            zout.writestr(f"L-{idx}/0", data)

    return padded_sample_count, channel_names, len(channel_data[0]) if channel_data else 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Convert a sigrok .sr session file to a DSView native .dsl file."
    )
    parser.add_argument("input", help="Input .sr capture file")
    parser.add_argument("-o", "--output", help="Output .dsl path. Defaults to the input path with .dsl suffix.")
    parser.add_argument("--force", action="store_true", help="Overwrite output file if it already exists.")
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
        sample_count, channel_names, channel_bytes = convert(input_path, output_path)
    except Exception as exc:
        print(f"Conversion failed: {exc}", file=sys.stderr)
        return 1

    print(f"DSView DSL: {output_path}")
    print(f"Size: {output_path.stat().st_size} bytes")
    print(f"Sample count: {sample_count}")
    print(f"Channels: {', '.join(channel_names)}")
    print(f"Per-channel packed bytes: {channel_bytes}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
