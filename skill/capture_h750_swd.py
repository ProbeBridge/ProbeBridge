#!/usr/bin/env python3
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path


def resolve_driver(driver: str) -> str:
    if driver != "auto":
        return driver
    cp = subprocess.run(["sigrok-cli", "--scan"], capture_output=True, text=True, timeout=10)
    text = (cp.stdout or "") + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=[^\s]+)", text)
    if not match:
        raise SystemExit("Kingst LA5016 not found by sigrok-cli --scan")
    selected = match.group(1)
    print(f"driver={selected}")
    return selected


def parse_rate(rate: str) -> int:
    text = rate.strip().replace(" ", "")
    match = re.fullmatch(r"(\d+(?:\.\d+)?)([kKmMgG]?)Hz", text)
    if not match:
        raise SystemExit(f"unsupported samplerate: {rate}")
    value = float(match.group(1))
    scale = {"": 1, "k": 1_000, "K": 1_000, "m": 1_000_000, "M": 1_000_000,
             "g": 1_000_000_000, "G": 1_000_000_000}[match.group(2)]
    return int(value * scale)


def run_cmd(cmd: str, timeout: float | None = None) -> subprocess.CompletedProcess[str]:
    print(cmd)
    cp = subprocess.run(cmd, text=True, timeout=timeout, shell=True)
    if cp.returncode != 0:
        raise SystemExit(cp.returncode)
    return cp


def run_cmd_capture(cmd: str, output: Path, timeout: float | None = None) -> int:
    print(cmd)
    cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, shell=True)
    text = (cp.stdout or "") + (cp.stderr or "")
    output.write_text(text, encoding="utf-8", errors="replace")
    if text:
        print(text, end="" if text.endswith("\n") else "\n")
    return cp.returncode


def openocd_scripts_dir() -> Path | None:
    exe = shutil.which("openocd")
    if not exe:
        return None
    path = Path(exe).resolve()
    for parent in path.parents:
        candidate = parent / "openocd" / "scripts"
        if (candidate / "interface" / "cmsis-dap.cfg").exists():
            return candidate
    return None


def openocd_command() -> str:
    script_dir = openocd_scripts_dir()
    script_arg = f'-s "{script_dir}" ' if script_dir else ""
    return (
        f'openocd {script_arg}-f interface/cmsis-dap.cfg '
        '-c "cmsis-dap backend usb_bulk; transport select swd" '
        '-f target/stm32h7x.cfg '
        '-c "adapter speed 100" '
        '-c "init; dap info; shutdown"'
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Capture H750 SWD/SWO waveform and convert SR to DSView DSL.")
    parser.add_argument("--name", default="h750_swd")
    parser.add_argument("--output-dir", default=r"G:\agent_test_project\daplinkv2_hw\capture\h750_swd")
    parser.add_argument("--samplerate", default="500MHz",
                        help="Default is 500MHz for clean SWD edge/duty measurement.")
    parser.add_argument("--samples", default="10000000")
    parser.add_argument("--duration-sec", type=float, default=None,
                        help="Override --samples with samplerate * duration. Useful for no-trigger long captures.")
    parser.add_argument("--threshold", default="1.4-1.4")
    parser.add_argument("--capture-ratio", type=int, default=1)
    parser.add_argument("--driver", default="auto")
    parser.add_argument("--channels", default="CH8,CH9,CH10,CH11")
    parser.add_argument("--trigger", default="CH9=r")
    parser.add_argument("--arm-delay", type=float, default=0.5)
    parser.add_argument("--capture-timeout", type=float, default=30.0)
    parser.add_argument("--stimulus", default=None)
    parser.add_argument("--openocd", action="store_true", help="Use a default OpenOCD SWD probe command as stimulus.")
    parser.add_argument("--allow-stimulus-fail", action="store_true",
                        help="Keep and analyze the capture even if the stimulus command fails.")
    parser.add_argument("--no-stimulus", action="store_true")
    parser.add_argument("--no-trigger", action="store_true", help="Capture immediately instead of waiting for CH9.")
    parser.add_argument("--no-dsl-decoder", action="store_true",
                        help="Do not embed the default SWD decoder preset into the generated DSView DSL file.")
    args = parser.parse_args()

    if args.duration_sec is not None:
        args.samples = str(max(1, int(parse_rate(args.samplerate) * args.duration_sec)))

    out_dir = Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    sr = out_dir / f"{args.name}_{datetime.now().strftime('%Y%m%d_%H%M%S')}.sr"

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
    if not args.no_trigger and args.trigger:
        capture_cmd.extend(["--triggers", args.trigger])

    proc = subprocess.Popen(capture_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(args.arm_delay)
        if not args.no_stimulus:
            stimulus = args.stimulus
            if args.openocd:
                stimulus = openocd_command()
            if stimulus is None:
                stimulus = f'"{sys.executable}" .\\skill\\pulse_swd.py --clock 100000 --loops 64 --bits 128'
            try:
                run_cmd(stimulus, timeout=args.capture_timeout)
            except SystemExit:
                if not args.allow_stimulus_fail:
                    raise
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

    channel_set = {ch.strip() for ch in args.channels.split(",")}
    dsl_decoder_args = ""
    if not args.no_dsl_decoder and {"CH8", "CH9"}.issubset(channel_set):
        dsl_decoder_args = " --decoder swd --map swclk=CH9 --map swdio=CH8"
    run_cmd(f'"{sys.executable}" .\\skill\\sr_to_dsview_fast.py "{sr}" --force{dsl_decoder_args}')
    if {"CH8", "CH9"}.issubset(channel_set):
        swd_txt = sr.with_suffix(".swd.txt")
        swd_ret = run_cmd_capture(
            f'sigrok-cli -i "{sr}" -P swd:swclk=CH9:swdio=CH8 '
            f'--protocol-decoder-samplenum --protocol-decoder-ann-class',
            swd_txt,
            timeout=args.capture_timeout,
        )
        if swd_ret != 0:
            print(f"SWD decode failed ret={swd_ret}, log={swd_txt}")
        else:
            print(f"SWD={swd_txt}")
    run_cmd(f'"{sys.executable}" G:\\agent_test_project\\rpi_pico\\skill\\pico-i2c-bridge\\scripts\\analyze_edges.py '
            f'"{sr}" --channels {args.channels} --limit 32')
    if {"CH8", "CH9"}.issubset(channel_set):
        run_cmd(f'"{sys.executable}" .\\skill\\analyze_swd_timing.py "{sr}"')
    if {"CH0", "CH3", "CH9"}.issubset(channel_set):
        run_cmd(f'"{sys.executable}" .\\skill\\analyze_swd_stages.py "{sr}" '
                f'--txt "{sr.with_suffix(".stage.txt")}" --csv "{sr.with_suffix(".stage.csv")}"')
    print(f"SR={sr}")
    print(f"DSL={sr.with_suffix('.dsl')}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
