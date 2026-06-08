#!/usr/bin/env python3
import argparse
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
PROJECT_DIR = ROOT / "code" / "hbprobe"
IDF_EXPORT = Path(r"G:\esp32-s3\esp-idf\export.bat")


def run_idf(args):
    cmd = f"call {IDF_EXPORT} >nul && idf.py {' '.join(args)}"
    subprocess.run(["cmd", "/c", cmd], cwd=PROJECT_DIR, check=True)


def main():
    parser = argparse.ArgumentParser(description="Build and flash HBProbe ESP32-P4 firmware.")
    parser.add_argument("-p", "--port", default="COM23", help="ESP32-P4 ROM serial port.")
    parser.add_argument("--no-build", action="store_true", help="Flash the existing build output.")
    args = parser.parse_args()

    if args.no_build:
        run_idf(["-p", args.port, "flash"])
    else:
        run_idf(["-p", args.port, "flash"])


if __name__ == "__main__":
    main()
