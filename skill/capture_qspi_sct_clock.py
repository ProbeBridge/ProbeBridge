#!/usr/bin/env python3
"""Capture and check ESP32-P4 QSPI SCT SCLK continuity.

Default wiring follows the current bench setup:
- CH3: GPIO32 SCLK, rising-edge trigger and analyzed clock
- Voltage threshold defaults to 0.9 V because the 40 MHz SCLK edge may not
  cross a 1.65 V logic-analyzer threshold reliably.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUT = ROOT / "capture" / "qspi_sct"
WAVEFORM_STATS = ROOT / "skill" / "waveform_stats.py"
DSVIEW_CONVERTER = ROOT / "skill" / "sr_to_dsview_fast.py"
IDF_EXPORT = Path(r"G:\esp32-s3\esp-idf\export.bat")
ESPTOOL_EXE = Path(r"C:\Users\dev\.espressif\python_env\idf6.0_py3.13_env\Scripts\esptool.exe")


def resolve_driver(driver: str) -> str:
    if driver != "auto":
        return driver

    cp = subprocess.run(["sigrok-cli", "--scan"], capture_output=True, text=True, timeout=10)
    text = (cp.stdout or "") + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=\S+)", text)
    if not match:
        print(text)
        raise SystemExit("Kingst LA5016 not found by sigrok-cli --scan")
    selected = match.group(1)
    print(f"driver={selected}")
    return selected


def run_optional_reset(args: argparse.Namespace) -> None:
    if args.reset == "none":
        return
    if args.reset == "manual":
        print("capture armed; press/reset the ESP32-P4 now")
        return
    if args.reset == "command":
        if not args.reset_command:
            raise SystemExit("--reset-command is required when --reset command")
        subprocess.run(args.reset_command, cwd=ROOT, shell=True, check=True, timeout=args.reset_timeout)
        return
    if args.reset == "esptool":
        command = [
            str(ESPTOOL_EXE) if ESPTOOL_EXE.exists() else sys.executable,
            "--chip",
            "esp32p4",
            "-p",
            args.port,
            "--before",
            "default-reset",
            "--after",
            "hard-reset",
            "chip-id",
        ]
        if not ESPTOOL_EXE.exists():
            command[1:1] = ["-m", "esptool"]
        subprocess.run(command, cwd=ROOT, check=True, timeout=args.reset_timeout)
        return
    raise SystemExit(f"unsupported reset mode: {args.reset}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Capture QSPI SCT SCLK and check continuity.")
    parser.add_argument("--name", default="qspi_sct_ch3_500m")
    parser.add_argument("--output-dir", default=str(DEFAULT_OUT))
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--channels", default="CH3")
    parser.add_argument("--trigger", default="CH3=r")
    parser.add_argument("--signal", default="CH3")
    parser.add_argument("--expected-mhz", type=float, default=40.0)
    parser.add_argument("--samplerate", default="500MHz")
    parser.add_argument("--samples", default="500000000")
    parser.add_argument("--threshold", default="0.9-0.9")
    parser.add_argument("--capture-ratio", type=int, default=1)
    parser.add_argument("--capture-timeout", type=float, default=180.0)
    parser.add_argument("--arm-delay", type=float, default=1.2)
    parser.add_argument("--reset", choices=("manual", "none", "esptool", "command"), default="manual")
    parser.add_argument("--reset-command", default=None)
    parser.add_argument("--reset-timeout", type=float, default=25.0)
    parser.add_argument("--port", default="COM23")
    parser.add_argument("--no-analyze", action="store_true")
    parser.add_argument("--no-dsview", action="store_true")
    args = parser.parse_args()

    out_dir = Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    sr = out_dir / f"{args.name}_{stamp}.sr"
    meta = sr.with_suffix(".json")
    stats = sr.with_suffix(".stats.txt")

    driver = resolve_driver(args.driver)
    capture_cmd = [
        "sigrok-cli",
        "--driver", driver,
        "--config", f"samplerate={args.samplerate}",
        "--config", f"voltage_threshold={args.threshold}",
        "--config", f"captureratio={args.capture_ratio}",
        "--channels", args.channels,
        "--triggers", args.trigger,
        "--samples", str(args.samples),
        "--output-file", str(sr),
    ]

    print("capture=" + " ".join(capture_cmd))
    proc = subprocess.Popen(capture_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        run_optional_reset(args)
        stdout, stderr = proc.communicate(timeout=args.capture_timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, stderr = proc.communicate()
        if stdout:
            print(stdout, end="")
        if stderr:
            print(stderr, end="", file=sys.stderr)
        raise SystemExit(f"capture timed out after {args.capture_timeout}s waiting for trigger")
    except Exception:
        proc.kill()
        proc.communicate()
        raise

    if stdout:
        print(stdout, end="")
    if stderr:
        print(stderr, end="", file=sys.stderr)
    if proc.returncode != 0:
        raise SystemExit(proc.returncode)
    if not sr.exists():
        raise SystemExit(f"capture did not create SR file: {sr}")

    analysis_cmd = None
    analysis_returncode = None
    dsl = sr.with_suffix(".dsl")
    dsview_cmd = None
    dsview_returncode = None
    if not args.no_analyze:
        analysis_cmd = [
            sys.executable,
            str(WAVEFORM_STATS),
            str(sr),
            str(args.expected_mhz),
            "--signal",
            args.signal,
        ]
        cp = subprocess.run(analysis_cmd, cwd=ROOT, capture_output=True, text=True)
        stats.write_text((cp.stdout or "") + (cp.stderr or ""), encoding="utf-8")
        print(cp.stdout, end="")
        if cp.stderr:
            print(cp.stderr, end="", file=sys.stderr)
        analysis_returncode = cp.returncode

    if not args.no_dsview:
        dsview_cmd = [
            sys.executable,
            str(DSVIEW_CONVERTER),
            str(sr),
            "-o",
            str(dsl),
            "--force",
        ]
        cp = subprocess.run(dsview_cmd, cwd=ROOT, capture_output=True, text=True)
        print(cp.stdout, end="")
        if cp.stderr:
            print(cp.stderr, end="", file=sys.stderr)
        dsview_returncode = cp.returncode
        if cp.returncode != 0:
            raise SystemExit(cp.returncode)

    meta.write_text(
        json.dumps(
            {
                "sr": str(sr),
                "stats": str(stats) if stats.exists() else None,
                "driver": driver,
                "capture_cmd": capture_cmd,
                "analysis_cmd": analysis_cmd,
                "analysis_returncode": analysis_returncode,
                "dsl": str(dsl) if dsl.exists() else None,
                "dsview_cmd": dsview_cmd,
                "dsview_returncode": dsview_returncode,
                "channels": args.channels,
                "trigger": args.trigger,
                "signal": args.signal,
                "samplerate": args.samplerate,
                "samples": args.samples,
                "threshold": args.threshold,
                "arm_delay": args.arm_delay,
                "reset": args.reset,
            },
            indent=2,
        ),
        encoding="utf-8",
    )

    print(f"SR={sr}")
    print(f"META={meta}")
    if stats.exists():
        print(f"STATS={stats}")
    if dsl.exists():
        print(f"DSL={dsl}")
    return analysis_returncode or 0


if __name__ == "__main__":
    raise SystemExit(main())
