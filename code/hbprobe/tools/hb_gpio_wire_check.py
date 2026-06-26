#!/usr/bin/env python3
"""Check ESP32-P4 TX-to-HBProbe RX wiring with static GPIO levels."""

from __future__ import annotations

import argparse
import json
import sys
import time
from dataclasses import dataclass
from pathlib import Path

import serial
from serial.tools import list_ports

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import hbprobe_bulk as hb  # noqa: E402


DEFAULT_TB_JTAG_SERIAL = "30:ED:A0:E3:10:EF"
TX_DATA_GPIOS = [26, 27, 28, 29, 30, 31, 32, 33, 20, 21, 22, 6, 13, 14, 15, 12]
MACOS_RX_DATA_GPIOS = [39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 52, 53, 54, 11]
WINDOWS_RX_DATA_GPIOS = [2, 3, 4, 5, 6, 20, 21, 22, 23, 26, 27, 32, 33, 36, 48, 46]
TX_CLK_GPIO = 17
MACOS_RX_CLK_GPIO = 16
WINDOWS_RX_CLK_GPIO = 47


@dataclass(frozen=True)
class WireLine:
    name: str
    tx_gpio: int
    rx_gpio: int


def resolve_pinmap(name: str) -> str:
    if name == "auto":
        return "windows" if sys.platform.startswith("win") else "macos"
    return name


def rx_data_gpios_for_pinmap(pinmap: str) -> list[int]:
    return WINDOWS_RX_DATA_GPIOS if pinmap == "windows" else MACOS_RX_DATA_GPIOS


def rx_clk_gpio_for_pinmap(pinmap: str) -> int:
    return WINDOWS_RX_CLK_GPIO if pinmap == "windows" else MACOS_RX_CLK_GPIO


def default_lines(include_clock: bool, pinmap: str) -> list[WireLine]:
    rx_data_gpios = rx_data_gpios_for_pinmap(pinmap)
    lines = [
        WireLine(f"D{idx}", tx_gpio, rx_gpio)
        for idx, (tx_gpio, rx_gpio) in enumerate(zip(TX_DATA_GPIOS, rx_data_gpios))
    ]
    if include_clock:
        lines.append(WireLine("CLK", TX_CLK_GPIO, rx_clk_gpio_for_pinmap(pinmap)))
    return lines


def resolve_tb_port(requested: str | None, serial_number: str) -> str:
    if requested:
        return requested
    matches = [
        port.device
        for port in list_ports.comports()
        if (port.serial_number or "").upper() == serial_number.upper()
    ]
    if len(matches) == 1:
        return matches[0]
    if not matches:
        raise RuntimeError(
            f"TX testbench serial {serial_number} not found; pass --tb-port"
        )
    raise RuntimeError(f"multiple TX ports for serial {serial_number}: {matches}")


class TbSerial:
    def __init__(self, port: str, baud: int, timeout: float) -> None:
        self._ser = serial.Serial()
        self._ser.port = port
        self._ser.baudrate = baud
        self._ser.timeout = 0.02
        self._ser.write_timeout = 1.0
        self._ser.dtr = False
        self._ser.rts = False
        self._timeout = timeout

    def __enter__(self) -> "TbSerial":
        self._ser.open()
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self._ser.is_open:
            self._ser.close()

    def command(self, command: str) -> str:
        self._ser.reset_input_buffer()
        self._ser.write((command.strip() + "\n").encode("ascii"))
        self._ser.flush()
        deadline = time.monotonic() + self._timeout
        out = bytearray()
        while time.monotonic() < deadline:
            chunk = self._ser.read(4096)
            if chunk:
                out.extend(chunk)
                if b"tb> " in out:
                    break
            else:
                time.sleep(0.005)
        text = out.decode("utf-8", errors="replace")
        if "error " in text:
            raise RuntimeError(f"TX command failed: {command!r}: {text.strip()}")
        return text


def read_rx_levels(dev, rx_gpios: list[int], repeats: int,
                   repeat_delay_s: float) -> dict[int, int]:
    levels: dict[int, int] = {}
    for gpio in rx_gpios:
        high_count = 0
        for repeat in range(repeats):
            high_count += int(hb.ctrl_gpio_pin_read(dev, gpio)["level"])
            if repeat + 1 < repeats and repeat_delay_s > 0:
                time.sleep(repeat_delay_s)
        levels[gpio] = high_count
    return levels


def check_line(tb: TbSerial, dev, line: WireLine, lines: list[WireLine],
               drive: int, settle_s: float, repeats: int,
               repeat_delay_s: float) -> dict[str, object]:
    rx_gpios = [item.rx_gpio for item in lines]
    tb.command(f"gpio {line.tx_gpio} low {drive}")
    time.sleep(settle_s)
    low_counts = read_rx_levels(dev, rx_gpios, repeats, repeat_delay_s)

    tb.command(f"gpio {line.tx_gpio} high {drive}")
    time.sleep(settle_s)
    high_counts = read_rx_levels(dev, rx_gpios, repeats, repeat_delay_s)

    matches = [
        item
        for item in lines
        if low_counts[item.rx_gpio] == 0 and high_counts[item.rx_gpio] == repeats
    ]
    tb.command(f"gpio {line.tx_gpio} input {drive}")

    pass_expected = len(matches) == 1 and matches[0].rx_gpio == line.rx_gpio
    return {
        "name": line.name,
        "tx_gpio": line.tx_gpio,
        "expected_rx_gpio": line.rx_gpio,
        "matches": [
            {"name": item.name, "rx_gpio": item.rx_gpio}
            for item in matches
        ],
        "low_counts": {str(gpio): count for gpio, count in low_counts.items()},
        "high_counts": {str(gpio): count for gpio, count in high_counts.items()},
        "pass": pass_expected,
    }


def print_result(result: dict[str, object]) -> None:
    matches = result["matches"]
    if matches:
        match_text = ",".join(
            f"{item['name']}/GPIO{item['rx_gpio']}" for item in matches
        )
    else:
        match_text = "-"
    status = "PASS" if result["pass"] else "FAIL"
    print(
        f"{status} TX {result['name']}/GPIO{result['tx_gpio']} -> "
        f"expected RX GPIO{result['expected_rx_gpio']} matches={match_text}"
    )


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--tb-port")
    parser.add_argument("--tb-serial", default=DEFAULT_TB_JTAG_SERIAL)
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--command-timeout", type=float, default=0.5)
    parser.add_argument("--open-settle-seconds", type=float, default=0.8)
    parser.add_argument("--settle-seconds", type=float, default=0.01)
    parser.add_argument("--repeat-delay-seconds", type=float, default=0.002)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--drive", type=int, choices=(0, 1, 2, 3), default=1)
    parser.add_argument("--pinmap", choices=("auto", "windows", "macos"), default="auto")
    parser.add_argument("--no-clock", action="store_true")
    parser.add_argument("--json-output", default="")
    args = parser.parse_args()

    if args.repeats <= 0:
        raise RuntimeError("--repeats must be positive")

    pinmap = resolve_pinmap(args.pinmap)
    lines = default_lines(include_clock=not args.no_clock, pinmap=pinmap)
    tb_port = resolve_tb_port(args.tb_port, args.tb_serial)
    dev = hb.find_device(hb.INTERFACE_LA, claim=False, configure=False)

    print(f"tx_port={tb_port} pinmap={pinmap} lines={len(lines)} drive={args.drive}")
    results: list[dict[str, object]] = []
    with TbSerial(tb_port, args.baud, args.command_timeout) as tb:
        time.sleep(args.open_settle_seconds)
        tb.command(f"gpio-all input {args.drive}")
        try:
            for line in lines:
                result = check_line(
                    tb, dev, line, lines, args.drive, args.settle_seconds,
                    args.repeats, args.repeat_delay_seconds
                )
                results.append(result)
                print_result(result)
        finally:
            tb.command(f"gpio-all input {args.drive}")

    failed = [result for result in results if not result["pass"]]
    output = {
        "tx_port": tb_port,
        "pinmap": pinmap,
        "drive": args.drive,
        "repeats": args.repeats,
        "results": results,
        "pass": not failed,
    }
    if args.json_output:
        Path(args.json_output).write_text(
            json.dumps(output, indent=2, sort_keys=True) + "\n"
        )
    if failed:
        raise SystemExit(3)
    print("wire-check PASS")


if __name__ == "__main__":
    main()
