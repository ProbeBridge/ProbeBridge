#!/usr/bin/env python3
from __future__ import annotations

import argparse
import ctypes
import json
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
VID_PID = "VID_0D28&PID_0205"
INTERFACES = {
    "dap": ("MI_02", "{CDB3B5AD-293B-4663-AA36-1AAE46463776}"),
    "bridge": ("MI_03", "{B9E3995D-84A2-4A5C-8C4D-1D4B8F5F0A31}"),
    "la": ("MI_04", "{6A3F0F4D-5B72-45E1-9D5A-7B86E2D0C451}"),
}


def present_instance_id(mi: str) -> str:
    pattern = f"USB\\{VID_PID}&{mi}*"
    cmd = [
        "powershell",
        "-NoProfile",
        "-Command",
        (
            "Get-PnpDevice -PresentOnly | "
            f"Where-Object {{ $_.InstanceId -like '{pattern}' }} | "
            "Select-Object -First 1 -ExpandProperty InstanceId"
        ),
    ]
    cp = subprocess.run(cmd, text=True, capture_output=True, timeout=10)
    if cp.returncode != 0:
        raise RuntimeError(cp.stderr.strip())
    instance_id = cp.stdout.strip()
    if not instance_id:
        raise RuntimeError(f"present device not found for {mi}")
    return instance_id


def interface_path(mi: str, guid: str) -> str:
    instance_id = present_instance_id(mi)
    return "\\\\?\\" + instance_id.replace("\\", "#").lower() + "#" + guid.lower()


def create_file(path: str):
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    create_file_w = kernel32.CreateFileW
    create_file_w.argtypes = [
        wintypes.LPCWSTR,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.LPVOID,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.HANDLE,
    ]
    create_file_w.restype = wintypes.HANDLE
    handle = create_file_w(
        path,
        0x80000000 | 0x40000000,
        0x00000001 | 0x00000002,
        None,
        3,
        0x00000080,
        None,
    )
    invalid = ctypes.c_void_p(-1).value
    err = ctypes.get_last_error()
    if handle == invalid:
        raise OSError(err, f"CreateFile failed for {path}")
    return kernel32, handle


def child_main(name: str, seconds: float) -> int:
    mi, guid = INTERFACES[name]
    path = interface_path(mi, guid)
    kernel32, handle = create_file(path)
    try:
        print(json.dumps({"name": name, "mi": mi, "path": path, "opened": True}), flush=True)
        time.sleep(seconds)
    finally:
        kernel32.CloseHandle(handle)
    return 0


def parent_main(seconds: float, output: str) -> int:
    procs = []
    for name in INTERFACES:
        cmd = [sys.executable, str(Path(__file__).resolve()), "--child", name, "--seconds", str(seconds)]
        procs.append((name, subprocess.Popen(cmd, cwd=ROOT, text=True,
                                             stdout=subprocess.PIPE,
                                             stderr=subprocess.PIPE)))

    results = []
    rc = 0
    for name, proc in procs:
        stdout, stderr = proc.communicate(timeout=seconds + 10)
        item = {
            "name": name,
            "returncode": proc.returncode,
            "stdout": stdout.strip(),
            "stderr": stderr.strip(),
        }
        if proc.returncode != 0:
            rc = proc.returncode
        results.append(item)
        print(f"{name}: rc={proc.returncode}")
        if stdout:
            print(stdout.strip())
        if stderr:
            print(stderr.strip(), file=sys.stderr)

    output_path = Path(output)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(f"wrote {output_path}")
    return rc


def main() -> int:
    parser = argparse.ArgumentParser(description="Open HBProbe DAP, bridge, and LA WinUSB interfaces concurrently.")
    parser.add_argument("--seconds", type=float, default=3.0)
    parser.add_argument("--child", choices=tuple(INTERFACES))
    parser.add_argument("-o", "--output", default=str(ROOT / "skill" / "hbprobe_winusb_open_results.json"))
    args = parser.parse_args()

    if args.child:
        return child_main(args.child, args.seconds)
    return parent_main(args.seconds, args.output)


if __name__ == "__main__":
    raise SystemExit(main())
