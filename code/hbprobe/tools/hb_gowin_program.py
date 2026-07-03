#!/usr/bin/env python3
"""HBProbe Gowin product image transfer and FPGA programming tool."""

import argparse
import binascii
import json
import os
import struct
import sys
import time

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None


VID = 0x0D28
PID = 0x0205
INTERFACE_DAP = 2
EP_OUT = 0x01
EP_IN = 0x81

CMD = 0x90
VERSION = 1
MAX_PACKET_BYTES = 4096
DATA_HEADER_BYTES = 12
DEFAULT_CHUNK_BYTES = MAX_PACKET_BYTES - DATA_HEADER_BYTES

OP_BEGIN = 1
OP_DATA = 2
OP_END = 3
OP_STATUS = 4
OP_CLEAR = 5
OP_PROGRAM_SRAM = 6
OP_PROGRAM_FLASH = 7

TARGETS = {
    "sram": 1,
    "flash": 2,
}

STATUS_FMT = "<IHH" + ("I" * 39)
STATUS_SIZE = struct.calcsize(STATUS_FMT)
STATUS_MAGIC = 0x47575047

STATES = {
    0: "idle",
    1: "receiving",
    2: "ready",
    3: "error",
    4: "programming",
    5: "programmed",
}

STATUS_BITS = {
    1 << 0: "bad_command",
    1 << 1: "bad_version",
    1 << 2: "bad_length",
    1 << 3: "bad_target",
    1 << 4: "alloc_fail",
    1 << 5: "bad_state",
    1 << 6: "sequence",
    1 << 7: "offset",
    1 << 8: "overflow",
    1 << 9: "size_mismatch",
    1 << 10: "crc_mismatch",
    1 << 11: "response_too_small",
    1 << 12: "unsupported",
    1 << 13: "jtag_fail",
    1 << 14: "image_format",
    1 << 15: "id_mismatch",
    1 << 16: "fpga_status",
    1 << 17: "usercode_mismatch",
    1 << 18: "busy",
    1 << 19: "task_fail",
    1 << 20: "verify_mismatch",
}


def find_device(claim=True):
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise SystemExit(f"device {VID:04x}:{PID:04x} not found")

    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass

    if claim and os.name != "nt":
        try:
            if dev.is_kernel_driver_active(INTERFACE_DAP):
                dev.detach_kernel_driver(INTERFACE_DAP)
        except (NotImplementedError, usb.core.USBError):
            pass
        usb.util.claim_interface(dev, INTERFACE_DAP)
    return dev


def decode_status(raw):
    if len(raw) < 2 + STATUS_SIZE:
        raise RuntimeError(f"short response: {len(raw)} bytes")
    if raw[0] != CMD:
        raise RuntimeError(f"bad response command 0x{raw[0]:02x}")

    values = struct.unpack(STATUS_FMT, raw[2:2 + STATUS_SIZE])
    keys = (
        "magic", "version", "state", "status", "target", "flags",
        "expected_size", "received_size", "expected_crc32", "running_crc32",
        "sequence", "last_error", "elapsed_us", "buffer_capacity",
        "psram_free_bytes", "psram_largest_free_block",
        "internal_free_bytes", "internal_largest_free_block",
        "program_stage", "jtag_clock_hz", "idcode", "fs_idcode",
        "status_initial", "status_after_preamble", "status_after_erase",
        "status_final", "usercode_expected", "usercode_read",
        "bitstream_bytes", "bitstream_bits", "program_elapsed_us",
        "parse_elapsed_us", "jtag_elapsed_us", "flash_payload_bytes",
        "flash_pages", "flash_current_page", "flash_current_word", "verify_words",
        "verify_current_word", "verify_mismatch_index",
        "verify_expected", "verify_actual",
    )
    status = dict(zip(keys, values))
    if status["magic"] != STATUS_MAGIC:
        raise RuntimeError(f"bad status magic 0x{status['magic']:08x}")
    status["op"] = raw[1]
    status["state_name"] = STATES.get(status["state"], f"unknown-{status['state']}")
    status["errors"] = [
        name for bit, name in STATUS_BITS.items() if (status["status"] & bit) != 0
    ]
    return status


def command(dev, packet, timeout_ms):
    written = dev.write(EP_OUT, packet, timeout=timeout_ms)
    if written != len(packet):
        raise RuntimeError(f"short USB write: {written}/{len(packet)}")
    return decode_status(bytes(dev.read(EP_IN, 512, timeout=timeout_ms)))


def require_ok(status, context):
    if status["status"] != 0 or status["state_name"] == "error":
        raise RuntimeError(f"{context} failed: {json.dumps(status, sort_keys=True)}")


def cmd_status(dev, timeout_ms):
    return command(dev, bytes([CMD, OP_STATUS, VERSION, 0]), timeout_ms)


def cmd_clear(dev, timeout_ms):
    return command(dev, bytes([CMD, OP_CLEAR, VERSION, 0]), timeout_ms)


def cmd_program_sram(dev, timeout_ms):
    return command(dev, bytes([CMD, OP_PROGRAM_SRAM, VERSION, 0]), timeout_ms)


def cmd_program_flash(dev, timeout_ms):
    return command(dev, bytes([CMD, OP_PROGRAM_FLASH, VERSION, 0]), timeout_ms)


def wait_program(dev, start_fn, name, timeout_ms, poll_ms, program_timeout_ms, progress):
    status = start_fn(dev, timeout_ms)
    require_ok(status, f"{name} start")
    if status["state_name"] not in ("programming", "programmed"):
        raise RuntimeError(f"unexpected program state: {json.dumps(status, sort_keys=True)}")

    deadline = time.monotonic() + (program_timeout_ms / 1000.0)
    while status["state_name"] == "programming":
        if time.monotonic() > deadline:
            raise TimeoutError(f"{name} timeout: {json.dumps(status, sort_keys=True)}")
        time.sleep(poll_ms / 1000.0)
        status = cmd_status(dev, timeout_ms)
        if progress:
            print(
                f"\rstage={status['program_stage']} "
                f"bits={status['bitstream_bits']} "
                f"page={status['flash_current_page']}/{status['flash_pages']} "
                f"word={status['flash_current_word']} "
                f"verify={status['verify_current_word']}/{status['verify_words']} "
                f"elapsed_us={status['elapsed_us']}",
                end="",
                file=sys.stderr,
            )

    if progress:
        print(file=sys.stderr)
    require_ok(status, name)
    if status["state_name"] != "programmed":
        raise RuntimeError(f"{name} did not finish programmed: {json.dumps(status, sort_keys=True)}")
    return status


def upload(dev, path, target, chunk_bytes, timeout_ms, progress):
    with open(path, "rb") as f:
        data = f.read()

    if not data:
        raise SystemExit("input image is empty")
    if chunk_bytes <= 0 or chunk_bytes > DEFAULT_CHUNK_BYTES:
        raise SystemExit(f"chunk size must be 1..{DEFAULT_CHUNK_BYTES}")

    crc32 = binascii.crc32(data) & 0xFFFFFFFF
    begin = bytearray([CMD, OP_BEGIN, VERSION, TARGETS[target]])
    begin += struct.pack("<III", 0, len(data), crc32)

    require_ok(cmd_clear(dev, timeout_ms), "clear")
    status = command(dev, bytes(begin), timeout_ms)
    require_ok(status, "begin")

    start = time.perf_counter()
    offset = 0
    sequence = 0
    while offset < len(data):
        chunk = data[offset:offset + chunk_bytes]
        packet = bytearray([CMD, OP_DATA, VERSION, 0])
        packet += struct.pack("<II", sequence, offset)
        packet += chunk
        status = command(dev, bytes(packet), timeout_ms)
        require_ok(status, f"data sequence {sequence}")
        if status["received_size"] != offset + len(chunk):
            raise RuntimeError(
                f"device received_size mismatch after sequence {sequence}: "
                f"{status['received_size']} != {offset + len(chunk)}"
            )
        offset += len(chunk)
        sequence += 1
        if progress:
            percent = (offset * 100.0) / len(data)
            print(f"\r{offset}/{len(data)} bytes ({percent:5.1f}%)", end="", file=sys.stderr)

    if progress:
        print(file=sys.stderr)

    status = command(dev, bytes([CMD, OP_END, VERSION, 0]), timeout_ms)
    require_ok(status, "end")
    if status["state_name"] != "ready":
        raise RuntimeError(f"image not ready after END: {json.dumps(status, sort_keys=True)}")
    if status["received_size"] != len(data) or status["running_crc32"] != crc32:
        raise RuntimeError(f"final validation mismatch: {json.dumps(status, sort_keys=True)}")

    elapsed = max(time.perf_counter() - start, 1e-9)
    status["host_file"] = path
    status["host_crc32"] = crc32
    status["host_bytes_per_sec"] = int(len(data) / elapsed)
    return status


def main():
    parser = argparse.ArgumentParser(
        description="Upload Gowin .fs/.bin images to HBProbe product firmware."
    )
    parser.add_argument("--timeout-ms", type=int, default=2000)
    sub = parser.add_subparsers(dest="cmd", required=True)

    upload_parser = sub.add_parser("upload")
    upload_parser.add_argument("image")
    upload_parser.add_argument("--target", choices=sorted(TARGETS), required=True)
    upload_parser.add_argument("--chunk-bytes", type=int, default=DEFAULT_CHUNK_BYTES)
    upload_parser.add_argument("--no-progress", action="store_true")

    program_parser = sub.add_parser("program-sram")
    program_parser.add_argument("--poll-ms", type=int, default=100)
    program_parser.add_argument("--program-timeout-ms", type=int, default=30000)
    program_parser.add_argument("--no-progress", action="store_true")

    flash_parser = sub.add_parser("program-flash")
    flash_parser.add_argument("--poll-ms", type=int, default=500)
    flash_parser.add_argument("--program-timeout-ms", type=int, default=180000)
    flash_parser.add_argument("--no-progress", action="store_true")

    sub.add_parser("status")
    sub.add_parser("clear")

    args = parser.parse_args()
    dev = find_device()
    try:
        if args.cmd == "upload":
            result = upload(dev, args.image, args.target, args.chunk_bytes,
                            args.timeout_ms, not args.no_progress)
        elif args.cmd == "program-sram":
            result = wait_program(dev, cmd_program_sram, "program-sram",
                                  args.timeout_ms, args.poll_ms,
                                  args.program_timeout_ms, not args.no_progress)
        elif args.cmd == "program-flash":
            result = wait_program(dev, cmd_program_flash, "program-flash",
                                  args.timeout_ms, args.poll_ms,
                                  args.program_timeout_ms, not args.no_progress)
        elif args.cmd == "status":
            result = cmd_status(dev, args.timeout_ms)
        elif args.cmd == "clear":
            result = cmd_clear(dev, args.timeout_ms)
        else:
            raise AssertionError(args.cmd)
        print(json.dumps(result, indent=2, sort_keys=True))
    finally:
        if os.name != "nt":
            try:
                usb.util.release_interface(dev, INTERFACE_DAP)
            except usb.core.USBError:
                pass


if __name__ == "__main__":
    main()
