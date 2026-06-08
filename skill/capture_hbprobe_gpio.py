#!/usr/bin/env python3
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
BENCH = ROOT / "code" / "hbprobe" / "tools" / "hbprobe_bulk.py"
DEFAULT_OUT = ROOT / "capture" / "hbprobe_gpio"


def resolve_driver(driver: str) -> str:
    if driver != "auto":
        return driver

    cp = subprocess.run(
        ["sigrok-cli", "--scan"],
        capture_output=True,
        text=True,
        timeout=10,
    )
    text = (cp.stdout or "") + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=[^\s]+)", text)
    if not match:
        raise SystemExit("Kingst LA5016 not found by sigrok-cli --scan")
    selected = match.group(1)
    print(f"driver={selected}")
    return selected


def run_benchmark(direction: str, seconds: float, timeout_ms: int, async_depth: int) -> None:
    if direction == "none":
        return

    cmd = [
        sys.executable,
        str(BENCH),
        direction,
        "-t",
        str(seconds),
        "-s",
        str(1024 * 1024),
        "--timeout-ms",
        str(timeout_ms),
    ]
    if direction in ("in", "bridgein", "lain", "multiin", "triplein", "allin"):
        cmd.extend(["--async-depth", str(async_depth)])
    print("bench=" + " ".join(cmd))
    subprocess.run(cmd, cwd=ROOT, check=True)


def maybe_convert_to_dsl(sr: Path) -> None:
    converter = Path(r"G:\agent_test_project\tools\sr_to_dsview_fast.py")
    if converter.exists():
        subprocess.run([sys.executable, str(converter), str(sr)], cwd=ROOT, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Capture HBProbe USB hot-path GPIO pulses with Kingst LA5016.")
    parser.add_argument("--name", default="hbprobe_usb_in")
    parser.add_argument("--output-dir", default=str(DEFAULT_OUT))
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--channels", default="CH5,CH6,CH7")
    parser.add_argument("--trigger", default="CH5=r")
    parser.add_argument("--samplerate", default="100MHz")
    parser.add_argument("--samples", default="5000000")
    parser.add_argument("--threshold", default="1.4-1.4")
    parser.add_argument("--capture-ratio", type=int, default=10)
    parser.add_argument("--capture-timeout", type=float, default=10.0)
    parser.add_argument("--arm-delay", type=float, default=0.5)
    parser.add_argument("--bench", choices=("none", "in", "bridgein", "lain", "multiin", "triplein", "allin"),
                        default="lain")
    parser.add_argument("--bench-seconds", type=float, default=1.0)
    parser.add_argument("--bench-timeout-ms", type=int, default=5000)
    parser.add_argument("--async-depth", type=int, default=8)
    parser.add_argument("--no-convert", action="store_true")
    args = parser.parse_args()

    out_dir = Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    sr = out_dir / f"{args.name}_{stamp}.sr"
    meta = sr.with_suffix(".json")

    driver = resolve_driver(args.driver)
    capture_cmd = [
        "sigrok-cli",
        "--driver",
        driver,
        "--config",
        f"samplerate={args.samplerate}",
        "--config",
        f"voltage_threshold={args.threshold}",
        "--config",
        f"captureratio={args.capture_ratio}",
        "--channels",
        args.channels,
        "--triggers",
        args.trigger,
        "--samples",
        str(args.samples),
        "--output-file",
        str(sr),
    ]

    proc = subprocess.Popen(capture_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        run_benchmark(args.bench, args.bench_seconds, args.bench_timeout_ms, args.async_depth)
        stdout, stderr = proc.communicate(timeout=args.capture_timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, stderr = proc.communicate()
        if stdout:
            print(stdout, end="")
        if stderr:
            print(stderr, end="")
        raise SystemExit(f"capture timed out after {args.capture_timeout}s waiting for trigger")
    except Exception:
        proc.kill()
        proc.communicate()
        raise

    if stdout:
        print(stdout, end="")
    if stderr:
        print(stderr, end="")
    if proc.returncode != 0:
        raise SystemExit(proc.returncode)
    if not sr.exists():
        raise SystemExit(f"capture did not create SR file: {sr}")

    meta.write_text(
        json.dumps(
            {
                "sr": str(sr),
                "driver": driver,
                "capture_cmd": capture_cmd,
                "channels": args.channels,
                "trigger": args.trigger,
                "samplerate": args.samplerate,
                "samples": args.samples,
                "bench": args.bench,
            },
            indent=2,
        ),
        encoding="utf-8",
    )

    if not args.no_convert:
        maybe_convert_to_dsl(sr)

    print(f"SR={sr}")
    print(f"META={meta}")
    dsl = sr.with_suffix(".dsl")
    if dsl.exists():
        print(f"DSL={dsl}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
