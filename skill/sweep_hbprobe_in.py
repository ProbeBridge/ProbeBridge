#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import time
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
BENCH = ROOT / "code" / "hbprobe" / "tools" / "hbprobe_bulk.py"
RATE_RE = re.compile(r"^(?P<name>.*): (?P<mib>[0-9.]+) MiB in (?P<seconds>[0-9.]+)s, (?P<mbps>[0-9.]+) Mbit/s$")


def parse_int_list(text: str) -> list[int]:
    return [int(item.strip(), 0) for item in text.split(",") if item.strip()]


def parse_str_list(text: str) -> list[str]:
    return [item.strip() for item in text.split(",") if item.strip()]


def run_case(direction: str, seconds: float, chunk_size: int, async_depth: int, timeout_ms: int) -> dict:
    cmd = [
        sys.executable,
        str(BENCH),
        direction,
        "-t",
        str(seconds),
        "-s",
        str(chunk_size),
        "--timeout-ms",
        str(timeout_ms),
        "--async-depth",
        str(async_depth),
    ]
    started = time.time()
    proc = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    elapsed = time.time() - started
    result = {
        "direction": direction,
        "chunk_size": chunk_size,
        "async_depth": async_depth,
        "returncode": proc.returncode,
        "elapsed_wall_s": elapsed,
        "stdout": proc.stdout.strip(),
        "stderr": proc.stderr.strip(),
    }
    for line in proc.stdout.splitlines():
        match = RATE_RE.match(line.strip())
        if match:
            result.update({
                "name": match.group("name"),
                "mib": float(match.group("mib")),
                "seconds": float(match.group("seconds")),
                "mbps": float(match.group("mbps")),
            })
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description="Sweep HBProbe IN benchmark chunk sizes and async depths.")
    parser.add_argument("--directions", default="in,multiin,triplein,allin")
    parser.add_argument("--chunk-sizes", default="65536,131072,262144,524288,1048576")
    parser.add_argument("--depths", default="4,8,16")
    parser.add_argument("-t", "--seconds", type=float, default=2.0)
    parser.add_argument("--timeout-ms", type=int, default=5000)
    parser.add_argument("-o", "--output", default=str(ROOT / "skill" / "hbprobe_in_sweep_results.json"))
    args = parser.parse_args()

    results = []
    for direction in parse_str_list(args.directions):
        for chunk_size in parse_int_list(args.chunk_sizes):
            for depth in parse_int_list(args.depths):
                result = run_case(direction, args.seconds, chunk_size, depth, args.timeout_ms)
                results.append(result)
                mbps = result.get("mbps")
                rate = f"{mbps:.2f} Mbit/s" if mbps is not None else "no rate"
                print(f"{direction:8s} chunk={chunk_size:7d} depth={depth:2d} rc={result['returncode']} {rate}")
                if result["returncode"] != 0:
                    print(result["stderr"])

    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(results, indent=2), encoding="utf-8")

    ok = [item for item in results if "mbps" in item]
    if ok:
        best = max(ok, key=lambda item: item["mbps"])
        print(
            "best: "
            f"{best['direction']} chunk={best['chunk_size']} depth={best['async_depth']} "
            f"{best['mbps']:.2f} Mbit/s"
        )
    print(f"wrote {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
