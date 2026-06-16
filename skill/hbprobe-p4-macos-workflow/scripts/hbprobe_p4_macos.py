#!/usr/bin/env python3
"""Fixed macOS workflows for the local ESP32-P4 HBProbe board."""

from __future__ import annotations

import argparse
import glob
import json
import os
import platform
import re
import shlex
import subprocess
import sys
import time
import zipfile
from datetime import datetime
from pathlib import Path


REPO = Path(__file__).resolve().parents[3]
HBPROBE_DIR = REPO / "code" / "hbprobe"
BULK = HBPROBE_DIR / "tools" / "hbprobe_bulk.py"
COUNTER_ANALYZER = REPO / "skill" / "la_counter_gap_analyze.py"
IDF_EXPORT = Path("/Users/franklong/esp/esp-idf/export.sh")

GPIO_STRAP_REG = 0x500E0038
LP_SYSTEM_REG_SYS_CTRL_REG = 0x50110008
LP_SYSTEM_FORCE_DOWNLOAD_BOOT_MASK = 0x00000004


def fail(message: str, code: int = 2) -> None:
    raise SystemExit(f"error: {message}")


def require_macos(allow_non_macos: bool) -> None:
    if platform.system() != "Darwin" and not allow_non_macos:
        fail("this workflow is macOS-only; pass --allow-non-macos only for dry inspection")


def run(cmd: list[str], *, cwd: Path = REPO, check: bool = True) -> subprocess.CompletedProcess[str]:
    print("+", shlex.join(str(part) for part in cmd), flush=True)
    result = subprocess.run(
        [str(part) for part in cmd],
        cwd=cwd,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    if result.stdout:
        print(result.stdout, end="" if result.stdout.endswith("\n") else "\n")
    if check and result.returncode != 0:
        raise subprocess.CalledProcessError(
            result.returncode, [str(part) for part in cmd], output=result.stdout
        )
    return result


def run_print(cmd: list[str], *, cwd: Path = REPO, check: bool = True) -> subprocess.CompletedProcess[str]:
    result = run(cmd, cwd=cwd, check=check)
    return result


def run_idf_shell(command: str, *, cwd: Path = HBPROBE_DIR, check: bool = True) -> subprocess.CompletedProcess[str]:
    if not IDF_EXPORT.exists():
        fail(f"IDF export script not found: {IDF_EXPORT}")
    script = f"set -e; . {shlex.quote(str(IDF_EXPORT))} >/tmp/hb_idf_export.log; {command}"
    return run_print(["zsh", "-lc", script], cwd=cwd, check=check)


def bulk_cmd(args: list[str], *, check: bool = True) -> subprocess.CompletedProcess[str]:
    return run_print([sys.executable, str(BULK), *args], cwd=REPO, check=check)


def status_cmd(args: argparse.Namespace) -> int:
    result = bulk_cmd(["la-status", "--timeout-ms", str(args.timeout_ms)], check=False)
    return result.returncode


def find_rom_port(requested: str | None) -> str:
    if requested:
        return requested
    env_port = os.environ.get("HB_P4_ROM_PORT")
    if env_port:
        return env_port
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    if not ports:
        fail("no /dev/cu.usbmodem* ROM/JTAG serial port found")
    # Prefer the ESP32-P4 USB Serial/JTAG style port over debug-console aliases.
    for port in ports:
        if "debug" not in port.lower():
            return port
    return ports[0]


def wait_rom_port(requested: str | None, timeout_s: float) -> str:
    deadline = time.monotonic() + timeout_s
    last_error = ""
    while time.monotonic() < deadline:
        try:
            port = find_rom_port(requested)
            if Path(port).exists():
                return port
            last_error = f"{port} does not exist"
        except SystemExit as exc:
            last_error = str(exc)
        time.sleep(0.25)
    fail(f"ROM/JTAG serial port did not appear: {last_error}")


def esptool(args: list[str], *, port: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    joined = shlex.join([
        "python", "-m", "esptool", "--chip", "esp32p4", "-p", port, *args
    ])
    return run_idf_shell(joined, check=check)


def parse_read_mem(stdout: str) -> int:
    match = re.search(r"=\s*(0x[0-9a-fA-F]+)", stdout)
    if not match:
        matches = re.findall(r"0x[0-9a-fA-F]+", stdout)
        if not matches:
            fail("could not parse esptool read-mem output")
        return int(matches[-1], 16)
    return int(match.group(1), 16)


def read_mem(port: str, address: int) -> int:
    result = esptool([
        "--before", "no-reset",
        "--after", "no-reset",
        "--no-stub",
        "read-mem", f"0x{address:08x}",
    ], port=port)
    return parse_read_mem(result.stdout)


def read_mem_maybe(port: str, address: int) -> int | None:
    result = esptool([
        "--before", "no-reset",
        "--after", "no-reset",
        "--no-stub",
        "read-mem", f"0x{address:08x}",
    ], port=port, check=False)
    if result.returncode != 0:
        return None
    return parse_read_mem(result.stdout)


def rom_regs_cmd(args: argparse.Namespace) -> int:
    port = find_rom_port(args.port)
    strap = read_mem(port, GPIO_STRAP_REG)
    sys_ctrl = read_mem(port, LP_SYSTEM_REG_SYS_CTRL_REG)
    print(f"rom-port: {port}")
    print(f"GPIO_STRAP_REG=0x{strap:08x}")
    print(f"LP_SYSTEM_REG_SYS_CTRL_REG=0x{sys_ctrl:08x}")
    print(f"force_download_bit={1 if (sys_ctrl & LP_SYSTEM_FORCE_DOWNLOAD_BOOT_MASK) else 0}")
    return 0


def clear_force_download(port: str) -> int:
    before = read_mem(port, LP_SYSTEM_REG_SYS_CTRL_REG)
    if before & LP_SYSTEM_FORCE_DOWNLOAD_BOOT_MASK:
        esptool([
            "--before", "no-reset",
            "--after", "no-reset",
            "--no-stub",
            "write-mem",
            f"0x{LP_SYSTEM_REG_SYS_CTRL_REG:08x}",
            "0x00000000",
            f"0x{LP_SYSTEM_FORCE_DOWNLOAD_BOOT_MASK:08x}",
        ], port=port)
    after = read_mem_maybe(port, LP_SYSTEM_REG_SYS_CTRL_REG)
    if after is None:
        print(
            f"force-download: before=0x{before:08x} after=<unavailable> "
            "target may have left ROM after register write"
        )
        return before & ~LP_SYSTEM_FORCE_DOWNLOAD_BOOT_MASK
    print(
        f"force-download: before=0x{before:08x} after=0x{after:08x} "
        f"cleared={1 if not (after & LP_SYSTEM_FORCE_DOWNLOAD_BOOT_MASK) else 0}"
    )
    return after


def clear_force_download_cmd(args: argparse.Namespace) -> int:
    port = find_rom_port(args.port)
    clear_force_download(port)
    return 0


def hard_reset_from_rom(port: str) -> None:
    # The dummy read may fail if the target leaves ROM while the command is in flight.
    esptool([
        "--before", "no-reset",
        "--after", "hard-reset",
        "--no-stub",
        "read-mem", f"0x{LP_SYSTEM_REG_SYS_CTRL_REG:08x}",
    ], port=port, check=False)


def poll_app(timeout_s: float, timeout_ms: int) -> bool:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        result = bulk_cmd(["la-status", "--timeout-ms", str(timeout_ms)], check=False)
        if result.returncode == 0:
            return True
        time.sleep(0.5)
    return False


def reset_to_app_cmd(args: argparse.Namespace) -> int:
    if status_cmd(args) == 0:
        print("HBProbe app is already alive.")
        return 0
    port = find_rom_port(args.port)
    clear_force_download(port)
    if poll_app(1.5, args.timeout_ms):
        return 0
    hard_reset_from_rom(port)
    if not poll_app(args.poll_seconds, args.timeout_ms):
        fail("HBProbe app did not enumerate after USB Serial/JTAG hard reset")
    return 0


def boot_rom_cmd(args: argparse.Namespace) -> int:
    bulk_cmd(["boot-rom", "--timeout-ms", str(args.timeout_ms)])
    return 0


def force_reboot_to_app(args: argparse.Namespace) -> None:
    if status_cmd(args) == 0:
        boot_rom_cmd(args)
        time.sleep(1.0)
    reset_to_app_cmd(args)


def build_cmd(args: argparse.Namespace) -> int:
    run_idf_shell("idf.py build", cwd=HBPROBE_DIR)
    return 0


def flash_current_cmd(args: argparse.Namespace) -> int:
    if status_cmd(args) == 0:
        bulk_cmd(["boot-rom", "--timeout-ms", str(args.timeout_ms)])
        time.sleep(1.0)
    run_idf_shell("idf.py build", cwd=HBPROBE_DIR)
    port = wait_rom_port(args.port, args.poll_seconds)
    command = "cd build && " + shlex.join([
        "python", "-m", "esptool", "--chip", "esp32p4",
        "-p", port, "-b", str(args.baud),
        "--before", "no-reset",
        "--after", "no-reset",
        "write-flash", "@flash_args",
    ])
    run_idf_shell(command, cwd=HBPROBE_DIR)
    reset_args = argparse.Namespace(
        port=port,
        timeout_ms=args.timeout_ms,
        poll_seconds=args.poll_seconds,
    )
    return reset_to_app_cmd(reset_args)


def counter12_capture_cmd(args: argparse.Namespace) -> int:
    if args.reset_first:
        force_reboot_to_app(args)
    elif status_cmd(args) != 0:
        reset_to_app_cmd(args)

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = REPO / "capture" / "la_counter_gap_20260617"
    out_dir.mkdir(parents=True, exist_ok=True)
    prefix = args.prefix or f"counter12_{args.counter_hz // 1000}khz_{stamp}"
    raw = out_dir / f"{prefix}_raw.bin"
    sr = out_dir / f"{prefix}_{args.sample_rate_hz // 1000000}msps.sr"
    analysis_json = out_dir / f"{prefix}_analysis.json"

    try:
        bulk_cmd([
            "la-hw-pattern-start",
            "--hw-kind", "counter12",
            "--base-hz", str(args.counter_hz),
            "--timeout-ms", str(args.timeout_ms),
        ])
        bulk_cmd([
            "la-capture-raw-buffer",
            "--sample-rate", str(args.sample_rate_hz),
            "--payload-bytes", str(args.payload_bytes),
            "--target-bytes", str(args.target_bytes),
            "--rx-bytes", str(args.rx_bytes),
            "--read-window", "first",
            "--read-all",
            "--output", str(raw),
            "--sr-output", str(sr),
            "--timeout-ms", str(args.timeout_ms),
            "--quiet",
        ], check=True)
    finally:
        bulk_cmd(["la-hw-pattern-stop", "--timeout-ms", str(args.timeout_ms)], check=False)

    run_print([
        sys.executable,
        str(COUNTER_ANALYZER),
        str(sr),
        "--channels", "0,1,2,3,4,5,6,7,8,9,10,11",
        "--counter-hz", str(args.counter_hz),
        "--expected-step", "1",
        "--json-output", str(analysis_json),
        "--fail-on-errors",
    ])
    print(f"counter12-raw={raw}")
    print(f"counter12-sr={sr}")
    print(f"counter12-analysis={analysis_json}")
    return 0


def parse_sr_samplerate(metadata: str) -> int:
    match = re.search(r"samplerate\s*=\s*([0-9]+)", metadata)
    if not match:
        fail("could not parse .sr samplerate")
    return int(match.group(1))


def parse_sr_unitsize(metadata: str) -> int:
    match = re.search(r"unitsize\s*=\s*([0-9]+)", metadata)
    if not match:
        fail("could not parse .sr unitsize")
    return int(match.group(1))


def read_sr_logic_samples(path: Path) -> tuple[int, list[int]]:
    with zipfile.ZipFile(path) as archive:
        metadata = archive.read("metadata").decode(errors="replace")
        sample_rate = parse_sr_samplerate(metadata)
        unitsize = parse_sr_unitsize(metadata)
        logic_names = [
            name for name in archive.namelist()
            if name.startswith("logic-") and not name.endswith("/")
        ]
        if not logic_names:
            fail(f"no logic payload found in {path}")
        data = archive.read(logic_names[0])
    if unitsize not in (1, 2, 4):
        fail(f"unsupported .sr unitsize={unitsize}")
    if len(data) % unitsize != 0:
        fail(f"logic payload length is not aligned to unitsize: {len(data)} vs {unitsize}")
    values: list[int] = []
    for offset in range(0, len(data), unitsize):
        values.append(int.from_bytes(data[offset:offset + unitsize], "little"))
    return sample_rate, values


def channel_run_lengths(values: list[int], channel: int,
                        skip_samples: int, skip_tail_samples: int) -> list[int]:
    if skip_tail_samples:
        window = values[skip_samples:-skip_tail_samples]
    else:
        window = values[skip_samples:]
    if not window:
        return []
    runs: list[int] = []
    prev = (window[0] >> channel) & 1
    run = 1
    for sample in window[1:]:
        value = (sample >> channel) & 1
        if value == prev:
            run += 1
        else:
            runs.append(run)
            prev = value
            run = 1
    runs.append(run)
    return runs


def state_runs(values: list[int], channels: list[int],
               skip_samples: int, skip_tail_samples: int) -> list[tuple[int, int, int, int]]:
    if skip_tail_samples:
        window = values[skip_samples:-skip_tail_samples]
        base = skip_samples
    else:
        window = values[skip_samples:]
        base = skip_samples
    if not window:
        return []

    def extract(value: int) -> int:
        state = 0
        for bit, ch in enumerate(channels):
            if value & (1 << ch):
                state |= 1 << bit
        return state

    runs: list[tuple[int, int, int, int]] = []
    start = base
    current = extract(window[0])
    for offset, sample in enumerate(window[1:], 1):
        state = extract(sample)
        if state != current:
            end = base + offset
            runs.append((start, end, current, end - start))
            start = end
            current = state
    end = base + len(window)
    runs.append((start, end, current, end - start))
    return runs


def walking16_capture_cmd(args: argparse.Namespace) -> int:
    if args.reset_first:
        force_reboot_to_app(args)
    elif status_cmd(args) != 0:
        reset_to_app_cmd(args)

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = REPO / "capture" / "la_counter_gap_20260617"
    out_dir.mkdir(parents=True, exist_ok=True)
    prefix = args.prefix or f"walking16_{args.pattern_hz // 1000}khz_{stamp}"
    raw = out_dir / f"{prefix}_raw.bin"
    sr = out_dir / f"{prefix}_{args.sample_rate_hz // 1000000}msps.sr"
    analysis_json = out_dir / f"{prefix}_analysis.json"
    dsl = sr.with_suffix(".dsl")

    try:
        bulk_cmd([
            "la-hw-pattern-start",
            "--hw-kind", "walking16",
            "--base-hz", str(args.pattern_hz),
            "--timeout-ms", str(args.timeout_ms),
        ])
        bulk_cmd([
            "la-capture-raw-buffer",
            "--sample-rate", str(args.sample_rate_hz),
            "--payload-bytes", str(args.payload_bytes),
            "--target-bytes", str(args.target_bytes),
            "--rx-bytes", str(args.rx_bytes),
            "--read-window", "first",
            "--read-all",
            "--output", str(raw),
            "--sr-output", str(sr),
            "--timeout-ms", str(args.timeout_ms),
            "--quiet",
        ], check=True)
    finally:
        bulk_cmd(["la-hw-pattern-stop", "--timeout-ms", str(args.timeout_ms)], check=False)

    sample_rate, values = read_sr_logic_samples(sr)
    channels = list(range(16))
    runs = state_runs(values, channels, args.skip_samples, args.skip_tail_samples)
    if len(runs) < 4:
        fail("not enough walking16 state runs captured")

    expected_run = sample_rate / float(args.pattern_hz)
    max_good = int(round(expected_run * args.max_run_factor))
    min_good = int(args.min_run_samples)

    transition_errors: list[dict[str, int]] = []
    invalid_states: list[dict[str, int]] = []
    long_runs: list[dict[str, int]] = []
    short_runs: list[dict[str, int]] = []
    for idx, run in enumerate(runs):
        state = run[2]
        if state == 0 or (state & (state - 1)) != 0:
            invalid_states.append({
                "run_index": idx,
                "sample": run[0],
                "state": state,
                "length": run[3],
            })
        if run[3] > max_good:
            long_runs.append({"run_index": idx, "sample": run[0],
                              "state": state, "length": run[3]})
        if run[3] < min_good:
            short_runs.append({"run_index": idx, "sample": run[0],
                               "state": state, "length": run[3]})

    for idx, (left, right) in enumerate(zip(runs, runs[1:])):
        left_state = left[2]
        expected = ((left_state << 1) & 0xFFFF) or 0x0001
        if right[2] != expected:
            transition_errors.append({
                "run_index": idx,
                "sample": right[0],
                "from": left_state,
                "to": right[2],
                "expected": expected,
                "left_len": left[3],
                "right_len": right[3],
            })

    channel_stats = []
    start = args.skip_samples
    end = len(values) - args.skip_tail_samples if args.skip_tail_samples else len(values)
    window = values[start:end]
    for ch in channels:
        mask = 1 << ch
        edges = sum(1 for left, right in zip(window, window[1:]) if (left ^ right) & mask)
        high = sum(1 for value in window if value & mask)
        channel_stats.append({
            "channel": ch,
            "edge_count": edges,
            "high_count": high,
            "high_pct": (100.0 * high / len(window)) if window else 0.0,
        })

    result = {
        "file": str(sr),
        "sample_rate_hz": sample_rate,
        "pattern_hz": args.pattern_hz,
        "analysis_start": args.skip_samples,
        "analysis_end": end,
        "samples_analyzed": max(0, end - start),
        "expected_run_samples": expected_run,
        "run_count": len(runs),
        "run_min": min((run[3] for run in runs), default=0),
        "run_avg": (sum(run[3] for run in runs) / len(runs)) if runs else 0.0,
        "run_max": max((run[3] for run in runs), default=0),
        "transition_error_count": len(transition_errors),
        "invalid_state_count": len(invalid_states),
        "long_run_count": len(long_runs),
        "short_run_count": len(short_runs),
        "first_transition_errors": transition_errors[:12],
        "first_invalid_states": invalid_states[:12],
        "first_long_runs": long_runs[:12],
        "first_short_runs": short_runs[:12],
        "channel_stats": channel_stats,
    }
    analysis_json.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n",
                             encoding="utf-8")

    converter = REPO / "skill" / "sr_to_dsview_fast.py"
    if converter.exists():
        run_print([sys.executable, str(converter), str(sr), "-o", str(dsl), "--force"])

    print(
        "walking16-summary:",
        f"file={sr}",
        f"sample_rate={sample_rate}",
        f"samples={result['samples_analyzed']}",
        f"runs={result['run_count']}",
        f"run_min/avg/max={result['run_min']}/{result['run_avg']:.3f}/{result['run_max']}",
        f"expected_run={expected_run:.3f}",
        f"transition_errors={result['transition_error_count']}",
        f"invalid_states={result['invalid_state_count']}",
        f"long_runs={result['long_run_count']}",
        f"short_runs={result['short_run_count']}",
    )
    for item in channel_stats[12:16]:
        print(
            "walking16-high-channel:",
            f"ch={item['channel']}",
            f"edges={item['edge_count']}",
            f"high_pct={item['high_pct']:.3f}",
        )
    print(f"walking16-raw={raw}")
    print(f"walking16-sr={sr}")
    print(f"walking16-dsl={dsl}")
    print(f"walking16-analysis={analysis_json}")

    if transition_errors or invalid_states or long_runs or short_runs:
        fail("walking16 check failed", code=3)
    print("walking16 check PASS")
    return 0


def pwm_gap_check_cmd(args: argparse.Namespace) -> int:
    if args.reset_first:
        force_reboot_to_app(args)
    elif status_cmd(args) != 0:
        reset_to_app_cmd(args)

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = REPO / "capture" / "la_counter_gap_20260617"
    out_dir.mkdir(parents=True, exist_ok=True)
    prefix = args.prefix or f"pwm_gap_rx{args.rx_bytes}_{stamp}"
    raw = out_dir / f"{prefix}_raw.bin"
    sr = out_dir / f"{prefix}.sr"

    try:
        bulk_cmd([
            "la-hw-pattern-start",
            "--hw-kind", "pwm",
            "--base-hz", str(args.base_hz),
            "--timeout-ms", str(args.timeout_ms),
            "--quiet",
        ])
        bulk_cmd([
            "la-capture-raw-buffer",
            "--sample-rate", str(args.sample_rate_hz),
            "--payload-bytes", str(args.payload_bytes),
            "--target-bytes", str(args.target_bytes),
            "--rx-bytes", str(args.rx_bytes),
            "--read-window", "first",
            "--read-all",
            "--output", str(raw),
            "--sr-output", str(sr),
            "--timeout-ms", str(args.timeout_ms),
            "--quiet",
        ])
    finally:
        bulk_cmd(["la-hw-pattern-stop", "--timeout-ms", str(args.timeout_ms), "--quiet"],
                 check=False)

    sample_rate, values = read_sr_logic_samples(sr)
    failed = False
    print(f"pwm-gap-raw={raw}")
    print(f"pwm-gap-sr={sr}")
    print(f"sample_rate={sample_rate} samples={len(values)} rx_bytes={args.rx_bytes}")
    for channel, divider in ((2, 4), (3, 8)):
        freq = args.base_hz / divider
        expected_half = sample_rate / (2.0 * freq)
        threshold = expected_half * args.gap_factor
        runs = channel_run_lengths(values, channel, args.skip_samples, args.skip_tail_samples)
        if not runs:
            fail(f"no runs for D{channel}")
        long_runs = [run for run in runs if run > threshold]
        print(
            f"D{channel}: freq={freq:.0f}Hz expected_half={expected_half:.3f} "
            f"run_min/avg/max={min(runs)}/{sum(runs) / len(runs):.6f}/{max(runs)} "
            f"long_runs={len(long_runs)} threshold={threshold:.3f}"
        )
        if long_runs:
            failed = True
    if failed:
        fail("PWM gap check failed", code=3)
    print("PWM gap check PASS")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--allow-non-macos", action="store_true",
                        help="allow dry inspection outside macOS; do not use for this board")
    parser.add_argument("--port", help="ESP32-P4 USB Serial/JTAG ROM port, e.g. /dev/cu.usbmodem11101")
    parser.add_argument("--timeout-ms", type=int, default=10000)
    parser.add_argument("--poll-seconds", type=float, default=8.0)

    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("status", help="check HBProbe app status").set_defaults(func=status_cmd)
    sub.add_parser("boot-rom", help="ask HBProbe app to enter ROM download mode").set_defaults(func=boot_rom_cmd)
    sub.add_parser("build", help="build current HBProbe firmware with the configured ESP-IDF").set_defaults(func=build_cmd)
    sub.add_parser("rom-regs", help="read strap and force-download registers without reset").set_defaults(func=rom_regs_cmd)
    sub.add_parser("clear-force-download", help="clear only LP force-download bit 2").set_defaults(func=clear_force_download_cmd)
    sub.add_parser("reset-to-app", help="clear force-download bit and hard-reset via USB Serial/JTAG").set_defaults(func=reset_to_app_cmd)
    flash = sub.add_parser("flash-current", help="flash current firmware and recover to app")
    flash.add_argument("--baud", type=int, default=460800)
    flash.set_defaults(func=flash_current_cmd)

    counter = sub.add_parser("counter12-capture", help="run safe counter12 raw-buffer capture and gap analyzer")
    counter.add_argument("--counter-hz", type=int, default=1_000_000)
    counter.add_argument("--sample-rate-hz", "--sample-rate", dest="sample_rate_hz", type=int, default=40_000_000)
    counter.add_argument("--payload-bytes", type=int, default=4 * 1024 * 1024)
    counter.add_argument("--target-bytes", type=int, default=1 * 1024 * 1024)
    counter.add_argument("--rx-bytes", type=int, choices=(4096, 8192, 16384, 32768), default=4096)
    counter.add_argument("--no-reset-first", dest="reset_first", action="store_false",
                         help="do not reboot to a clean app before capture")
    counter.set_defaults(reset_first=True)
    counter.add_argument("--prefix")
    counter.set_defaults(func=counter12_capture_cmd)

    walking = sub.add_parser("walking16-capture", help="run 16-channel walking-one-hot raw-buffer capture and analyzer")
    walking.add_argument("--pattern-hz", type=int, default=1_000_000)
    walking.add_argument("--sample-rate-hz", "--sample-rate", dest="sample_rate_hz", type=int, default=40_000_000)
    walking.add_argument("--payload-bytes", type=int, default=4 * 1024 * 1024)
    walking.add_argument("--target-bytes", type=int, default=1 * 1024 * 1024)
    walking.add_argument("--rx-bytes", type=int, choices=(4096, 8192, 16384, 32768), default=4096)
    walking.add_argument("--skip-samples", type=int, default=5000)
    walking.add_argument("--skip-tail-samples", type=int, default=1000)
    walking.add_argument("--max-run-factor", type=float, default=2.5)
    walking.add_argument("--min-run-samples", type=int, default=1)
    walking.add_argument("--no-reset-first", dest="reset_first", action="store_false",
                         help="do not reboot to a clean app before capture")
    walking.set_defaults(reset_first=True)
    walking.add_argument("--prefix")
    walking.set_defaults(func=walking16_capture_cmd)

    pwm_gap = sub.add_parser("pwm-gap-check", help="run PWM raw-buffer capture and check D2/D3 continuity")
    pwm_gap.add_argument("--base-hz", type=int, default=20_000_000)
    pwm_gap.add_argument("--sample-rate-hz", "--sample-rate", dest="sample_rate_hz",
                         type=int, default=40_000_000)
    pwm_gap.add_argument("--payload-bytes", type=int, default=4 * 1024 * 1024)
    pwm_gap.add_argument("--target-bytes", type=int, default=1 * 1024 * 1024)
    pwm_gap.add_argument("--rx-bytes", type=int, choices=(4096, 8192, 16384, 32768),
                         default=32768)
    pwm_gap.add_argument("--gap-factor", type=float, default=2.5)
    pwm_gap.add_argument("--skip-samples", type=int, default=1000)
    pwm_gap.add_argument("--skip-tail-samples", type=int, default=1000)
    pwm_gap.add_argument("--no-reset-first", dest="reset_first", action="store_false",
                         help="do not reboot to a clean app before capture")
    pwm_gap.set_defaults(reset_first=True)
    pwm_gap.add_argument("--prefix")
    pwm_gap.set_defaults(func=pwm_gap_check_cmd)
    return parser


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()
    require_macos(args.allow_non_macos)
    return int(args.func(args) or 0)


if __name__ == "__main__":
    raise SystemExit(main())
