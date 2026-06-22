#!/usr/bin/env python3
import argparse
import subprocess
from pathlib import Path


PROJECT_DIR = Path(__file__).resolve().parent
IDF_EXPORT = Path(r"G:\esp32-s3\esp-idf\export.bat")


def run_idf(args):
    cmd = f"call {IDF_EXPORT} >nul && idf.py {' '.join(args)}"
    subprocess.run(["cmd", "/c", cmd], cwd=PROJECT_DIR, check=True)


def main():
    parser = argparse.ArgumentParser(
        description="Build and flash ESP32-P4 LA encoder pair-word benchmark."
    )
    parser.add_argument("-p", "--port", default="COM23", help="ESP32-P4 ROM serial port.")
    parser.add_argument("--build-only", action="store_true", help="Build without flashing.")
    parser.add_argument("--monitor", action="store_true", help="Open monitor after flashing.")
    args = parser.parse_args()

    if args.build_only:
        run_idf(["build"])
    elif args.monitor:
        run_idf(["-p", args.port, "flash", "monitor"])
    else:
        run_idf(["-p", args.port, "flash"])


if __name__ == "__main__":
    main()
