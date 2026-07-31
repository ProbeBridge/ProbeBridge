#!/usr/bin/env python3

"""Build the canonical two-CSI-frame E3 cross-cut fixture."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib


CSI_FRAME_BYTES = 15_360
PRLB_HEADER_BYTES = 64
PRLB_BLOCK_BYTES = 65_024
MANIFEST_BYTES = 128
SAMPLE_RATE_HZ = 160_000_000
SAMPLES_PER_BLOCK = 1_024
CHANNEL_BYTES = 128

FLAG_FINAL = 1 << 0
FLAG_STOP = 1 << 1
FLAG_WRAP = 1 << 2
FLAG_SESSION_START = 1 << 8
FLAG_SESSION_END = 1 << 9
FLAG_HAS_MANIFEST = 1 << 10

MANIFEST_FLAG_TRIGGER_SEEN = 1 << 0
MANIFEST_FLAG_STOP_TARGET_REACHED = 1 << 1

PRLB_FMT = "<IHHIIQIIIIIIQII"
FIXTURE_DIR = Path(__file__).with_name("fixtures")
BINARY_NAME = "hbprobe_e3_cross_cut_v1.prlb"
ORACLE_NAME = "hbprobe_e3_cross_cut_v1.json"

FIRST_GENERATED_BLOCK_ID = 0xFFFD
GENERATED_BLOCK_COUNT = 80
TRIGGER_ORDINAL = 3
TRIGGER_BLOCK_ID = 0x0000
TRIGGER_SAMPLE_OFFSET = 37
WINDOW_START_BLOCK_ID = 0xFFFE
WINDOW_START_GROUP = 0
WINDOW_HEADER_CUT_OFFSET = 5


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def crc32_hex(data: bytes) -> str:
    return f"{zlib.crc32(data) & 0xFFFFFFFF:08x}"


def run_count(data: bytes) -> int:
    return 1 + sum(
        data[index] != data[index - 1]
        for index in range(1, len(data))
    )


def rle_encode(data: bytes) -> bytes:
    encoded = bytearray()
    value = data[0]
    length = 1
    for next_value in data[1:]:
        if next_value == value:
            length += 1
        else:
            encoded.extend((length - 1, value))
            value = next_value
            length = 1
    encoded.extend((length - 1, value))
    return bytes(encoded)


def channel_data(ordinal: int) -> tuple[bytes, ...]:
    channel0 = bytes(((ordinal * 13) & 0xFF,)) * CHANNEL_BYTES
    channel1 = bytes(
        0x55 if (index + ordinal) & 1 else 0xAA
        for index in range(CHANNEL_BYTES)
    )
    channel2 = b"".join(
        bytes(((ordinal + segment * 29) & 0xFF,)) * 16
        for segment in range(8)
    )
    channel3 = bytes(
        ((index * 73 + ordinal * 19) ^ (index >> 1)) & 0xFF
        for index in range(CHANNEL_BYTES)
    )
    channel4 = b"".join(
        bytes(((0xF0 + segment * 17 + ordinal) & 0xFF,)) * 32
        for segment in range(4)
    )
    channel5 = bytes(
        (index ^ (index >> 1) ^ (ordinal * 7)) & 0xFF
        for index in range(CHANNEL_BYTES)
    )
    channel6 = b"".join(
        bytes(((0x30 + segment * 11 + ordinal) & 0xFF,)) * 8
        for segment in range(16)
    )
    if ordinal < TRIGGER_ORDINAL:
        channel7 = bytes(CHANNEL_BYTES)
    elif ordinal == TRIGGER_ORDINAL:
        byte_index, bit_index = divmod(TRIGGER_SAMPLE_OFFSET, 8)
        channel7 = (
            bytes(byte_index)
            + bytes(((0xFF << bit_index) & 0xFF,))
            + bytes((0xFF,)) * (CHANNEL_BYTES - byte_index - 1)
        )
    else:
        channel7 = bytes((0xFF,)) * CHANNEL_BYTES

    channels = (
        channel0,
        channel1,
        channel2,
        channel3,
        channel4,
        channel5,
        channel6,
        channel7,
    )
    if any(len(channel) != CHANNEL_BYTES for channel in channels):
        raise AssertionError("channel generator changed the 128-byte block size")
    expected_modes = ("rle", "raw", "rle", "raw", "rle", "raw", "rle", "rle")
    actual_modes = tuple(
        "rle" if run_count(channel) <= 63 else "raw"
        for channel in channels
    )
    if actual_modes != expected_modes:
        raise AssertionError(
            f"mixed RAW/RLE profile changed: {actual_modes} != {expected_modes}"
        )
    return channels


def make_e3_frame(
    ordinal: int,
    block_id: int,
    group: int,
) -> tuple[bytes, dict]:
    channels = channel_data(ordinal)
    payload = bytearray()
    sizes = []
    modes = []
    rle_mask = 0
    for local_channel in range(4):
        channel = channels[group * 4 + local_channel]
        encoded = rle_encode(channel)
        if run_count(channel) <= 63:
            if len(encoded) > 126:
                raise AssertionError("canonical RLE payload exceeds 63 tokens")
            stored = encoded
            rle_mask |= 1 << local_channel
            modes.append("rle")
        else:
            stored = channel
            modes.append("raw")
        sizes.append(len(stored))
        payload.extend(stored)
        payload.extend(bytes((-len(stored)) % 4))

    frame_words = 3 + len(payload) // 4
    payload_bytes = sum(sizes)
    trigger = ordinal == TRIGGER_ORDINAL
    word0 = (
        (0xF7 << 24)
        | (int(trigger) << 23)
        | (group << 20)
        | (0xF << 16)
        | block_id
    )
    word1 = (
        (0xE3 << 24)
        | (rle_mask << 20)
        | ((block_id & 0x3) << 18)
        | (frame_words << 10)
        | payload_bytes
    )
    word2 = sum(size << (8 * index) for index, size in enumerate(sizes))
    frame = struct.pack("<III", word0, word1, word2) + bytes(payload)
    if len(frame) != frame_words * 4:
        raise AssertionError("E3 frame size declaration is inconsistent")
    return frame, {
        "block_id": block_id,
        "group": group,
        "trigger_block": trigger,
        "modes": modes,
        "sizes": sizes,
        "bytes": len(frame),
    }


def make_continuous_e3() -> tuple[bytes, list[dict]]:
    stream = bytearray()
    spans = []
    for ordinal in range(GENERATED_BLOCK_COUNT):
        block_id = (FIRST_GENERATED_BLOCK_ID + ordinal) & 0xFFFF
        for group in range(2):
            frame, metadata = make_e3_frame(ordinal, block_id, group)
            metadata["ordinal"] = ordinal
            metadata["stream_start"] = len(stream)
            stream.extend(frame)
            metadata["stream_end"] = len(stream)
            spans.append(metadata)
    return bytes(stream), spans


def span_at(spans: list[dict], position: int) -> dict:
    for span in spans:
        if span["stream_start"] < position < span["stream_end"]:
            return span
    raise AssertionError(f"cut position {position} is not inside an E3 frame")


def describe_cut(spans: list[dict], position: int) -> dict:
    span = span_at(spans, position)
    offset = position - span["stream_start"]
    return {
        "block_id": span["block_id"],
        "group": span["group"],
        "frame_offset": offset,
        "frame_bytes": span["bytes"],
        "region": "header" if offset < 12 else "payload",
    }


def make_manifest() -> bytes:
    raw = bytearray(MANIFEST_BYTES)
    raw[:4] = b"E3SM"
    struct.pack_into(
        "<HHQ",
        raw,
        4,
        1,
        MANIFEST_BYTES,
        0x43524F5353435554,
    )
    struct.pack_into(
        "<BBHHHHHIHH",
        raw,
        16,
        2,
        8,
        MANIFEST_FLAG_TRIGGER_SEEN
        | MANIFEST_FLAG_STOP_TARGET_REACHED,
        0x0080,
        0x0080,
        0x00FF,
        0,
        SAMPLE_RATE_HZ,
        SAMPLES_PER_BLOCK,
        CSI_FRAME_BYTES,
    )
    struct.pack_into(
        "<7I",
        raw,
        36,
        16,
        1,
        1,
        1,
        0,
        2,
        0,
    )
    struct.pack_into(
        "<QQQI",
        raw,
        64,
        15,
        16,
        17,
        1_000_000_000,
    )
    struct.pack_into("<4I", raw, 92, 0, 0, 0, 0)
    struct.pack_into("<QQ", raw, 108, 17, 42)
    struct.pack_into("<I", raw, 124, zlib.crc32(raw[:124]) & 0xFFFFFFFF)
    return bytes(raw)


def make_prlb_block(
    sequence: int,
    flags: int,
    slot: int,
    generation: int,
    frame: bytes,
    manifest: bytes = b"",
) -> tuple[bytes, dict]:
    if len(frame) != CSI_FRAME_BYTES:
        raise AssertionError("PRLB block must carry one complete CSI frame")
    payload = manifest + frame
    header = bytearray(
        struct.pack(
            PRLB_FMT,
            0x424C5250,
            1,
            PRLB_HEADER_BYTES,
            flags,
            3,
            sequence,
            slot,
            PRLB_BLOCK_BYTES,
            len(payload),
            1,
            SAMPLE_RATE_HZ,
            0xFF,
            generation,
            zlib.crc32(payload) & 0xFFFFFFFF,
            0,
        )
    )
    struct.pack_into(
        "<I",
        header,
        60,
        zlib.crc32(header[:60]) & 0xFFFFFFFF,
    )
    wire = bytes(header) + payload
    return wire, {
        "sequence": sequence,
        "flags": flags,
        "physical_slot": slot,
        "first_generation": generation,
        "frame_count": 1,
        "payload_bytes": len(payload),
        "wire_bytes": len(wire),
        "header_crc32": f"{struct.unpack_from('<I', header, 60)[0]:08x}",
        "payload_crc32": f"{struct.unpack_from('<I', header, 56)[0]:08x}",
        "sha256": sha256(wire),
    }


def build_fixture() -> tuple[bytes, dict]:
    continuous, spans = make_continuous_e3()
    start_span = next(
        span
        for span in spans
        if span["block_id"] == WINDOW_START_BLOCK_ID
        and span["group"] == WINDOW_START_GROUP
    )
    window_start = start_span["stream_start"] + WINDOW_HEADER_CUT_OFFSET
    window_end = window_start + 2 * CSI_FRAME_BYTES
    if window_end > len(continuous):
        raise AssertionError("continuous E3 source is too short")
    transport = continuous[window_start:window_end]
    csi_frames = (
        transport[:CSI_FRAME_BYTES],
        transport[CSI_FRAME_BYTES:],
    )

    start_cut = describe_cut(spans, window_start)
    boundary_cut = describe_cut(spans, window_start + CSI_FRAME_BYTES)
    tail_cut = describe_cut(spans, window_end)
    if start_cut["region"] != "header":
        raise AssertionError("capture start no longer cuts an E3 header")
    if boundary_cut["region"] != "payload":
        raise AssertionError("CSI boundary no longer cuts an E3 payload")
    if tail_cut["region"] != "payload":
        raise AssertionError("capture tail no longer cuts an E3 payload")

    manifest = make_manifest()
    first_flags = FLAG_SESSION_START | FLAG_HAS_MANIFEST
    second_flags = (
        FLAG_WRAP | FLAG_FINAL | FLAG_STOP | FLAG_SESSION_END
    )
    first, first_meta = make_prlb_block(
        42,
        first_flags,
        15,
        15,
        csi_frames[0],
        manifest,
    )
    second, second_meta = make_prlb_block(
        43,
        second_flags,
        0,
        16,
        csi_frames[1],
    )
    second_meta["wire_offset"] = len(first)
    first_meta["wire_offset"] = 0
    wire = first + second

    complete_ordinals = range(2, 66)
    channel_outputs = [
        b"".join(channel_data(ordinal)[channel] for ordinal in complete_ordinals)
        for channel in range(8)
    ]
    trigger_channels = channel_data(TRIGGER_ORDINAL)
    trigger_byte, trigger_bit = divmod(TRIGGER_SAMPLE_OFFSET, 8)
    trigger_sample_word = sum(
        ((trigger_channels[channel][trigger_byte] >> trigger_bit) & 1)
        << channel
        for channel in range(8)
    )

    oracle = {
        "schema": "hbprobe-e3-cross-cut-golden-v1",
        "fixture": {
            "file": BINARY_NAME,
            "bytes": len(wire),
            "sha256": sha256(wire),
        },
        "manifest": {
            "bytes": len(manifest),
            "sha256": sha256(manifest),
            "crc32": crc32_hex(manifest[:124]),
            "session_id": 0x43524F5353435554,
            "trigger_mode": "rise",
            "trigger_mask": 0x80,
            "trigger_value": 0x80,
            "channel_enable": 0xFF,
            "sample_rate_hz": SAMPLE_RATE_HZ,
            "ring_capacity_frames": 16,
            "retained_first_generation": 15,
            "retained_frame_count": 2,
            "irq_completed_generation": 16,
            "stop_generation_exclusive": 17,
            "first_prlb_sequence": 42,
        },
        "prlb_blocks": [first_meta, second_meta],
        "transport": {
            "bytes": len(transport),
            "sha256": sha256(transport),
            "csi_frame_bytes": CSI_FRAME_BYTES,
            "csi_frame_sha256": [sha256(frame) for frame in csi_frames],
            "continuous_stream_window_start": window_start,
            "start_cut": start_cut,
            "csi_boundary_cut": boundary_cut,
            "tail_cut": tail_cut,
        },
        "e3": {
            "decoded_frames": 129,
            "decoded_blocks": 64,
            "first_complete_block_id": 0xFFFF,
            "second_complete_block_id": 0x0000,
            "last_complete_block_id": 0x003E,
            "source_synthetic": False,
            "channel_modes": [
                "rle",
                "raw",
                "rle",
                "raw",
                "rle",
                "raw",
                "rle",
                "rle",
            ],
            "diagnostic_codes": [
                "stream_resync",
                "tail_truncated_frame",
                "leading_partial_group",
            ],
        },
        "trigger": {
            "block_id": TRIGGER_BLOCK_ID,
            "marked_groups": [0, 1],
            "sample_offset": TRIGGER_SAMPLE_OFFSET,
            "session_sample_index": SAMPLES_PER_BLOCK
            + TRIGGER_SAMPLE_OFFSET,
            "sample_word": trigger_sample_word,
        },
        "channels": [
            {
                "channel": channel,
                "bytes": len(data),
                "sha256": sha256(data),
            }
            for channel, data in enumerate(channel_outputs)
        ],
    }
    return wire, oracle


def write_fixture(output_dir: Path = FIXTURE_DIR) -> tuple[Path, Path]:
    wire, oracle = build_fixture()
    output_dir.mkdir(parents=True, exist_ok=True)
    binary_path = output_dir / BINARY_NAME
    oracle_path = output_dir / ORACLE_NAME
    binary_path.write_bytes(wire)
    oracle_path.write_text(
        json.dumps(oracle, indent=2, sort_keys=True) + "\n",
        encoding="ascii",
    )
    return binary_path, oracle_path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=FIXTURE_DIR,
    )
    args = parser.parse_args()
    binary_path, oracle_path = write_fixture(args.output_dir)
    print(binary_path)
    print(oracle_path)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
