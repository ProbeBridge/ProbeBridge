#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None


VID = 0x0D28
PID = 0x0205
INTERFACE_DAP = 2
EP_DAP_OUT = 0x01
EP_DAP_IN = 0x81
CTRL_OUT = 0x40
REQ_SET_MODE = 0x01
REQ_SET_SWO_SYNTHETIC = 0x05
REQ_SET_SWO_RX_BACKEND = 0x06
MODE_IDLE = 0
ID_DAP_SWO_TRANSPORT = 0x17
ID_DAP_SWO_MODE = 0x18
ID_DAP_SWO_BAUDRATE = 0x19
ID_DAP_SWO_CONTROL = 0x1A
ID_DAP_SWO_DATA = 0x1C
ID_DAP_SWO_EXTENDED_STATUS = 0x1E
DAP_SWO_UART = 1
DAP_SWO_CAPTURE_ACTIVE = 1
SWO_RX_BACKEND_UART = 0
SWO_RX_BACKEND_UHCI_DMA = 1
H750_CORE_HZ = 480_000_000
SWO_CODR = 0x5C003010
SWO_SPPR = 0x5C0030F0
SWO_LAR = 0x5C003FB0
SWTF_CTRL = 0x5C004000
SWTF_LAR = 0x5C004FB0
CORESIGHT_UNLOCK = 0xC5ACCE55


def run_checked(cmd: list[str], timeout: float | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, check=True, capture_output=True, text=True, timeout=timeout)


def resolve_openocd(explicit: str | None) -> str:
    if explicit:
        return explicit
    found = shutil.which("openocd")
    if found:
        return found
    base = Path.home() / "AppData/Local/Microsoft/WinGet/Packages"
    matches = list(base.glob("xpack-dev-tools.openocd-xpack*/**/bin/openocd.exe"))
    if matches:
        return str(matches[0])
    raise FileNotFoundError("openocd.exe not found")


def resolve_openocd_scripts(openocd: str, explicit: str | None) -> str:
    if explicit:
        return explicit
    exe = Path(openocd).resolve()
    for parent in exe.parents:
        candidate = parent / "openocd" / "scripts"
        if (candidate / "interface" / "cmsis-dap.cfg").exists():
            return str(candidate)
    raise FileNotFoundError("OpenOCD scripts directory not found")


def resolve_nm(explicit: str | None) -> str:
    if explicit:
        return explicit
    found = shutil.which("arm-none-eabi-nm")
    if found:
        return found
    candidate = Path(r"C:\Program Files (x86)\Arm GNU Toolchain arm-none-eabi\14.2 rel1\bin\arm-none-eabi-nm.exe")
    if candidate.exists():
        return str(candidate)
    raise FileNotFoundError("arm-none-eabi-nm not found")


def parse_symbols(elf: Path, nm: str) -> dict[str, int]:
    cp = run_checked([nm, "-n", str(elf)])
    names = {
        "hbtest_swo_stream_enable",
        "hbtest_swo_stream_bytes_per_service",
        "hbtest_uart_stream_enable",
    }
    symbols: dict[str, int] = {}
    for line in cp.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[2] in names:
            symbols[parts[2]] = int(parts[0], 16)
    missing = names - symbols.keys()
    if missing:
        raise RuntimeError(f"missing ELF symbols: {sorted(missing)}")
    return symbols


def find_usb() -> usb.core.Device:
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise RuntimeError(f"USB device {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


def dap_xfer(dev: usb.core.Device, payload: list[int], timeout_ms: int) -> bytes:
    dev.write(EP_DAP_OUT, bytes(payload), timeout=timeout_ms)
    return bytes(dev.read(EP_DAP_IN, 512, timeout=timeout_ms))


def start_p4_swo_capture(baud: int, backend: int, timeout_ms: int) -> dict[str, int | str]:
    dev = find_usb()
    usb.util.claim_interface(dev, INTERFACE_DAP)
    try:
        dev.ctrl_transfer(CTRL_OUT, REQ_SET_MODE, MODE_IDLE, 0, None)
        dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWO_SYNTHETIC, 0, 0, None)
        dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWO_RX_BACKEND, backend, 0, None)
        dap_xfer(dev, [ID_DAP_SWO_TRANSPORT, 1], timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_MODE, DAP_SWO_UART], timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_BAUDRATE] + list(struct.pack("<I", baud)), timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, DAP_SWO_CAPTURE_ACTIVE, 0x80 | backend], timeout_ms)
        return read_swo_debug_status(dev, timeout_ms)
    finally:
        usb.util.release_interface(dev, INTERFACE_DAP)
        usb.util.dispose_resources(dev)


def le32(data: bytes, offset: int) -> int | None:
    if offset + 4 > len(data):
        return None
    return struct.unpack_from("<I", data, offset)[0]


def read_swo_debug_status(dev: usb.core.Device, timeout_ms: int) -> dict[str, int | str]:
    resp = dap_xfer(dev, [ID_DAP_SWO_EXTENDED_STATUS, 0x83], timeout_ms)
    if not resp or resp[0] != ID_DAP_SWO_EXTENDED_STATUS:
        return {"error": f"bad extended status response: {resp[:8].hex()}"}
    data = resp[1:]
    out: dict[str, int | str] = {}
    if len(data) >= 5:
        out["status"] = data[0]
        out["buffered_count"] = le32(data, 1) or 0
    if len(data) >= 62:
        off = 5
        out["gpio_level"] = data[off]
        off += 1
        for name in (
            "gpio_edges",
            "uart_actual_baud",
            "uart_data_events",
            "uart_break_events",
            "uart_buffer_full_events",
            "uart_fifo_ovf_events",
            "uart_frame_err_events",
            "uart_parity_err_events",
            "rmt_init_err",
            "rmt_recv_err",
            "rmt_done_count",
            "rmt_symbol_count",
            "rmt_last_symbol_count",
            "rmt_first_symbol",
        ):
            out[name] = le32(data, off) or 0
            off += 4
        first = int(out.get("rmt_first_symbol", 0))
        out["rmt_first_duration0"] = first & 0x7FFF
        out["rmt_first_level0"] = (first >> 15) & 0x1
        out["rmt_first_duration1"] = (first >> 16) & 0x7FFF
        out["rmt_first_level1"] = (first >> 31) & 0x1
        if len(data) >= 102:
            for name in (
                "swo_rx_backend",
                "swo_active_rx_backend",
                "uhci_started",
                "uhci_init_err",
                "uhci_receive_err",
                "uhci_partial_events",
                "uhci_eof_events",
                "uhci_rx_bytes",
                "uhci_ring_dropped",
                "uhci_ring_high_water",
            ):
                out[name] = le32(data, off) or 0
                off += 4
    else:
        out["raw_hex"] = data.hex()
    return out


def read_and_stop_p4_swo(timeout_ms: int, drain_seconds: float, chunk_size: int) -> dict[str, object]:
    dev = find_usb()
    usb.util.claim_interface(dev, INTERFACE_DAP)
    total = 0
    reads = 0
    nonzero_reads = 0
    sample = bytearray()
    start = time.perf_counter()
    try:
        req_len = min(chunk_size, 508)
        req = [ID_DAP_SWO_DATA] + list(struct.pack("<H", req_len))
        deadline = start + drain_seconds
        while time.perf_counter() < deadline:
            resp = dap_xfer(dev, req, timeout_ms)
            if not resp or resp[0] != ID_DAP_SWO_DATA:
                raise RuntimeError(f"bad SWO_Data response: {resp[:8].hex()}")
            count = resp[2] | (resp[3] << 8)
            data = resp[4:4 + count]
            total += count
            reads += 1
            if count:
                nonzero_reads += 1
                if len(sample) < 128:
                    sample.extend(data[:128 - len(sample)])
        debug = read_swo_debug_status(dev, timeout_ms)
        dap_xfer(dev, [ID_DAP_SWO_CONTROL, 0], timeout_ms)
    finally:
        usb.util.release_interface(dev, INTERFACE_DAP)
        usb.util.dispose_resources(dev)
    elapsed = time.perf_counter() - start
    return {
        "bytes": total,
        "read_elapsed_s": elapsed,
        "read_mb_s": total / elapsed / 1_000_000 if elapsed else 0.0,
        "reads": reads,
        "nonzero_reads": nonzero_reads,
        "sample_hex": bytes(sample).hex(),
        "sample_ascii": "".join(chr(b) if b in (9, 10, 13) or 32 <= b <= 126 else "." for b in sample),
        "debug": debug,
    }


def prescaler_for_rate(rate: int) -> tuple[int, float]:
    prescaler = max(0, (H750_CORE_HZ // rate) - 1)
    if prescaler > 0x1FFF:
        prescaler = 0x1FFF
    return prescaler, H750_CORE_HZ / (prescaler + 1)


def active_ms_for_rate(rate: float, buffer_budget_bytes: int, min_active_ms: int) -> int:
    return int(max(min_active_ms, min(1000, (buffer_budget_bytes * 10 * 1000) / rate)))


def ppm(actual: float, nominal: float) -> float:
    if nominal == 0:
        return 0.0
    return (actual - nominal) / nominal * 1_000_000.0


def run_openocd_common(openocd: str, scripts: str, adapter_speed: int, command: str, timeout: float) -> dict[str, object]:
    cmd = [
        openocd,
        "-s",
        scripts,
        "-f",
        "interface/cmsis-dap.cfg",
        "-c",
        f"cmsis-dap backend usb_bulk; transport select swd; adapter speed {adapter_speed}",
        "-f",
        "target/stm32h7x.cfg",
        "-c",
        command,
    ]
    cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    return {
        "returncode": cp.returncode,
        "stdout_tail": "\n".join(cp.stdout.splitlines()[-24:]),
        "stderr_tail": "\n".join(cp.stderr.splitlines()[-24:]),
        "command": cmd,
    }


def run_openocd_prepare(
    openocd: str,
    scripts: str,
    symbols: dict[str, int],
    prescaler: int,
    bytes_per_service: int,
    boot_ms: int,
    adapter_speed: int,
    timeout: float,
) -> dict[str, object]:
    enable = symbols["hbtest_swo_stream_enable"]
    count = symbols["hbtest_swo_stream_bytes_per_service"]
    uart = symbols["hbtest_uart_stream_enable"]
    command = (
        "init; reset run; "
        f"sleep {boot_ms}; "
        f"mww 0x{enable:08X} 0; "
        f"mww 0x{uart:08X} 0; "
        f"mww 0x{count:08X} 0x{bytes_per_service:X}; "
        f"mww 0x{SWO_LAR:08X} 0x{CORESIGHT_UNLOCK:08X}; "
        f"mww 0x{SWO_CODR:08X} 0x{prescaler:X}; "
        f"mww 0x{SWO_SPPR:08X} 0x2; "
        f"mww 0x{SWTF_LAR:08X} 0x{CORESIGHT_UNLOCK:08X}; "
        f"mww 0x{SWTF_CTRL:08X} 0x303; "
        "shutdown"
    )
    return run_openocd_common(openocd, scripts, adapter_speed, command, timeout)


def run_openocd_enable_stream(
    openocd: str,
    scripts: str,
    symbols: dict[str, int],
    active_ms: int,
    adapter_speed: int,
    timeout: float,
) -> dict[str, object]:
    enable = symbols["hbtest_swo_stream_enable"]
    command = (
        "init; "
        f"mww 0x{enable:08X} 1; "
        f"sleep {active_ms}; "
        f"mww 0x{enable:08X} 0; "
        "shutdown"
    )
    return run_openocd_common(openocd, scripts, adapter_speed, command, timeout)


def resolve_kingst_driver(driver: str) -> str:
    if driver != "auto":
        return driver
    cp = subprocess.run(["sigrok-cli", "--scan"], capture_output=True, text=True, timeout=10)
    text = (cp.stdout or "") + "\n" + (cp.stderr or "")
    match = re.search(r"(kingst-la2016:conn=[^\s]+)", text)
    if not match:
        raise RuntimeError("Kingst LA5016 not found by sigrok-cli --scan")
    return match.group(1)


def start_la_capture(args: argparse.Namespace, rate: int, capture_dir: Path) -> tuple[subprocess.Popen[str], Path, list[str]]:
    capture_dir.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    sr = capture_dir / f"swo_rate_{rate}_{stamp}.sr"
    cmd = [
        "sigrok-cli",
        "--driver",
        args.la_driver_resolved,
        "--config",
        f"samplerate={args.la_samplerate}",
        "--config",
        f"voltage_threshold={args.la_threshold}",
        "--config",
        f"captureratio={args.la_capture_ratio}",
        "--channels",
        args.la_channels,
        "--samples",
        str(args.la_samples),
        "--output-file",
        str(sr),
    ]
    if args.la_trigger:
        cmd.extend(["--triggers", args.la_trigger])
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    return proc, sr, cmd


def finish_la_capture(proc: subprocess.Popen[str], sr: Path, cmd: list[str], timeout: float) -> dict[str, object]:
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, stderr = proc.communicate()
        return {
            "sr": str(sr),
            "returncode": -1,
            "error": f"LA capture timed out after {timeout}s",
            "stdout_tail": stdout[-2000:],
            "stderr_tail": stderr[-2000:],
            "command": cmd,
        }
    meta = {
        "sr": str(sr),
        "returncode": proc.returncode,
        "exists": sr.exists(),
        "size": sr.stat().st_size if sr.exists() else 0,
        "stdout_tail": stdout[-2000:],
        "stderr_tail": stderr[-2000:],
        "command": cmd,
    }
    meta_path = sr.with_suffix(sr.suffix + ".json")
    meta_path.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    meta["metadata"] = str(meta_path)
    return meta


def convert_to_dsview(sr: Path) -> dict[str, object]:
    converter = Path(__file__).resolve().parent / "sr_to_dsview_fast.py"
    if not sr.exists() or not converter.exists():
        return {"converted": False}
    cp = subprocess.run([sys.executable, str(converter), str(sr), "--force"], capture_output=True, text=True)
    return {
        "converted": cp.returncode == 0,
        "dsl": str(sr.with_suffix(".dsl")),
        "returncode": cp.returncode,
        "stdout_tail": cp.stdout[-1000:],
        "stderr_tail": cp.stderr[-1000:],
    }


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Active-debug H750 SWO rate sweep through HBProbe plus LA waveform capture.")
    parser.add_argument("--rates", default="58594,115200,500000,1000000,2000000,3000000,4000000,5000000")
    parser.add_argument("--elf", default="code/h750tb/build/h750tb.elf")
    parser.add_argument("--nm")
    parser.add_argument("--openocd")
    parser.add_argument("--openocd-scripts")
    parser.add_argument("--adapter-speed", type=int, default=1000)
    parser.add_argument("--boot-ms", type=int, default=1200)
    parser.add_argument("--bytes-per-service", type=int, default=4096)
    parser.add_argument("--buffer-budget-bytes", type=int, default=48000)
    parser.add_argument("--min-active-ms", type=int, default=80)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--drain-seconds", type=float, default=0.8)
    parser.add_argument("--chunk-size", type=int, default=508)
    parser.add_argument("--out", default="skill/swo_active_debug_sweep_results.json")
    parser.add_argument("--capture-dir", default="capture/h750_swo")
    parser.add_argument("--la-driver", default="auto")
    parser.add_argument("--la-channels", default="CH8,CH9,CH10,CH11")
    parser.add_argument("--la-trigger", default="CH10=r")
    parser.add_argument("--la-threshold", default="0.9-0.9")
    parser.add_argument("--la-samplerate", default="100MHz")
    parser.add_argument("--la-samples", type=int, default=10_000_000)
    parser.add_argument("--la-capture-ratio", type=int, default=1)
    parser.add_argument("--la-arm-delay", type=float, default=0.4)
    parser.add_argument("--la-timeout", type=float, default=12.0)
    parser.add_argument("--max-match-error-percent", type=float, default=2.0,
                        help="Maximum absolute P4-vs-H750 baud mismatch for UART framing.")
    parser.add_argument("--max-h750-request-error-percent", type=float, default=3.0,
                        help="Maximum absolute H750 actual-vs-request error for nominal rate selection.")
    parser.add_argument("--swo-rx-backend", choices=("uart", "dma"), default="uart",
                        help="P4 SWO receive backend: legacy UART driver or UHCI DMA RX.")
    parser.add_argument("--no-la", action="store_true")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    elf = Path(args.elf)
    nm = resolve_nm(args.nm)
    openocd = resolve_openocd(args.openocd)
    scripts = resolve_openocd_scripts(openocd, args.openocd_scripts)
    symbols = parse_symbols(elf, nm)
    capture_dir = Path(args.capture_dir)
    if not args.no_la:
        args.la_driver_resolved = resolve_kingst_driver(args.la_driver)
    else:
        args.la_driver_resolved = None
    swo_backend = SWO_RX_BACKEND_UHCI_DMA if args.swo_rx_backend == "dma" else SWO_RX_BACKEND_UART

    results = []
    for rate_text in args.rates.split(","):
        requested_rate = int(rate_text.strip())
        prescaler, actual_rate = prescaler_for_rate(requested_rate)
        active_ms = active_ms_for_rate(actual_rate, args.buffer_budget_bytes, args.min_active_ms)
        print(f"rate={requested_rate} actual={actual_rate:.1f} active_ms={active_ms}", flush=True)

        prepare = run_openocd_prepare(
            openocd=openocd,
            scripts=scripts,
            symbols=symbols,
            prescaler=prescaler,
            bytes_per_service=args.bytes_per_service,
            boot_ms=args.boot_ms,
            adapter_speed=args.adapter_speed,
            timeout=max(10.0, args.boot_ms / 1000.0 + 8.0),
        )
        if prepare["returncode"] != 0:
            print(f"OpenOCD prepare failed at {requested_rate}: {prepare['stderr_tail']}", flush=True)

        p4_start_debug = start_p4_swo_capture(round(actual_rate), swo_backend, args.timeout_ms)
        p4_start_baud = int(p4_start_debug.get("uart_actual_baud", 0)) if isinstance(p4_start_debug, dict) else 0
        h750_request_error_ppm = ppm(actual_rate, requested_rate)
        p4_match_error_ppm = ppm(p4_start_baud, actual_rate) if p4_start_baud else 1_000_000.0

        la_proc = None
        la_sr = None
        la_cmd = None
        if not args.no_la:
            la_proc, la_sr, la_cmd = start_la_capture(args, requested_rate, capture_dir)
            time.sleep(args.la_arm_delay)

        enable = run_openocd_enable_stream(
            openocd=openocd,
            scripts=scripts,
            symbols=symbols,
            active_ms=active_ms,
            adapter_speed=args.adapter_speed,
            timeout=max(10.0, active_ms / 1000.0 + 8.0),
        )
        if enable["returncode"] != 0:
            print(f"OpenOCD enable failed at {requested_rate}: {enable['stderr_tail']}", flush=True)

        p4 = read_and_stop_p4_swo(args.timeout_ms, args.drain_seconds, args.chunk_size)

        la = None
        if la_proc is not None and la_sr is not None and la_cmd is not None:
            la = finish_la_capture(la_proc, la_sr, la_cmd, args.la_timeout)
            if la.get("exists"):
                la["dsview"] = convert_to_dsview(la_sr)

        p4_debug = p4.get("debug", {})
        overflow = 0
        dma_dropped = 0
        if isinstance(p4_debug, dict):
            overflow = int(p4_debug.get("uart_buffer_full_events", 0)) + int(p4_debug.get("uart_fifo_ovf_events", 0))
            dma_dropped = int(p4_debug.get("uhci_ring_dropped", 0))
        h750_request_error_percent = abs(h750_request_error_ppm) / 10_000.0
        p4_match_error_percent = abs(p4_match_error_ppm) / 10_000.0
        baud_compatible = (
            h750_request_error_percent <= args.max_h750_request_error_percent and
            p4_match_error_percent <= args.max_match_error_percent
        )
        measured = {
            "requested_baud": requested_rate,
            "h750_actual_baud": actual_rate,
            "p4_requested_baud": round(actual_rate),
            "p4_requested_backend": args.swo_rx_backend,
            "p4_actual_baud_start": p4_start_baud,
            "h750_request_error_ppm": h750_request_error_ppm,
            "p4_match_error_ppm": p4_match_error_ppm,
            "h750_request_error_percent": h750_request_error_percent,
            "p4_match_error_percent": p4_match_error_percent,
            "baud_compatible": baud_compatible,
            "prescaler": prescaler,
            "active_ms": active_ms,
            "active_seconds": active_ms / 1000.0,
            "raw_mb_s": float(p4["bytes"]) / (active_ms / 1000.0) / 1_000_000,
            "stable_pass": (baud_compatible and prepare["returncode"] == 0 and enable["returncode"] == 0 and
                            int(p4["bytes"]) > 0 and overflow == 0 and dma_dropped == 0),
            "p4_start_debug": p4_start_debug,
            "p4": p4,
            "openocd_prepare": prepare,
            "openocd_enable": enable,
            "la": la,
        }
        print(json.dumps({
            "baud": requested_rate,
            "h750_actual": actual_rate,
            "p4_actual": p4_start_baud,
            "match_error_percent": p4_match_error_percent,
            "bytes": p4["bytes"],
            "raw_mb_s": measured["raw_mb_s"],
            "overflow": overflow,
            "dma_dropped": dma_dropped,
            "baud_compatible": baud_compatible,
            "stable_pass": measured["stable_pass"],
            "la_sr": la.get("sr") if isinstance(la, dict) else None,
        }, ensure_ascii=False), flush=True)
        results.append(measured)

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps({
        "timestamp": datetime.now().isoformat(),
        "max_match_error_percent": args.max_match_error_percent,
        "max_h750_request_error_percent": args.max_h750_request_error_percent,
        "symbols": symbols,
        "results": results,
    }, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"wrote {out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
