#!/usr/bin/env python3
from __future__ import annotations

import argparse
import struct
import sys
import time


VID = 0xCAFE
PID = 0x4010
HID_MAGIC = b"PICOBoot"
HID_CMD_GPIO_DRIVE = 0x25
HID_RESP_ACK = 0xAC


def send_gpio_drive(pin: int, level: int, hold_us: int, timeout_ms: int) -> int:
    import hid

    if not 0 <= pin <= 255:
        raise ValueError("pin must fit in one byte")
    if level not in (0, 1):
        raise ValueError("level must be 0 or 1")
    if not 0 <= hold_us <= 0xFFFFFFFF:
        raise ValueError("hold_us must fit in uint32")

    payload = HID_MAGIC + bytes([HID_CMD_GPIO_DRIVE, pin, level]) + struct.pack("<I", hold_us)
    reports = [
        bytes([0]) + payload + bytes(64 - len(payload)),
        payload + bytes(64 - len(payload)),
    ]
    devices = [item for item in hid.enumerate(VID, PID)]
    if not devices:
        raise RuntimeError("parallel_tx HID device not found")

    errors: list[str] = []
    for info in devices:
        path = info["path"]
        for report in reports:
            dev = hid.device()
            try:
                dev.open_path(path)
                dev.write(report)
                deadline = time.monotonic() + timeout_ms / 1000.0
                while time.monotonic() < deadline:
                    data = bytes(dev.read(64, timeout_ms=50))
                    if not data:
                        continue
                    if len(data) >= 3 and data[0] == HID_RESP_ACK and data[1] == HID_CMD_GPIO_DRIVE:
                        return data[2]
                errors.append("timeout waiting for ACK")
            except Exception as exc:
                errors.append(str(exc))
            finally:
                dev.close()
    raise TimeoutError("; ".join(errors[-4:]))


def main() -> int:
    parser = argparse.ArgumentParser(description="Temporarily drive one RP2350 GPIO through the parallel_tx HID interface.")
    parser.add_argument("pin", type=int, help="GPIO number, 0..NUM_BANK0_GPIOS-1")
    parser.add_argument("level", type=int, choices=[0, 1], help="temporary output level")
    parser.add_argument("--hold-us", type=int, default=1000, help="time to hold the output before firmware restores all GPIO to input")
    parser.add_argument("--timeout-ms", type=int, default=2000)
    args = parser.parse_args()

    try:
        status = send_gpio_drive(args.pin, args.level, args.hold_us, args.timeout_ms)
    except Exception as exc:
        print(f"gpio HID command failed: {exc}", file=sys.stderr)
        return 1

    print(f"gpio_drive pin={args.pin} level={args.level} hold_us={args.hold_us} status={status}")
    return 0 if status == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
