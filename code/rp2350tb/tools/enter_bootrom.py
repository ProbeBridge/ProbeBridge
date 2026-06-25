#!/usr/bin/env python3
from __future__ import annotations

import argparse
import sys
import time

from serial.tools import list_ports


VID = 0xCAFE
PID = 0x4010
HID_MAGIC = b"PICOBoot"


def find_cdc_port() -> str:
    for port in list_ports.comports():
        if port.vid == VID and port.pid == PID:
            return port.device
    raise RuntimeError("parallel_tx CDC port not found")


def enter_by_cdc(port: str) -> None:
    import serial

    if port.lower() == "auto":
        port = find_cdc_port()
    with serial.Serial(port, 115200, timeout=0.2) as ser:
        time.sleep(0.05)
        ser.reset_input_buffer()
        ser.write(b"boot\n")
        ser.flush()
        time.sleep(0.2)


def enter_by_hid() -> None:
    import hid

    payload_mixed = HID_MAGIC + bytes([0x01])
    payload_upper = b"PICOBOOT" + bytes([0x01])
    attempts = [
        bytes([0]) + payload_upper + bytes(64 - len(payload_upper)),
        bytes([0]) + payload_mixed + bytes(64 - len(payload_mixed)),
        payload_upper + bytes(64 - len(payload_upper)),
        payload_mixed + bytes(64 - len(payload_mixed)),
    ]
    last_error: Exception | None = None
    for report in attempts:
        try:
            dev = hid.device()
            dev.open(VID, PID)
            dev.write(report)
            dev.close()
            return
        except Exception as exc:
            last_error = exc
    raise RuntimeError(f"HID boot command failed: {last_error}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Ask parallel_tx firmware to enter RP2350 USB bootrom disk mode.")
    parser.add_argument("--transport", choices=["auto", "hid", "cdc"], default="auto")
    parser.add_argument("--port", default="auto")
    parser.add_argument("--settle", type=float, default=2.0)
    args = parser.parse_args()

    errors: list[str] = []
    transports = ["hid", "cdc"] if args.transport == "auto" else [args.transport]
    for transport in transports:
        try:
            if transport == "hid":
                enter_by_hid()
            else:
                enter_by_cdc(args.port)
            time.sleep(args.settle)
            print(f"bootrom request sent via {transport}")
            return 0
        except Exception as exc:
            errors.append(f"{transport}: {exc}")

    print("failed to enter bootrom: " + "; ".join(errors), file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
