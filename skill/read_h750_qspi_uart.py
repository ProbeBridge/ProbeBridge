#!/usr/bin/env python3
import argparse
import subprocess
import sys
import time
from pathlib import Path

import serial
from serial.tools import list_ports


VID = 0x0D28
PID = 0x0205


def auto_port():
    matches = [
        port.device
        for port in list_ports.comports()
        if port.vid == VID and port.pid == PID
    ]
    if not matches:
        raise RuntimeError("HBProbe CDC COM port not found; pass --port COMx")
    return matches[0]


def run_reset(args):
    if not args.openocd:
        return
    cmd = [
        args.openocd,
        "-s",
        args.openocd_scripts,
        "-f",
        "interface/cmsis-dap.cfg",
        "-c",
        "cmsis-dap backend usb_bulk; transport select swd; adapter speed 1000",
        "-f",
        "target/stm32h7x.cfg",
        "-c",
        "init; reset run; sleep 100; shutdown",
    ]
    subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def drain_until_quiet(ser, quiet_seconds, max_seconds):
    deadline = time.perf_counter() + max_seconds
    quiet_deadline = time.perf_counter() + quiet_seconds
    drained = 0
    while time.perf_counter() < deadline:
        data = ser.read(8192)
        if data:
            drained += len(data)
            quiet_deadline = time.perf_counter() + quiet_seconds
            continue
        if time.perf_counter() >= quiet_deadline:
            break
    return drained


def main():
    parser = argparse.ArgumentParser(description="Read H750 QSPI scan text through HBProbe CDC UART bridge.")
    parser.add_argument("-p", "--port", help="HBProbe CDC COM port, for example COM26.")
    parser.add_argument("-b", "--baud", type=int, default=5_000_000)
    parser.add_argument("-t", "--seconds", type=float, default=12.0)
    parser.add_argument("--out", default="skill/h750_qspi_scan_uart1.txt")
    parser.add_argument("--openocd", default="")
    parser.add_argument("--openocd-scripts", default="")
    parser.add_argument("--no-reset", action="store_true")
    parser.add_argument("--pre-drain-seconds", type=float, default=2.0)
    args = parser.parse_args()

    port = args.port or auto_port()
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)

    with serial.Serial(port, args.baud, timeout=0.05, write_timeout=1) as ser:
        ser.dtr = True
        ser.rts = True
        ser.reset_input_buffer()
        drained = drain_until_quiet(ser, 0.2, args.pre_drain_seconds)
        if drained:
            print(f"drained {drained} stale bytes before reset")
        if not args.no_reset:
            run_reset(args)
        raw = bytearray()
        printing = False
        deadline = time.perf_counter() + args.seconds
        while time.perf_counter() < deadline:
            data = ser.read(4096)
            if data:
                raw.extend(data)
                text_so_far = raw.decode("utf-8", errors="ignore")
                if not printing and "QSCAN W25Q128" in text_so_far:
                    printing = True
                    start = text_so_far.find("QSCAN W25Q128")
                    sys.stdout.write(text_so_far[start:])
                elif printing:
                    sys.stdout.write(data.decode("ascii", errors="ignore"))
                if printing:
                    sys.stdout.flush()
                if "QSCAN END" in text_so_far:
                    time.sleep(0.2)
                    raw.extend(ser.read(65536))
                    break

    text = raw.decode("utf-8", errors="replace")
    marker = text.find("QSCAN W25Q128")
    if marker >= 0:
        text = text[marker:]
    out.write_text(text, encoding="utf-8")
    raw_out = out.with_suffix(out.suffix + ".bin")
    raw_out.write_bytes(bytes(raw))
    print(f"\nwrote {out} and {raw_out}")


if __name__ == "__main__":
    main()
