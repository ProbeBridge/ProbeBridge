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
BENCH = ROOT / "skill" / "dedicated_io_benchmark.py"
DEFAULT_OUT = ROOT / "skill" / "captures"


def resolve_driver(driver: str) -> str:
    if driver != "auto":
        return driver
    cp = subprocess.run(["sigrok-cli", "--scan"], capture_output=True, text=True, timeout=10)
    text = (cp.stdout or "") + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=[^\s]+)", text)
    if not match:
        raise SystemExit("Kingst LA5016 not found by sigrok-cli --scan")
    return match.group(1)


def maybe_convert_to_dsl(sr: Path) -> None:
    converter = Path(r"G:\agent_test_project\daplinkv2_hw\skill\sr_to_dsview_fast.py")
    if not converter.exists():
        converter = Path(r"G:\agent_test_project\tools\sr_to_dsview_fast.py")
    if converter.exists():
        subprocess.run([sys.executable, str(converter), str(sr)], cwd=ROOT, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Capture HBProbe dedicated GPIO benchmark waveform.")
    parser.add_argument("--mode", default="toggle-setclr",
                        choices=["toggle-setclr", "toggle-writeall", "read-setclr",
                                 "read-writeall", "write-writeall", "write-setclr-track",
                                 "gpio48-toggle-setclr"])
    parser.add_argument("--iterations", type=int, default=4096)
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--channels", default="CH0,CH3,CH8,CH9")
    parser.add_argument("--trigger", default="CH9=f")
    parser.add_argument("--samplerate", default="500MHz")
    parser.add_argument("--samples", default="5000000")
    parser.add_argument("--threshold", default="0.9-0.9")
    parser.add_argument("--capture-ratio", type=int, default=10)
    parser.add_argument("--arm-delay", type=float, default=1.0)
    parser.add_argument("--capture-timeout", type=float, default=15.0)
    parser.add_argument("--output-dir", default=str(DEFAULT_OUT))
    parser.add_argument("--name", default="")
    parser.add_argument("--no-convert", action="store_true")
    args = parser.parse_args()

    out_dir = Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    name = args.name or f"dedic_{args.mode}_{args.iterations}_500m"
    sr = out_dir / f"{name}_{stamp}.sr"
    meta = sr.with_suffix(".json")
    bench_json = sr.with_suffix(".bench.json")

    driver = resolve_driver(args.driver)
    capture_cmd = [
        "sigrok-cli",
        "--driver", driver,
        "--config", f"samplerate={args.samplerate}",
        "--config", f"voltage_threshold={args.threshold}",
        "--config", f"captureratio={args.capture_ratio}",
        "--channels", args.channels,
        "--samples", str(args.samples),
        "--output-file", str(sr),
    ]
    if args.trigger.lower() not in ("", "none", "off"):
        capture_cmd.extend(["--triggers", args.trigger])
    bench_cmd = [
        sys.executable, str(BENCH),
        "--mode", args.mode,
        "--iterations", str(args.iterations),
        "--json-out", str(bench_json),
    ]

    proc = subprocess.Popen(capture_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        bench_cp = subprocess.run(bench_cmd, cwd=ROOT, capture_output=True, text=True, timeout=10)
        stdout, stderr = proc.communicate(timeout=args.capture_timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, stderr = proc.communicate()
        if stdout:
            print(stdout, end="")
        if stderr:
            print(stderr, end="")
        raise SystemExit(f"capture timed out after {args.capture_timeout}s")
    except Exception:
        proc.kill()
        proc.communicate()
        raise

    if bench_cp.stdout:
        print(bench_cp.stdout, end="")
    if bench_cp.stderr:
        print(bench_cp.stderr, end="")
    if bench_cp.returncode != 0:
        raise SystemExit(bench_cp.returncode)
    if stdout:
        print(stdout, end="")
    if stderr:
        print(stderr, end="")
    if proc.returncode != 0:
        raise SystemExit(proc.returncode)
    if not sr.exists():
        raise SystemExit(f"capture did not create SR file: {sr}")

    meta.write_text(json.dumps({
        "sr": str(sr),
        "driver": driver,
        "capture_cmd": capture_cmd,
        "bench_cmd": bench_cmd,
        "channels": args.channels,
        "trigger": args.trigger,
        "samplerate": args.samplerate,
        "samples": args.samples,
        "threshold": args.threshold,
    }, indent=2), encoding="utf-8")
    if not args.no_convert:
        maybe_convert_to_dsl(sr)
    print(f"SR={sr}")
    if sr.with_suffix(".dsl").exists():
        print(f"DSL={sr.with_suffix('.dsl')}")
    print(f"META={meta}")
    print(f"BENCH={bench_json}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
