#!/usr/bin/env python3
import argparse
import json
import re
import subprocess
import sys
import time
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
PROJECT_DIR = ROOT / "code" / "hbprobe"
BENCH = PROJECT_DIR / "tools" / "hbprobe_bulk.py"
RATE_RE = re.compile(r"^(?P<name>.*): (?P<mib>[0-9.]+) MiB in (?P<seconds>[0-9.]+)s, (?P<mb_per_s>[0-9.]+) MB/s$")


def run_case(direction, seconds, chunk_size, timeout_ms, async_depth=0):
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
    ]
    if async_depth:
        cmd.extend(["--async-depth", str(async_depth)])
    started = time.time()
    proc = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    elapsed = time.time() - started
    result = {
        "direction": direction,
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
                "mb_per_s": float(match.group("mb_per_s")),
            })
    return result


def main():
    parser = argparse.ArgumentParser(description="Run HBProbe USB HS bulk stress tests.")
    parser.add_argument("-t", "--seconds", type=float, default=10.0)
    parser.add_argument("-r", "--repeat", type=int, default=3)
    parser.add_argument("-s", "--chunk-size", type=int, default=256 * 1024)
    parser.add_argument("--timeout-ms", type=int, default=3000)
    parser.add_argument("--skip-echo", action="store_true")
    parser.add_argument("--product-targets", action="store_true",
                        help="run the independent-function target suite")
    parser.add_argument("--bridge-out", action="store_true",
                        help="also test the bridge OUT endpoint interface")
    parser.add_argument("--multi-in", action="store_true",
                        help="also test the LA/User dual-IN endpoint interface")
    parser.add_argument("--triple-in", action="store_true",
                        help="compatibility alias for the LA dual-IN endpoint interface")
    parser.add_argument("--bridge-in", action="store_true",
                        help="also test the bridge IN endpoint interface")
    parser.add_argument("--la-in", action="store_true",
                        help="also test the LA dual-IN endpoint interface")
    parser.add_argument("--all-in", action="store_true",
                        help="also test all four existing IN endpoints")
    parser.add_argument("--async-depth", type=int, default=4,
                        help="queued async transfers per endpoint for multi-in")
    parser.add_argument("-o", "--output", default=str(ROOT / "skill" / "hbprobe_stress_results.json"))
    args = parser.parse_args()

    if args.product_targets:
        directions = ["stats", "dapout", "in", "bridgeout", "bridgein", "lain"]
        args.skip_echo = True
    else:
        directions = ["stats", "dapout", "in"]
    if args.bridge_out:
        directions.append("bridgeout")
    if args.bridge_in:
        directions.append("bridgein")
    if args.la_in:
        directions.append("lain")
    if args.multi_in:
        directions.append("multiin")
    if args.triple_in:
        directions.append("triplein")
    if args.all_in:
        directions.append("allin")
    if not args.skip_echo:
        directions.append("echo")

    results = []
    for idx in range(args.repeat):
        for direction in directions:
            case_seconds = 0.1 if direction == "stats" else args.seconds
            async_depth = args.async_depth if direction in ("in", "bridgeout", "bridgein", "lain", "multiin", "triplein", "allin") else 0
            result = run_case(direction, case_seconds, args.chunk_size, args.timeout_ms, async_depth)
            result["iteration"] = idx + 1
            print(f"[{idx + 1}/{args.repeat}] {direction}: rc={result['returncode']}")
            if "mb_per_s" in result:
                print(f"  {result['mb_per_s']:.2f} MB/s")
            elif result["stdout"]:
                print(f"  {result['stdout']}")
            if result["stderr"]:
                print(f"  stderr: {result['stderr']}")
            results.append(result)
            if result["returncode"] != 0:
                break

    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(f"wrote {output}")


if __name__ == "__main__":
    main()
