#!/usr/bin/env python3
"""Batch HBProbe LA protocol capture and sigrok decode tests."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass, asdict
from datetime import datetime
from pathlib import Path


@dataclass(frozen=True)
class ProtocolCase:
    name: str
    status: str
    hw_kind: str | None
    decoder: str | None
    channels: str
    note: str


CASES = {
    "spi": ProtocolCase(
        name="spi",
        status="runnable",
        hw_kind="spi",
        decoder="spi:cs=D0:clk=D1:mosi=D2",
        channels="D0=CS#, D1=SCLK, D2=MOSI, D3=LOW",
        note="P4 GP-SPI source on GPIO26..28; MOSI-only decode.",
    ),
    "uart": ProtocolCase(
        name="uart",
        status="runnable",
        hw_kind="uart",
        decoder="uart:rx=D0:baudrate={uart_baud}",
        channels="D0=UART_TX/RX input, D1..D3=LOW",
        note="P4 RMT UART source on GPIO26.",
    ),
    "pwm": ProtocolCase(
        name="pwm",
        status="runnable",
        hw_kind="pwm",
        decoder=None,
        channels="D0=base, D1=base/2, D2=base/4, D3=base/8",
        note="LEDC clock source; use waveform/edge checks, no protocol decoder.",
    ),
    "counter": ProtocolCase(
        name="counter",
        status="runnable",
        hw_kind="counter",
        decoder=None,
        channels="D0..D3=4-bit counter, LSB first",
        note="PARLIO TX counter source; analyzed with la_counter_gap_analyze.py.",
    ),
    "i2c": ProtocolCase(
        name="i2c",
        status="runnable",
        hw_kind="i2c",
        decoder="i2c:scl=D0:sda=D1",
        channels="D0=SCL, D1=SDA",
        note="P4 GPIO bitbang I2C source on GPIO26=SCL/GPIO27=SDA.",
    ),
    "usb_pd": ProtocolCase(
        name="usb_pd",
        status="pending-source",
        hw_kind=None,
        decoder="usb_power_delivery:cc1=D0",
        channels="planned D0=CC1, optional D1=CC2",
        note="sigrok USB PD decoder exists; needs BMC/CC waveform source or external PD fixture.",
    ),
    "dp_aux": ProtocolCase(
        name="dp_aux",
        status="pending-decoder-source",
        hw_kind=None,
        decoder=None,
        channels="planned differential AUX comparator output",
        note="No libsigrokdecode DP AUX decoder found locally; needs physical front-end and decoder path.",
    ),
    "mipi_lp": ProtocolCase(
        name="mipi_lp",
        status="pending-decoder-source",
        hw_kind=None,
        decoder=None,
        channels="planned LP-DP/LP-DN digital comparator outputs",
        note="No direct MIPI D-PHY LP decoder found locally; DSI decoder is unrelated lighting DSI.",
    ),
}


def dsview_args_for_case(case: ProtocolCase) -> list[str]:
    if case.name == "spi":
        return [
            "--decoder", "spi",
            "--map", "cs=D0",
            "--map", "clk=D1",
            "--map", "mosi=D2",
        ]
    if case.name == "uart":
        return ["--decoder", "uart", "--map", "rxtx=D0"]
    if case.name == "i2c":
        return ["--decoder", "i2c", "--map", "scl=D0", "--map", "sda=D1"]
    return []


def run_command(cmd: list[str], log_path: Path, dry_run: bool) -> int:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    line = " ".join(cmd)
    print(f"$ {line}")
    with log_path.open("a", encoding="utf-8") as log:
        log.write(f"$ {line}\n")
        if dry_run:
            log.write("dry-run: command not executed\n")
            return 0
        proc = subprocess.run(cmd, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, check=False)
        log.write(proc.stdout)
        if proc.stdout:
            print(proc.stdout, end="")
        return proc.returncode


def hb_cmd(args: argparse.Namespace, *parts: str) -> list[str]:
    return [args.python, args.hbprobe_tool, *parts]


def capture_case(args: argparse.Namespace, case: ProtocolCase, out_dir: Path) -> dict[str, object]:
    stem = case.name
    sr_path = out_dir / f"{stem}.sr"
    prle_path = out_dir / f"{stem}.prle.bin"
    log_path = out_dir / f"{stem}.log"
    result: dict[str, object] = {
        "case": asdict(case),
        "sr": str(sr_path),
        "prle": str(prle_path),
        "log": str(log_path),
        "steps": [],
        "ok": False,
    }

    if case.status != "runnable" or case.hw_kind is None:
        result["skip_reason"] = case.status
        return result

    start_cmd = hb_cmd(args, "la-hw-pattern-start", "--hw-kind", case.hw_kind,
                       "--timeout-ms", str(args.timeout_ms), "--quiet")
    if case.hw_kind == "pwm":
        start_cmd += ["--base-hz", str(args.pwm_base_hz)]
    elif case.hw_kind == "counter":
        start_cmd += ["--base-hz", str(args.base_hz)]
    elif case.hw_kind == "spi":
        start_cmd += ["--spi-clock-hz", str(args.spi_clock_hz)]
    elif case.hw_kind == "uart":
        start_cmd += ["--uart-baud", str(args.uart_baud)]
    elif case.hw_kind == "i2c":
        start_cmd += ["--i2c-clock-hz", str(args.i2c_clock_hz)]

    stop_cmd = hb_cmd(args, "la-hw-pattern-stop", "--timeout-ms",
                      str(args.timeout_ms), "--quiet")
    capture_cmd = hb_cmd(
        args,
        "la-parlio-rle-psram-bench",
        "--mode", "direct-internal-pair",
        "--sample-rate-hz", str(args.sample_rate_hz),
        "--target-bytes", str(args.target_bytes),
        "--payload-bytes", str(args.payload_bytes),
        "--psram-buffer-bytes", str(args.psram_buffer_bytes),
        "--stream-usb",
        "--stream-ep-count", str(args.stream_ep_count),
        "--stream-drain-seconds", str(args.stream_drain_seconds),
        "--timeout-ms", str(args.timeout_ms),
        "--stream-timeout-ms", str(args.stream_timeout_ms),
        "--prle-output", str(prle_path),
        "--sr-output", str(sr_path),
        "--quiet",
    )

    try:
        rc = run_command(start_cmd, log_path, args.dry_run)
        result["steps"].append({"start": rc})
        if rc != 0:
            return result
        if not args.dry_run:
            time.sleep(args.settle_seconds)
        rc = run_command(capture_cmd, log_path, args.dry_run)
        result["steps"].append({"capture": rc})
        if rc != 0:
            return result
    finally:
        rc = run_command(stop_cmd, log_path, args.dry_run)
        result["steps"].append({"stop": rc})

    if case.decoder:
        decoder = case.decoder.format(uart_baud=args.uart_baud)
        decode_path = out_dir / f"{stem}.sigrok.txt"
        sigrok_cmd = [
            args.sigrok_cli,
            "-i", str(sr_path),
            "-P", decoder,
            "--protocol-decoder-samplenum",
        ]
        rc = run_command(sigrok_cmd, decode_path, args.dry_run)
        result["steps"].append({"sigrok_decode": rc})
        result["sigrok_decode"] = str(decode_path)
        if rc != 0:
            return result

    if case.name == "counter":
        analyzer = Path(args.counter_analyzer)
        analysis_path = out_dir / "counter_analysis.json"
        counter_cmd = [
            args.python, str(analyzer), str(sr_path),
            "--counter-hz", str(args.base_hz),
            "--json-output", str(analysis_path),
            "--fail-on-errors",
        ]
        rc = run_command(counter_cmd, log_path, args.dry_run)
        result["steps"].append({"counter_analyze": rc})
        result["counter_analysis"] = str(analysis_path)
        if rc != 0:
            return result

    if args.dsview and args.dsview_converter:
        converter = Path(args.dsview_converter)
        if converter.exists():
            dsl_path = out_dir / f"{stem}.dsl"
            dsl_cmd = [
                args.python, str(converter), str(sr_path),
                "-o", str(dsl_path),
                "--force",
                *dsview_args_for_case(case),
            ]
            rc = run_command(dsl_cmd, log_path, args.dry_run)
            result["steps"].append({"dsview_convert": rc})
            result["dsl"] = str(dsl_path)
        else:
            result["dsview_skip"] = f"converter not found: {converter}"

    result["ok"] = True
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--protocol", action="append", choices=sorted(CASES),
                        help="protocol to run; repeatable, default: all runnable cases")
    parser.add_argument("--output-dir",
                        default=f"capture/la_protocol_batch_{datetime.now().strftime('%Y%m%d_%H%M%S')}")
    parser.add_argument("--python", default=sys.executable)
    parser.add_argument("--hbprobe-tool", default="code/hbprobe/tools/hbprobe_bulk.py")
    parser.add_argument("--sigrok-cli", default=shutil.which("sigrok-cli") or "sigrok-cli")
    parser.add_argument("--counter-analyzer", default="skill/la_counter_gap_analyze.py")
    parser.add_argument("--dsview", action="store_true")
    parser.add_argument("--dsview-converter",
                        default="skill/sr_to_dsview_fast.py")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--continue-on-error", action="store_true", default=True)
    parser.add_argument("--sample-rate-hz", type=int, default=40_000_000)
    parser.add_argument("--target-bytes", type=int, default=1 * 1024 * 1024)
    parser.add_argument("--payload-bytes", type=int, default=192 * 1024)
    parser.add_argument("--psram-buffer-bytes", type=int, default=8 * 1024 * 1024)
    parser.add_argument("--stream-ep-count", type=int, choices=(1, 2), default=2)
    parser.add_argument("--stream-drain-seconds", type=float, default=2.0)
    parser.add_argument("--timeout-ms", type=int, default=10000)
    parser.add_argument("--stream-timeout-ms", type=int, default=100)
    parser.add_argument("--settle-seconds", type=float, default=0.02)
    parser.add_argument("--spi-clock-hz", type=int, default=1_000_000)
    parser.add_argument("--uart-baud", type=int, default=115200)
    parser.add_argument("--i2c-clock-hz", type=int, default=100000)
    parser.add_argument("--base-hz", type=int, default=1_000_000)
    parser.add_argument("--pwm-base-hz", type=int, default=20_000_000)
    args = parser.parse_args()

    selected = args.protocol or [
        name for name, case in CASES.items() if case.status == "runnable"
    ]
    out_dir = Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    manifest: dict[str, object] = {
        "created_at": datetime.now().isoformat(timespec="seconds"),
        "dry_run": args.dry_run,
        "args": vars(args),
        "cases": {name: asdict(case) for name, case in CASES.items()},
        "results": [],
    }

    exit_code = 0
    for name in selected:
        case = CASES[name]
        print(f"=== {name}: {case.status} ===")
        result = capture_case(args, case, out_dir)
        manifest["results"].append(result)
        if not result.get("ok") and case.status == "runnable":
            exit_code = 1
            if not args.continue_on_error:
                break

    manifest_path = out_dir / "manifest.json"
    with manifest_path.open("w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, sort_keys=True)
        f.write("\n")
    print(f"manifest: {manifest_path}")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
