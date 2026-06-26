#!/usr/bin/env python3
"""Convert a successful gearbox simulation VCD into DSView .dsl.

Pipeline:

    VCD --sigrok-cli--> SRZIP .sr --skill/sr_to_dsview_fast.py--> DSView .dsl

Example:

    python fpga/gw1nz_1_test/tools/vcd_to_dsl.py ^
      fpga/gw1nz_1_test/sim/gearbox_tb.vcd

Output defaults to:

    fpga/gw1nz_1_test/wave/<input-stem>.sr
    fpga/gw1nz_1_test/wave/<input-stem>.dsl
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path


PROJECT_DIR = Path(__file__).resolve().parents[1]
WORKSPACE_DIR = PROJECT_DIR.parents[1]
DEFAULT_WAVE_DIR = PROJECT_DIR / "wave"
DEFAULT_CONVERTER = WORKSPACE_DIR / "skill" / "sr_to_dsview_fast.py"


def find_sigrok_cli(explicit: str | None) -> str:
    if explicit:
        return explicit

    found = shutil.which("sigrok-cli")
    if found:
        return found

    default_windows = Path(r"C:\Program Files\sigrok\sigrok-cli\sigrok-cli.exe")
    if default_windows.exists():
        return str(default_windows)

    raise FileNotFoundError("sigrok-cli not found in PATH or the default Windows install path")


def run(cmd: list[str]) -> None:
    print("+ " + " ".join(f'"{x}"' if " " in x else x for x in cmd))
    subprocess.run(cmd, check=True)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vcd", type=Path, help="successful simulation VCD waveform")
    parser.add_argument("-o", "--output-dir", type=Path, default=DEFAULT_WAVE_DIR)
    parser.add_argument("--stem", help="output file stem; defaults to input VCD stem")
    parser.add_argument("--sigrok-cli", help="path to sigrok-cli")
    parser.add_argument("--converter", type=Path, default=DEFAULT_CONVERTER)
    parser.add_argument("--numchannels", type=int, default=64, help="maximum VCD signals imported by sigrok")
    parser.add_argument(
        "--samplerate",
        type=int,
        default=0,
        help="override VCD samplerate in Hz; 0 lets sigrok infer it from the VCD timescale",
    )
    parser.add_argument(
        "--downsample",
        type=int,
        default=1,
        help="sigrok VCD downsample factor; useful when timescale creates too many samples",
    )
    parser.add_argument(
        "--compress",
        type=int,
        default=0,
        help="sigrok VCD idle compression threshold in timescale ticks",
    )
    parser.add_argument("--force", action="store_true", help="overwrite existing .sr/.dsl outputs")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    vcd = args.vcd.resolve()
    if not vcd.exists():
        raise FileNotFoundError(vcd)
    if vcd.suffix.lower() != ".vcd":
        raise ValueError(f"expected a .vcd input, got {vcd}")

    converter = args.converter.resolve()
    if not converter.exists():
        raise FileNotFoundError(converter)

    out_dir = args.output_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    stem = args.stem or vcd.stem
    sr_path = out_dir / f"{stem}.sr"
    dsl_path = out_dir / f"{stem}.dsl"

    if not args.force:
        for path in (sr_path, dsl_path):
            if path.exists():
                raise FileExistsError(f"{path} already exists; pass --force to overwrite")

    sigrok_cli = find_sigrok_cli(args.sigrok_cli)
    input_opts = [
        f"numchannels={args.numchannels}",
        f"downsample={args.downsample}",
        f"compress={args.compress}",
    ]
    if args.samplerate:
        input_opts.append(f"samplerate_overwrite={args.samplerate}")
    input_format = "vcd:" + ":".join(input_opts)

    run([
        sigrok_cli,
        "-i",
        str(vcd),
        "-I",
        input_format,
        "-o",
        str(sr_path),
        "-O",
        "srzip",
    ])

    run([
        sys.executable,
        str(converter),
        str(sr_path),
        "-o",
        str(dsl_path),
        "--force",
    ])

    print(f"sr:  {sr_path}")
    print(f"dsl: {dsl_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

