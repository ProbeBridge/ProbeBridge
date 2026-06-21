#!/usr/bin/env python3
"""Validate the ESP32-P4 TX testbench spi4 pattern from an HB PRLE capture."""

from __future__ import annotations

import argparse
import statistics
import struct
from dataclasses import dataclass, field
from pathlib import Path


PRLE_BLOCK_MAGIC = 0x424C5250
PRLE_FRAME_MAGIC = 0x3150525A
PRLE_BLOCK_HEADER_BYTES = 64
PRLE_FRAME_HEADER_BYTES = 48
PRLE_CHANNEL_HEADER_BYTES = 12
PRLE_FLAG_GROUP_RAW_16CH_4S = 0x00000004
PRLE_ENCODING_RAW = 0
PRLE_ENCODING_WORD_RLE = 2
PRLE_WORD_RLE_UNIT_BYTES = 8

SPI4_SCLK_HZ = (300_000, 7_000_000, 13_000_000, 19_000_000)
SPI4_CH = (
    (0, 1, 2, 3),
    (4, 5, 6, 7),
    (8, 9, 10, 11),
    (12, 13, 14, 15),
)

SPI4_MOSI_SEQ = (
    (0x9A, 0xA5, 0x3C, 0xC3, 0x5A, 0x81, 0x7E, 0x24),
    (0x6D, 0x96, 0xF0, 0x0F, 0x33, 0xCC, 0x55, 0xAA),
    (0x12, 0x48, 0x84, 0x21, 0xDE, 0xAD, 0xBE, 0xEF),
    (0xFE, 0x01, 0x87, 0x78, 0x69, 0x96, 0xB4, 0x4B),
)


def rd16(data: bytes, off: int) -> int:
    return struct.unpack_from("<H", data, off)[0]


def rd32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


def rd64(data: bytes, off: int) -> int:
    return struct.unpack_from("<Q", data, off)[0]


def decode_varint_u32(data: bytes, pos: int, end: int) -> tuple[int, int]:
    result = 0
    shift = 0
    while shift <= 28:
        if pos >= end:
            raise ValueError("truncated varint")
        b = data[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        if (b & 0x80) == 0:
            return result, pos
        shift += 7
    raise ValueError("overlong varint")


def miso_seq(bus: int) -> tuple[int, ...]:
    mask = (0xA5 + bus * 0x11) & 0xFF
    return tuple(x ^ mask for x in SPI4_MOSI_SEQ[bus])


@dataclass
class SpiBusStats:
    bus: int
    target_hz: int
    decoded_mosi: list[int] = field(default_factory=list)
    decoded_miso: list[int] = field(default_factory=list)
    periods: list[int] = field(default_factory=list)
    cs_low_samples: int = 0
    cs_high_samples: int = 0
    edge_count: int = 0
    first_edge_sample: int | None = None
    last_edge_sample: int | None = None


class SpiDecoder:
    def __init__(self, bus: int):
        self.bus = bus
        self.sclk_ch, self.mosi_ch, self.miso_ch, self.cs_ch = SPI4_CH[bus]
        self.prev_sclk = 0
        self.prev_cs = 1
        self.last_edge_sample: int | None = None
        self.mosi_bits: list[int] = []
        self.miso_bits: list[int] = []
        self.stats = SpiBusStats(bus=bus, target_hz=SPI4_SCLK_HZ[bus])

    def feed(self, value: int, sample_index: int) -> None:
        sclk = (value >> self.sclk_ch) & 1
        mosi = (value >> self.mosi_ch) & 1
        miso = (value >> self.miso_ch) & 1
        cs = (value >> self.cs_ch) & 1

        if cs:
            self.stats.cs_high_samples += 1
            self.mosi_bits.clear()
            self.miso_bits.clear()
        else:
            self.stats.cs_low_samples += 1
            if self.prev_cs:
                self.mosi_bits.clear()
                self.miso_bits.clear()
            if self.prev_sclk == 0 and sclk == 1:
                if self.last_edge_sample is not None:
                    self.stats.periods.append(sample_index - self.last_edge_sample)
                self.last_edge_sample = sample_index
                if self.stats.first_edge_sample is None:
                    self.stats.first_edge_sample = sample_index
                self.stats.last_edge_sample = sample_index
                self.stats.edge_count += 1
                self.mosi_bits.append(mosi)
                self.miso_bits.append(miso)
                if len(self.mosi_bits) == 8:
                    self.stats.decoded_mosi.append(bits_to_byte(self.mosi_bits))
                    self.stats.decoded_miso.append(bits_to_byte(self.miso_bits))
                    self.mosi_bits.clear()
                    self.miso_bits.clear()

        self.prev_sclk = sclk
        self.prev_cs = cs


def bits_to_byte(bits: list[int]) -> int:
    value = 0
    for bit in bits:
        value = (value << 1) | (bit & 1)
    return value


def cyclic_match_score(decoded: list[int], expected: tuple[int, ...]) -> tuple[int, int, int]:
    if not decoded:
        return 0, 0, 0
    best_offset = 0
    best_hits = -1
    for off in range(len(expected)):
        hits = 0
        for i, value in enumerate(decoded):
            if value == expected[(off + i) % len(expected)]:
                hits += 1
        if hits > best_hits:
            best_hits = hits
            best_offset = off
    return best_hits, len(decoded), best_offset


def valid_set_score(decoded: list[int], expected: tuple[int, ...]) -> tuple[int, int]:
    if not decoded:
        return 0, 0
    expected_set = set(expected)
    hits = sum(1 for value in decoded if value in expected_set)
    return hits, len(decoded)


def apply_pair_byte(samples: list[int], sample_base: int, sample_count: int,
                    pair: int, pair_byte: int) -> None:
    even = pair * 2
    odd = even + 1
    for phase in range(4):
        sample = sample_base + phase
        if sample >= sample_count:
            break
        if pair_byte & (1 << phase):
            samples[sample] |= 1 << even
        if pair_byte & (1 << (4 + phase)):
            samples[sample] |= 1 << odd


def apply_pair_word(samples: list[int], sample_base: int, sample_count: int,
                    pair: int, value: int) -> None:
    for group in range(8):
        apply_pair_byte(samples, sample_base + group * 4, sample_count, pair,
                        (value >> (group * 8)) & 0xFF)


def decode_frame_samples(frame: bytes) -> tuple[int, list[int], int]:
    if len(frame) < PRLE_FRAME_HEADER_BYTES or rd32(frame, 0) != PRLE_FRAME_MAGIC:
        raise ValueError("bad frame magic")
    header_len = rd16(frame, 6)
    sample_rate = rd32(frame, 12)
    pair_mask = rd32(frame, 16)
    sample_count = rd32(frame, 20)
    payload_len = rd32(frame, 24)
    flags = rd32(frame, 28)
    raw_len = rd32(frame, 32)
    if header_len != PRLE_FRAME_HEADER_BYTES:
        raise ValueError("unexpected frame header size")
    if header_len + payload_len != len(frame):
        raise ValueError("bad frame length")
    samples = [0] * sample_count
    payload = frame[header_len:]

    if flags & PRLE_FLAG_GROUP_RAW_16CH_4S:
        if payload_len != raw_len or payload_len % 8:
            raise ValueError("bad group-raw payload")
        for group in range(payload_len // 8):
            base = group * 4
            for pair in range(8):
                apply_pair_byte(samples, base, sample_count, pair,
                                payload[group * 8 + pair])
        return sample_rate, samples, pair_mask

    pos = 0
    while pos < payload_len:
        if pos + PRLE_CHANNEL_HEADER_BYTES > payload_len:
            raise ValueError("truncated pair header")
        pair = payload[pos]
        encoding = payload[pos + 1]
        aux = payload[pos + 3]
        encoded_len = rd32(payload, pos + 4)
        run_count = rd32(payload, pos + 8)
        pos += PRLE_CHANNEL_HEADER_BYTES
        if pair >= 8 or pos + encoded_len > payload_len:
            raise ValueError("bad pair payload")
        encoded = payload[pos:pos + encoded_len]
        if encoding == PRLE_ENCODING_RAW:
            if aux != 0 or encoded_len != (sample_count + 3) // 4:
                raise ValueError("bad raw pair length")
            for group, pair_byte in enumerate(encoded):
                apply_pair_byte(samples, group * 4, sample_count, pair, pair_byte)
        elif encoding == PRLE_ENCODING_WORD_RLE:
            if aux != PRLE_WORD_RLE_UNIT_BYTES:
                raise ValueError("bad word-rle unit")
            epos = 0
            word_index = 0
            runs_seen = 0
            while epos < encoded_len:
                if epos + 8 > encoded_len:
                    raise ValueError("truncated word-rle value")
                value = rd64(encoded, epos)
                epos += 8
                run, epos = decode_varint_u32(encoded, epos, encoded_len)
                if run == 0:
                    raise ValueError("zero rle run")
                for _ in range(run):
                    apply_pair_word(samples, word_index * 32, sample_count, pair, value)
                    word_index += 1
                runs_seen += 1
            if runs_seen != run_count:
                raise ValueError("rle run count mismatch")
        else:
            raise ValueError(f"unknown pair encoding {encoding}")
        pos += encoded_len
    return sample_rate, samples, pair_mask


def frame_sequence(frame: bytes) -> int:
    if len(frame) < PRLE_FRAME_HEADER_BYTES or rd32(frame, 0) != PRLE_FRAME_MAGIC:
        raise ValueError("bad frame magic")
    return rd32(frame, 8)


def iter_prle_frames(path: Path):
    data = path.read_bytes()
    off = 0
    block_count = 0
    while off + PRLE_BLOCK_HEADER_BYTES <= len(data):
        if rd32(data, off) != PRLE_BLOCK_MAGIC:
            raise ValueError(f"bad block magic at 0x{off:x}")
        header_len = rd16(data, off + 6)
        block_bytes = rd32(data, off + 28)
        payload_bytes = rd32(data, off + 32)
        if header_len < PRLE_BLOCK_HEADER_BYTES or block_bytes < header_len:
            raise ValueError(f"bad block header at 0x{off:x}")
        logical_len = header_len + payload_bytes
        if payload_bytes > block_bytes - header_len:
            raise ValueError(f"bad block payload length at 0x{off:x}")
        if off + logical_len > len(data):
            raise ValueError(f"truncated block at 0x{off:x}")
        pos = off + header_len
        end = pos + payload_bytes
        while pos + PRLE_FRAME_HEADER_BYTES <= end:
            if rd32(data, pos) != PRLE_FRAME_MAGIC:
                raise ValueError(f"bad frame magic at 0x{pos:x}")
            frame_header = rd16(data, pos + 6)
            frame_payload = rd32(data, pos + 24)
            frame_len = frame_header + frame_payload
            if frame_header != PRLE_FRAME_HEADER_BYTES or pos + frame_len > end:
                raise ValueError(f"bad frame length at 0x{pos:x}")
            yield data[pos:pos + frame_len]
            pos += frame_len
        off += logical_len
        block_count += 1
    if off != len(data):
        raise ValueError(f"trailing {len(data) - off} bytes after PRLE blocks")


def validate_spi4(path: Path, max_samples: int, min_match_pct: float) -> tuple[bool, dict]:
    decoders = [SpiDecoder(i) for i in range(4)]
    sample_rate = None
    total_samples = 0
    pair_mask_seen = 0
    frame_count = 0

    for frame in iter_prle_frames(path):
        frame_rate, samples, pair_mask = decode_frame_samples(frame)
        frame_count += 1
        pair_mask_seen |= pair_mask
        if sample_rate is None:
            sample_rate = frame_rate
        elif frame_rate != sample_rate:
            raise ValueError(f"sample-rate changed {sample_rate} -> {frame_rate}")
        for value in samples:
            if total_samples >= max_samples:
                break
            for decoder in decoders:
                decoder.feed(value, total_samples)
            total_samples += 1
        if total_samples >= max_samples:
            break

    if sample_rate is None:
        raise ValueError("no PRLE frames decoded")

    bus_results = []
    ok = True
    for decoder in decoders:
        stats = decoder.stats
        mosi_hits, mosi_total, mosi_off = cyclic_match_score(
            stats.decoded_mosi, SPI4_MOSI_SEQ[stats.bus])
        miso_hits, miso_total, miso_off = cyclic_match_score(
            stats.decoded_miso, miso_seq(stats.bus))
        mosi_valid_hits, _ = valid_set_score(stats.decoded_mosi,
                                             SPI4_MOSI_SEQ[stats.bus])
        miso_valid_hits, _ = valid_set_score(stats.decoded_miso,
                                             miso_seq(stats.bus))
        mosi_pct = 100.0 * mosi_hits / mosi_total if mosi_total else 0.0
        miso_pct = 100.0 * miso_hits / miso_total if miso_total else 0.0
        mosi_valid_pct = 100.0 * mosi_valid_hits / mosi_total if mosi_total else 0.0
        miso_valid_pct = 100.0 * miso_valid_hits / miso_total if miso_total else 0.0
        median_period = statistics.median(stats.periods) if stats.periods else 0
        median_hz = sample_rate / median_period if median_period else 0.0
        bus_ok = (mosi_total >= 8 and miso_total >= 8 and
                  mosi_valid_pct >= min_match_pct and
                  miso_valid_pct >= min_match_pct)
        ok = ok and bus_ok
        bus_results.append({
            "bus": stats.bus,
            "channels": SPI4_CH[stats.bus],
            "target_hz": stats.target_hz,
            "median_edge_period_samples": median_period,
            "median_sclk_hz": median_hz,
            "decoded_bytes": min(mosi_total, miso_total),
            "mosi_match_pct": mosi_pct,
            "miso_match_pct": miso_pct,
            "mosi_valid_pct": mosi_valid_pct,
            "miso_valid_pct": miso_valid_pct,
            "mosi_offset": mosi_off,
            "miso_offset": miso_off,
            "edge_count": stats.edge_count,
            "cs_low_samples": stats.cs_low_samples,
            "cs_high_samples": stats.cs_high_samples,
            "ok": bus_ok,
        })

    return ok, {
        "path": str(path),
        "sample_rate": sample_rate,
        "frames": frame_count,
        "samples_checked": total_samples,
        "pair_mask_seen": pair_mask_seen,
        "buses": bus_results,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", nargs="?",
                        default="/Users/franklong/.local/share/HBPN Studio/capture/hbpn_last.prle")
    parser.add_argument("--max-samples", type=int, default=2_000_000)
    parser.add_argument("--min-match-pct", type=float, default=95.0)
    args = parser.parse_args()

    ok, result = validate_spi4(Path(args.path), args.max_samples,
                               args.min_match_pct)
    print(f"file={result['path']}")
    print(f"sample_rate={result['sample_rate']} frames={result['frames']} "
          f"samples_checked={result['samples_checked']} "
          f"pair_mask=0x{result['pair_mask_seen']:02x}")
    for bus in result["buses"]:
        print(
            f"bus{bus['bus']} ch={bus['channels']} target={bus['target_hz']}Hz "
            f"median={bus['median_sclk_hz']:.0f}Hz "
            f"bytes={bus['decoded_bytes']} "
            f"mosi_valid={bus['mosi_valid_pct']:.2f}% "
            f"miso_valid={bus['miso_valid_pct']:.2f}% "
            f"mosi_contig={bus['mosi_match_pct']:.2f}% "
            f"miso_contig={bus['miso_match_pct']:.2f}% "
            f"edges={bus['edge_count']} "
            f"cs_low={bus['cs_low_samples']} cs_high={bus['cs_high_samples']} "
            f"ok={int(bus['ok'])}")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
