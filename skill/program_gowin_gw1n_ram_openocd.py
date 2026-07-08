#!/usr/bin/env python3
"""Program a Gowin GW1N SRAM bitstream through HBProbe/OpenOCD.

Default usage:
    python skill/program_gowin_gw1n_ram_openocd.py path/to/design.fs

The script uses the HBProbe CMSIS-DAP v2 USB bulk interface and OpenOCD's
Gowin PLD driver. It loads .fs/.bin images into FPGA SRAM; it does not program
external flash.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from typing import Iterable


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_VID = 0x0D28
DEFAULT_PID = 0x0205


def is_windows() -> bool:
    return os.name == "nt"


def exe_name() -> str:
    return "openocd.exe" if is_windows() else "openocd"


def existing_file(path: str | Path, label: str) -> Path:
    resolved = Path(path).expanduser().resolve()
    if not resolved.is_file():
        raise SystemExit(f"{label} not found: {resolved}")
    return resolved


def existing_dir(path: str | Path, label: str) -> Path:
    resolved = Path(path).expanduser().resolve()
    if not resolved.is_dir():
        raise SystemExit(f"{label} not found: {resolved}")
    return resolved


def candidates_from_env(name: str) -> Iterable[Path]:
    value = os.environ.get(name)
    if value:
        yield Path(value)


def resolve_openocd(explicit: str | None) -> Path:
    candidates: list[Path] = []
    if explicit:
        candidates.append(Path(explicit))
    candidates.extend(candidates_from_env("OPENOCD"))
    candidates.extend(
        [
            ROOT.parent / "openocd-hb" / "install" / "bin" / exe_name(),
            Path(r"D:\hbpn\openocd-hb\install\bin\openocd.exe"),
        ]
    )

    found = shutil.which("openocd")
    if found:
        candidates.append(Path(found))

    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()

    raise SystemExit("openocd not found; pass --openocd or set OPENOCD")


def scripts_have_gowin_cfg(path: Path) -> bool:
    return (path / "fpga" / "gowin_gw1n.cfg").is_file()


def resolve_scripts(explicit: str | None, openocd: Path) -> Path:
    candidates: list[Path] = []
    if explicit:
        candidates.append(Path(explicit))
    candidates.extend(candidates_from_env("OPENOCD_SCRIPTS"))
    candidates.extend(
        [
            openocd.parent.parent / "share" / "openocd" / "scripts",
            openocd.parent.parent / "openocd" / "scripts",
            openocd.parent.parent / "tcl",
            ROOT.parent / "openocd-hb" / "install" / "share" / "openocd" / "scripts",
            ROOT.parent / "openocd-hb" / "tcl",
            Path(r"D:\hbpn\openocd-hb\install\share\openocd\scripts"),
        ]
    )

    for candidate in candidates:
        if candidate.is_dir() and scripts_have_gowin_cfg(candidate):
            return candidate.resolve()

    raise SystemExit("OpenOCD scripts not found; pass --scripts or set OPENOCD_SCRIPTS")


def tcl_brace_path(path: Path) -> str:
    text = str(path.resolve()).replace("\\", "/")
    if "{" in text or "}" in text:
        raise SystemExit(f"path contains braces and cannot be Tcl-brace quoted: {text}")
    return "{" + text + "}"


def parse_int(text: str) -> int:
    return int(text, 0)


def build_openocd_command(args: argparse.Namespace, ram_file: Path, openocd: Path, scripts: Path) -> list[str]:
    vid_pid = f"cmsis-dap vid_pid 0x{args.vid:04x} 0x{args.pid:04x}"
    return [
        str(openocd),
        "-s",
        str(scripts),
        "-c",
        "adapter driver cmsis-dap",
        "-c",
        "cmsis-dap backend usb_bulk",
        "-c",
        vid_pid,
        "-c",
        "transport select jtag",
        "-f",
        "fpga/gowin_gw1n.cfg",
        "-c",
        f"adapter speed {args.adapter_khz}",
        "-c",
        "init",
        "-c",
        "scan_chain",
        "-c",
        f"gowin read_status {args.pld}",
        "-c",
        f"pld load {args.pld} {tcl_brace_path(ram_file)}",
        "-c",
        f"gowin read_status {args.pld}",
        "-c",
        f"gowin read_user {args.pld}",
        "-c",
        "shutdown",
    ]


def run_streamed(cmd: list[str], timeout_s: float) -> tuple[int, str]:
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )

    lines: list[str] = []
    try:
        assert proc.stdout is not None
        for line in proc.stdout:
            print(line, end="")
            lines.append(line)
        return proc.wait(timeout=timeout_s), "".join(lines)
    except subprocess.TimeoutExpired:
        proc.kill()
        output = "".join(lines)
        raise SystemExit(f"OpenOCD timed out after {timeout_s:g}s\n{output}") from None


def validate_output(returncode: int, output: str, pld: str) -> None:
    if returncode != 0:
        raise SystemExit(f"OpenOCD failed with exit code {returncode}")
    if re.search(r"(?m)^Error:", output) or "failed loading file" in output:
        raise SystemExit("OpenOCD reported an error during RAM configuration")
    if not re.search(rf"loaded file .+ to pld device {re.escape(pld)}", output):
        raise SystemExit("OpenOCD output did not confirm a successful pld load")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Load a Gowin GW1N .fs/.bin image into SRAM through HBProbe/OpenOCD."
    )
    parser.add_argument("ram_file", help="Gowin SRAM image, .fs or .bin")
    parser.add_argument("--adapter-khz", type=parse_int, default=1000)
    parser.add_argument("--openocd", help="Path to openocd executable")
    parser.add_argument("--scripts", help="Path to OpenOCD scripts directory")
    parser.add_argument("--vid", type=parse_int, default=DEFAULT_VID)
    parser.add_argument("--pid", type=parse_int, default=DEFAULT_PID)
    parser.add_argument("--pld", default="gw1n.pld")
    parser.add_argument("--timeout-s", type=float, default=120.0)
    parser.add_argument("--print-command", action="store_true")
    args = parser.parse_args(argv)

    ram_file = existing_file(args.ram_file, "RAM bitstream")
    if ram_file.suffix.lower() not in (".fs", ".bin"):
        raise SystemExit(f"RAM bitstream must be a Gowin .fs or .bin file: {ram_file}")

    openocd = resolve_openocd(args.openocd)
    scripts = resolve_scripts(args.scripts, openocd)

    print(f"openocd={openocd}")
    print(f"scripts={scripts}")
    print(f"ram_file={ram_file}")
    print(f"adapter_khz={args.adapter_khz}")

    cmd = build_openocd_command(args, ram_file, openocd, scripts)
    if args.print_command:
        print("command=" + " ".join(cmd))

    returncode, output = run_streamed(cmd, args.timeout_s)
    validate_output(returncode, output, args.pld)
    print("Gowin RAM configuration complete.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
