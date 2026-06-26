#!/usr/bin/env python3
from __future__ import annotations

import argparse
import csv
import struct
import sys
import time
from pathlib import Path


VID = 0xCAFE
PID = 0x4010
HID_MAGIC = b"PICOBoot"

HID_CMD_CONFIG = 0x20
HID_CMD_START = 0x21
HID_CMD_STOP = 0x22
HID_CMD_STATUS = 0x23
HID_CMD_WAVE_WRITE = 0x26
HID_CMD_WAVE_CLEAR = 0x27
HID_RESP_STATUS = 0xA3
HID_RESP_ACK = 0xAC

MODE_WAVEFORM16 = 2
BUFFER_SAMPLES = 65536
MAX_SAMPLES_PER_REPORT = 24


def parse_frequency(text: str) -> int:
    value = text.strip().lower().replace("_", "")
    scales = [("mhz", 1_000_000), ("khz", 1_000), ("hz", 1)]
    for suffix, scale in scales:
        if value.endswith(suffix):
            return int(round(float(value[:-len(suffix)]) * scale))
    return int(round(float(value)))


def parse_edge(text: str) -> int:
    value = text.strip().lower()
    if value in ("rising", "rise", "r", "0"):
        return 0
    if value in ("falling", "fall", "f", "1"):
        return 1
    raise argparse.ArgumentTypeError("edge must be rising/falling or 0/1")


def load_words_from_file(path: Path) -> list[int]:
    if path.suffix.lower() == ".bin":
        data = path.read_bytes()
        if len(data) % 2:
            raise ValueError("binary waveform file must contain uint16 little-endian samples")
        return [value[0] for value in struct.iter_unpack("<H", data)]

    words: list[int] = []
    with path.open("r", newline="", encoding="utf-8") as f:
        for row in csv.reader(f):
            if not row or row[0].strip().startswith("#"):
                continue
            words.append(int(row[0].strip(), 0) & 0xFFFF)
    return words


def generate_words(pattern: str, count: int) -> list[int]:
    if pattern == "ramp":
        return [i & 0xFFFF for i in range(count)]
    if pattern == "low15_xor":
        return [((i * 3) ^ 0x1555) & 0x7FFF for i in range(count)]
    if pattern == "walking1":
        return [1 << (i % 16) for i in range(count)]
    if pattern == "nybble_bars":
        values = [0x0000, 0x000F, 0x00F0, 0x0F00, 0x7000, 0x7FFF]
        span = max(1, count // len(values))
        return [values[min(len(values) - 1, i // span)] for i in range(count)]
    raise ValueError(f"unknown pattern: {pattern}")


class ParallelTxHid:
    def __init__(self, timeout_ms: int) -> None:
        import hid

        devices = [item for item in hid.enumerate(VID, PID)]
        if not devices:
            raise RuntimeError("parallel_tx HID device not found")
        self.dev = hid.device()
        self.dev.open_path(devices[0]["path"])
        self.timeout_ms = timeout_ms

    def close(self) -> None:
        self.dev.close()

    def _write_payload(self, payload: bytes) -> None:
        full_payload = HID_MAGIC + payload
        if len(full_payload) > 64:
            raise ValueError(f"HID payload too large: {len(full_payload)}")
        report = bytes([0]) + full_payload + bytes(64 - len(full_payload))
        self.dev.write(report)

    def command_ack(self, command: int, payload: bytes = b"") -> int:
        self._write_payload(bytes([command]) + payload)
        deadline = time.monotonic() + self.timeout_ms / 1000.0
        while time.monotonic() < deadline:
            data = bytes(self.dev.read(64, timeout_ms=50))
            if not data:
                continue
            if len(data) >= 3 and data[0] == HID_RESP_ACK and data[1] == command:
                return data[2]
        raise TimeoutError(f"timeout waiting for ACK 0x{command:02x}")

    def stop(self) -> None:
        status = self.command_ack(HID_CMD_STOP)
        if status:
            raise RuntimeError(f"stop failed: {status}")

    def start(self) -> None:
        status = self.command_ack(HID_CMD_START)
        if status:
            raise RuntimeError(f"start failed: {status}")

    def clear(self, value: int) -> None:
        status = self.command_ack(HID_CMD_WAVE_CLEAR, struct.pack("<H", value & 0xFFFF))
        if status:
            raise RuntimeError(f"wave_clear failed: {status}")

    def configure_waveform(self, edge: int, frequency_hz: int, loops: int) -> None:
        burst_words = BUFFER_SAMPLES * loops
        payload = (
            bytes([MODE_WAVEFORM16, edge])
            + struct.pack("<I", frequency_hz)
            + struct.pack("<I", 1)
            + struct.pack("<H", 0)
            + struct.pack("<I", burst_words)
        )
        status = self.command_ack(HID_CMD_CONFIG, payload)
        if status:
            raise RuntimeError(f"config failed: {status}")

    def write_samples(self, offset: int, words: list[int]) -> None:
        pos = 0
        while pos < len(words):
            chunk = words[pos:pos + MAX_SAMPLES_PER_REPORT]
            payload = struct.pack("<IB", offset + pos, len(chunk))
            payload += b"".join(struct.pack("<H", word & 0xFFFF) for word in chunk)
            status = self.command_ack(HID_CMD_WAVE_WRITE, payload)
            if status:
                raise RuntimeError(f"wave_write failed at offset {offset + pos}: {status}")
            pos += len(chunk)

    def status(self) -> bytes:
        self._write_payload(bytes([HID_CMD_STATUS]))
        deadline = time.monotonic() + self.timeout_ms / 1000.0
        while time.monotonic() < deadline:
            data = bytes(self.dev.read(64, timeout_ms=50))
            if data and data[0] == HID_RESP_STATUS:
                return data
        raise TimeoutError("timeout waiting for STATUS")


def main() -> int:
    parser = argparse.ArgumentParser(description="Upload and run a 65536-sample custom parallel TX waveform over HID.")
    parser.add_argument("--file", type=Path, help="CSV/text or little-endian uint16 .bin waveform")
    parser.add_argument("--pattern", choices=["ramp", "low15_xor", "walking1", "nybble_bars"], default="low15_xor")
    parser.add_argument("--frequency", type=parse_frequency, default="10MHz")
    parser.add_argument("--edge", type=parse_edge, default="falling", help="data-change edge")
    parser.add_argument("--loops", type=int, default=1)
    parser.add_argument("--pad", type=lambda x: int(x, 0), default=0)
    parser.add_argument("--timeout-ms", type=int, default=3000)
    parser.add_argument("--no-start", action="store_true")
    parser.add_argument("--start-only", action="store_true", help="only send HID START")
    parser.add_argument("--stop-only", action="store_true", help="only send HID STOP")
    parser.add_argument("--save-bin", type=Path, help="write the uploaded 65536-sample image to a .bin file")
    args = parser.parse_args()

    if args.start_only or args.stop_only:
        dev = ParallelTxHid(args.timeout_ms)
        try:
            if args.stop_only:
                dev.stop()
                print("stop sent")
            if args.start_only:
                dev.start()
                print("start sent")
        finally:
            dev.close()
        return 0

    if args.loops <= 0:
        print("loops must be positive", file=sys.stderr)
        return 2

    words = load_words_from_file(args.file) if args.file else generate_words(args.pattern, BUFFER_SAMPLES)
    if len(words) > BUFFER_SAMPLES:
        print(f"waveform too long: {len(words)} > {BUFFER_SAMPLES}", file=sys.stderr)
        return 2
    words = [(word & 0xFFFF) for word in words]
    if len(words) < BUFFER_SAMPLES:
        words.extend([args.pad & 0xFFFF] * (BUFFER_SAMPLES - len(words)))

    if args.save_bin:
        args.save_bin.write_bytes(b"".join(struct.pack("<H", word) for word in words))

    dev = ParallelTxHid(args.timeout_ms)
    try:
        t0 = time.monotonic()
        dev.stop()
        dev.clear(args.pad)
        dev.write_samples(0, words)
        dev.configure_waveform(args.edge, args.frequency, args.loops)
        if not args.no_start:
            dev.start()
        elapsed = time.monotonic() - t0
        status = dev.status()
    finally:
        dev.close()

    print(
        f"waveform uploaded samples={len(words)} frequency_hz={args.frequency} "
        f"data_change_edge={'rising' if args.edge == 0 else 'falling'} loops={args.loops} "
        f"started={0 if args.no_start else 1} elapsed_s={elapsed:.2f}"
    )
    if len(status) >= 52:
        mode = status[2]
        burst = struct.unpack_from("<I", status, 30)[0]
        sent = struct.unpack_from("<I", status, 34)[0]
        actual = struct.unpack_from("<I", status, 46)[0]
        print(f"status mode={mode} burst={burst} sent={sent} actual_clk_hz={actual}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
