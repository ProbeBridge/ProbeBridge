#!/usr/bin/env python3
from __future__ import annotations

import argparse
import re
import sys
import time

from serial.tools import list_ports


VID = 0xCAFE
PID = 0x4010


def parse_frequency(text: str) -> int:
    value = text.strip().lower().replace("_", "")
    match = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)(hz|khz|mhz)?", value)
    if not match:
        raise argparse.ArgumentTypeError(f"invalid frequency: {text!r}")
    number = float(match.group(1))
    suffix = match.group(2) or "hz"
    scale = {"hz": 1, "khz": 1_000, "mhz": 1_000_000}[suffix]
    hz = int(round(number * scale))
    if hz <= 0:
        raise argparse.ArgumentTypeError("frequency must be positive")
    return hz


def parse_edge(text: str) -> int:
    value = text.strip().lower()
    if value in ("rising", "rise", "r", "0"):
        return 0
    if value in ("falling", "fall", "f", "1"):
        return 1
    raise argparse.ArgumentTypeError("edge must be rising/falling or 0/1")


def find_cdc_port() -> str:
    for port in list_ports.comports():
        if port.vid == VID and port.pid == PID:
            return port.device
    raise RuntimeError("parallel_tx CDC port not found; expected VID_CAFE PID_4010")


def send_line(ser, line: str, settle_s: float) -> str:
    ser.reset_input_buffer()
    ser.write((line + "\n").encode("ascii"))
    ser.flush()
    time.sleep(settle_s)
    return ser.read(8192).decode("utf-8", "replace")


def main() -> int:
    parser = argparse.ArgumentParser(description="Start a finite counter16 parallel TX burst.")
    parser.add_argument("frequency", type=parse_frequency, help="TX clock frequency, e.g. 10MHz or 10000000")
    parser.add_argument("edge", type=parse_edge, help="data-change edge: rising/falling or 0/1")
    parser.add_argument("--port", default="auto", help="CDC COM port; default auto-detects VID_CAFE PID_4010")
    parser.add_argument("--counter-start", type=lambda x: int(x, 0), default=0)
    parser.add_argument("--burst-words", type=int, default=65536, help="default covers one full counter16 period")
    parser.add_argument("--settle", type=float, default=0.08)
    args = parser.parse_args()

    if not 0 <= args.counter_start <= 0xFFFF:
        print("--counter-start must be 0..0xffff", file=sys.stderr)
        return 2
    if args.burst_words <= 0:
        print("--burst-words must be positive", file=sys.stderr)
        return 2

    try:
        import serial

        port = find_cdc_port() if args.port.lower() == "auto" else args.port
        with serial.Serial(port, 115200, timeout=0.25) as ser:
            time.sleep(0.05)
            logs = []
            logs.append(send_line(ser, "stop", args.settle))
            logs.append(send_line(
                ser,
                f"cfg 0 {args.edge} {args.frequency} 1 {args.counter_start:x} {args.burst_words}",
                args.settle,
            ))
            logs.append(send_line(ser, "status", args.settle))
            logs.append(send_line(ser, "start", args.settle))
    except Exception as exc:
        print(f"failed to start counter16 output: {exc}", file=sys.stderr)
        return 1

    edge_name = "rising" if args.edge == 0 else "falling"
    print(f"port={port}")
    print(f"mode=counter16 frequency_hz={args.frequency} data_change_edge={edge_name} "
          f"counter_start=0x{args.counter_start:04x} burst_words={args.burst_words}")
    print("".join(logs), end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
