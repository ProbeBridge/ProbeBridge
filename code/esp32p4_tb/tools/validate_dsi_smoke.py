#!/usr/bin/env python3
"""Validate the ESP32-P4 DSI TX smoke image against the FPGA RX probe."""

from __future__ import annotations

import argparse
import re
import sys
import time

try:
    import serial
except ImportError as exc:
    raise SystemExit("pyserial is required; run this with the ESP-IDF Python") from exc


VPG_HEADER = bytes.fromhex("3e c0 00 08")
VPG_PAYLOAD = b"".join(
    bytes([value]) * 24
    for value in (0xAA, 0x33, 0xF0, 0x7F, 0x55, 0xCC, 0x0F, 0x80)
)
VPG_PACKET = VPG_HEADER + VPG_PAYLOAD
VPG_CRC = bytes.fromhex("53 4e")


def require(condition: object, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


class SmokeConsole:
    def __init__(self, port: str, baud: int) -> None:
        self.serial = serial.Serial(port, baud, timeout=0.05)
        time.sleep(1.0)

    def close(self) -> None:
        self.serial.close()

    def command(self, text: str, timeout: float = 20.0,
                idle: float = 0.75) -> str:
        self.serial.reset_input_buffer()
        self.serial.write((text + "\r\n").encode("ascii"))
        self.serial.flush()

        output = bytearray()
        deadline = time.monotonic() + timeout
        last_data: float | None = None
        while time.monotonic() < deadline:
            chunk = self.serial.read(4096)
            if chunk:
                output.extend(chunk)
                last_data = time.monotonic()
            elif last_data is not None and time.monotonic() - last_data >= idle:
                break

        require(output, f"no response to {text!r}")
        return output.decode("utf-8", "replace").replace("\r", "")


def parse_trace(output: str) -> list[int]:
    words: list[int] = []
    for line in output.splitlines():
        match = re.search(
            r"trace\s+\d{3}:((?:\s+[0-9a-fA-F]{8})+)", line
        )
        if match:
            words.extend(int(value, 16) for value in match.group(1).split())
    return words


def read_rate_delta(console: SmokeConsole, cycle: int) -> int:
    values = []
    for address in (0x0C, 0x0D, 0x0E):
        output = console.command(f"spi r8 0x{address:02x}", timeout=5.0)
        match = re.search(
            rf"addr=0x{address:02x} value=0x([0-9a-f]{{2}})", output
        )
        require(match, f"cycle {cycle}: missing rate register 0x{address:02x}")
        values.append(int(match.group(1), 16))
    return values[0] | (values[1] << 8) | (values[2] << 16)


def require_clean_host_status(output: str, cycle: int, source: str) -> None:
    interrupts = re.search(
        r"int_st0=0x([0-9a-f]{8}) int_st1=0x([0-9a-f]{8}).*"
        r"hs_tx_timeout=(\d+) dpi_write_error=(\d+) dpi_underflow=(\d+)",
        output,
    )
    require(interrupts, f"cycle {cycle}: missing DSI error status in {source}")
    require(
        all(
            int(value, 16 if index < 2 else 10) == 0
            for index, value in enumerate(interrupts.groups())
        ),
        f"cycle {cycle}: DSI host error status is nonzero in {source}",
    )
    require(
        "dsi_ack frame=0 frame_act=0 cmd=0 te=0 bta=0 vpg=1" in output,
        f"cycle {cycle}: ACK/BTA/VPG state mismatch in {source}",
    )


def validate_cycle(console: SmokeConsole, cycle: int) -> dict[str, object]:
    start = console.command("start", timeout=15.0, idle=0.9)
    require("ok DSI started:" in start and "error DSI start" not in start,
            f"cycle {cycle}: DSI start failed")
    require(
        "dpi_format=rgb565 pattern=vertical_ber "
        "expected_vpg_dt=0x3e expected_vpg_wc=192" in start,
        f"cycle {cycle}: unexpected VPG configuration",
    )

    natural = re.search(
        r"natural LP-to-HS entry proven: status=([0-9a-f]{2}) term=03 "
        r"entries=(\d+) b8=(\d+)/(\d+) byte_count=(\d+)",
        start,
    )
    require(natural, f"cycle {cycle}: natural LP-to-HS entry not proven")
    entries = int(natural.group(2))
    b8_lane0 = int(natural.group(3))
    b8_lane1 = int(natural.group(4))
    require(entries > 0 and b8_lane0 > 0 and b8_lane1 > 0,
            f"cycle {cycle}: invalid SoT counters")

    stable = re.search(
        r"stable BER capture ready: status=([0-9a-f]{2}) term=03 "
        r"byte_delta=(\d+)",
        start,
    )
    require(stable, f"cycle {cycle}: stable capture not ready")
    byte_delta = int(stable.group(2))
    require(byte_delta >= 512, f"cycle {cycle}: byte counter delta too small")
    phy = re.search(
        r"txesc_div=(\d+) .*lock=(\d+) clk_stop=(\d+) "
        r"d0_stop=(\d+) d1_stop=(\d+)",
        start,
    )
    require(phy and phy.group(1) == "2" and phy.group(2) == "1",
            f"cycle {cycle}: D-PHY lock/divider state mismatch")
    require_clean_host_status(start, cycle, "start snapshot")

    status = console.command("status", timeout=6.0)
    require_clean_host_status(status, cycle, "explicit status")

    rate_delta = read_rate_delta(console, cycle)
    require(195_000 <= rate_delta <= 225_000,
            f"cycle {cycle}: byte-clock rate delta {rate_delta} out of range")
    lane_mbps = rate_delta * 50_000_000 / (1 << 20) * 8 / 1_000_000

    trace_output = console.command("trace 512", timeout=24.0, idle=1.0)
    words = parse_trace(trace_output)
    require(len(words) == 512 and "ok trace words=512 bytes=2048" in trace_output,
            f"cycle {cycle}: expected 512 trace words, got {len(words)}")
    require(
        all(
            ((word >> 28) & 0xF) == (index & 0xF)
            and ((word >> 26) & 0x3) == 0x3
            for index, word in enumerate(words)
        ),
        f"cycle {cycle}: trace address tag or HS marker mismatch",
    )

    wire_bytes = b"".join(
        bytes((word & 0xFF, (word >> 8) & 0xFF)) for word in words
    )
    packet_offset = wire_bytes.find(VPG_PACKET)
    require(packet_offset >= 0,
            f"cycle {cycle}: complete RGB888 BER VPG packet not found")
    crc_offset = packet_offset + len(VPG_PACKET)
    require(wire_bytes[crc_offset:crc_offset + 2] == VPG_CRC,
            f"cycle {cycle}: VPG payload CRC mismatch")

    stop = console.command("stop", timeout=10.0, idle=0.9)
    release = re.search(
        r"released and held.*status=([0-9a-f]{2}) term=04", stop
    )
    require(
        release and not (int(release.group(1), 16) & 0x08)
        and "ok DSI stopped" in stop,
        f"cycle {cycle}: termination release/stop failed",
    )

    idle = console.command("fpga status", timeout=5.0)
    require(
        re.search(
            r"id=0xd5 version=0x22 status=0x([0-9a-f]{2}).*term=0x04",
            idle,
        ),
        f"cycle {cycle}: unsafe FPGA idle state",
    )
    return {
        "cycle": cycle,
        "entries": entries,
        "b8": f"{b8_lane0}/{b8_lane1}",
        "byte_delta": byte_delta,
        "rate_delta": rate_delta,
        "lane_mbps": lane_mbps,
        "packet_offset": packet_offset,
        "crc": VPG_CRC.hex(" "),
        "phy_stop": f"{phy.group(3)}/{phy.group(4)}/{phy.group(5)}",
        "term": "04",
    }


def ensure_safe(console: SmokeConsole) -> None:
    stop = console.command("stop", timeout=10.0, idle=0.9)
    status = console.command("fpga status", timeout=5.0)
    match = re.search(
        r"id=0xd5 version=0x22 status=0x([0-9a-f]{2}).*term=0x04",
        status,
    )
    require("ok DSI stopped" in stop and match
            and not (int(match.group(1), 16) & 0x08),
            "final DSI OFF/release-hold state not confirmed")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="COM5")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--cycles", type=int, default=2)
    args = parser.parse_args()
    require(args.cycles > 0, "--cycles must be positive")

    console = SmokeConsole(args.port, args.baud)
    failure: Exception | None = None
    results: list[dict[str, object]] = []
    try:
        ensure_safe(console)
        results = [validate_cycle(console, cycle)
                   for cycle in range(1, args.cycles + 1)]
    except Exception as exc:  # The final release-hold attempt still runs.
        failure = exc
    finally:
        try:
            ensure_safe(console)
        except Exception as exc:
            if failure is None:
                failure = exc
            else:
                print(f"additional final safety error: {exc}", file=sys.stderr)
        console.close()

    if failure is not None:
        print(f"DSI_SMOKE_FAIL: {failure}", file=sys.stderr)
        return 1

    print("DSI_SMOKE_PASS")
    for result in results:
        fields = []
        for key, value in result.items():
            fields.append(
                f"{key}={value:.6f}" if isinstance(value, float)
                else f"{key}={value}"
            )
        print(" ".join(fields))
    print("final_state=DSI_OFF fpga_term=04")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
