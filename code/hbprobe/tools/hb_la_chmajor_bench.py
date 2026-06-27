#!/usr/bin/env python3
"""Standalone channel-major encoder and OSPI RX bandwidth bench.

This tool intentionally does not import hbprobe_bulk.py. It talks only to the
isolated hb_la_chmajor_bench device path.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from typing import Any

import usb.core


VID = 0x0D28
PID = 0x0205
CTRL_OUT = 0x40
CTRL_IN = 0xC0

REQ_CONFIG = 0x80
REQ_START = 0x81
REQ_STATUS = 0x82
REQ_CLEAR = 0x83

INFO_MAGIC = 0x43484D42
INFO_FMT = "<IHH" + ("I" * 45) + ("Q" * 4)
INFO_KEYS = (
    "magic", "version", "state", "mode", "flags", "last_error",
    "block_bytes", "channel_count", "words_per_channel", "iterations",
    "completed_iterations", "pattern", "spi_clock_hz", "spi_chunk_bytes",
    "spi_queue_depth", "spi_result_flags", "spi_misc_reg", "spi_ctrl_reg",
    "spi_user_reg", "spi_user1_reg", "spi_user2_reg", "spi_ms_dlen_reg",
    "spi_cmd_bits", "spi_addr_bits", "spi_dummy_bits",
    "spi_sentinel_unchanged", "worker_count", "raw_ring_depth",
    "raw_ring_high_watermark", "raw_ring_overflow",
    "ospi_completed_iterations", "ospi_min_us", "ospi_avg_us",
    "ospi_max_us", "dma2d_write_count", "dma2d_write_avg_us",
    "dma2d_write_max_us", "total_avg_us", "total_max_us",
    "output_bytes_per_block",
    "raw_fallback_channels", "rle_channels", "checksum", "encode_min_us",
    "encode_avg_us", "encode_max_us",
    "fill_us", "mbps_x1000",
    "input_bytes", "output_bytes", "elapsed_us", "encode_total_us",
)

MODE_ENCODER = 1
MODE_OSPI_RX = 2
MODE_OSPI_ENCODER = 3
FLAG_SPI_DDR = 1 << 0
FLAG_SPI_OCTAL = 1 << 1
FLAG_SPI_DTR_HALF_BITLEN = 1 << 2


def find_device() -> Any:
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        raise RuntimeError(f"HBProbe device not found: {VID:04x}:{PID:04x}")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    return dev


def ctrl_config(dev: Any, selector: int, value: int, timeout_ms: int) -> None:
    if value < 0 or value >= (1 << 28):
        raise ValueError(f"config value out of 28-bit range: {value}")
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_CONFIG, w_value, w_index, None,
                      timeout_ms)


def ctrl_start(dev: Any, mode: int, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_START, mode & 0xFFFF, 0, None,
                      timeout_ms)


def ctrl_status(dev: Any, timeout_ms: int) -> dict[str, Any]:
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_STATUS, 0, 0,
                                  struct.calcsize(INFO_FMT), timeout_ms))
    if len(raw) != struct.calcsize(INFO_FMT):
        raise RuntimeError(f"short status: {len(raw)} bytes")
    values = struct.unpack(INFO_FMT, raw)
    info = dict(zip(INFO_KEYS, values))
    if info["magic"] != INFO_MAGIC:
        raise RuntimeError(f"bad chmajor magic: 0x{info['magic']:08x}")
    info["mbps"] = info["mbps_x1000"] / 1000.0
    info["last_error_hex"] = f"0x{info['last_error']:08x}"
    info["spi_result_flags_hex"] = f"0x{info['spi_result_flags']:08x}"
    info["spi_misc_reg_hex"] = f"0x{info['spi_misc_reg']:08x}"
    info["spi_ctrl_reg_hex"] = f"0x{info['spi_ctrl_reg']:08x}"
    info["spi_user_reg_hex"] = f"0x{info['spi_user_reg']:08x}"
    info["spi_user1_reg_hex"] = f"0x{info['spi_user1_reg']:08x}"
    info["spi_user2_reg_hex"] = f"0x{info['spi_user2_reg']:08x}"
    info["spi_ms_dlen_reg_hex"] = f"0x{info['spi_ms_dlen_reg']:08x}"
    return info


def ctrl_clear(dev: Any, timeout_ms: int) -> None:
    dev.ctrl_transfer(CTRL_OUT, REQ_CLEAR, 0, 0, None, timeout_ms)


def configure_common(dev: Any, args: argparse.Namespace) -> None:
    ctrl_config(dev, 1, args.iterations, args.timeout_ms)
    ctrl_config(dev, 2, args.block_bytes, args.timeout_ms)
    ctrl_config(dev, 3, args.channels, args.timeout_ms)
    ctrl_config(dev, 4, args.pattern, args.timeout_ms)


def run_encoder(args: argparse.Namespace) -> dict[str, Any]:
    dev = find_device()
    ctrl_clear(dev, args.timeout_ms)
    configure_common(dev, args)
    ctrl_start(dev, MODE_ENCODER, args.timeout_ms)
    return ctrl_status(dev, args.timeout_ms)


def run_ospi_rx(args: argparse.Namespace) -> dict[str, Any]:
    dev = find_device()
    ctrl_clear(dev, args.timeout_ms)
    configure_common(dev, args)
    flags = 0
    if not args.sdr:
        flags |= FLAG_SPI_DDR
    if not args.single:
        flags |= FLAG_SPI_OCTAL
    if not args.sdr and (args.dtr_half_bitlen or not args.dtr_full_bitlen):
        flags |= FLAG_SPI_DTR_HALF_BITLEN
    ctrl_config(dev, 5, args.spi_clock_hz, args.timeout_ms)
    ctrl_config(dev, 6, args.spi_chunk_bytes, args.timeout_ms)
    ctrl_config(dev, 7, args.spi_queue_depth, args.timeout_ms)
    ctrl_config(dev, 8, flags, args.timeout_ms)
    ctrl_config(dev, 9, args.spi_cmd_bits, args.timeout_ms)
    ctrl_config(dev, 10, args.spi_addr_bits, args.timeout_ms)
    ctrl_config(dev, 11, args.spi_dummy_bits, args.timeout_ms)
    ctrl_start(dev, MODE_OSPI_RX, args.timeout_ms)
    return ctrl_status(dev, args.timeout_ms)


def run_ospi_encoder(args: argparse.Namespace) -> dict[str, Any]:
    dev = find_device()
    ctrl_clear(dev, args.timeout_ms)
    configure_common(dev, args)
    flags = 0
    if not args.sdr:
        flags |= FLAG_SPI_DDR
    if not args.single:
        flags |= FLAG_SPI_OCTAL
    if not args.sdr and (args.dtr_half_bitlen or not args.dtr_full_bitlen):
        flags |= FLAG_SPI_DTR_HALF_BITLEN
    ctrl_config(dev, 5, args.spi_clock_hz, args.timeout_ms)
    ctrl_config(dev, 6, args.spi_chunk_bytes, args.timeout_ms)
    ctrl_config(dev, 7, args.spi_queue_depth, args.timeout_ms)
    ctrl_config(dev, 8, flags, args.timeout_ms)
    ctrl_config(dev, 9, args.spi_cmd_bits, args.timeout_ms)
    ctrl_config(dev, 10, args.spi_addr_bits, args.timeout_ms)
    ctrl_config(dev, 11, args.spi_dummy_bits, args.timeout_ms)
    ctrl_config(dev, 12, args.workers, args.timeout_ms)
    ctrl_start(dev, MODE_OSPI_ENCODER, args.timeout_ms)
    return ctrl_status(dev, args.timeout_ms)


def print_summary(info: dict[str, Any]) -> None:
    mode = {0: "idle", 1: "encoder", 2: "ospi-rx",
            3: "ospi-encoder"}.get(
        info["mode"], str(info["mode"]))
    state = {0: "idle", 2: "done", 3: "error"}.get(
        info["state"], str(info["state"]))
    print(
        f"mode={mode} state={state} err={info['last_error_hex']} "
        f"iters={info['completed_iterations']}/{info['iterations']} "
        f"block={info['block_bytes']}B channels={info['channel_count']} "
        f"input={info['input_bytes']}B output={info['output_bytes']}B "
        f"elapsed={info['elapsed_us']}us throughput={info['mbps']:.3f} MB/s"
    )
    print(
        f"encode_or_rx_us min/avg/max="
        f"{info['encode_min_us']}/{info['encode_avg_us']}/"
        f"{info['encode_max_us']} fill_us={info['fill_us']} "
        f"out_per_block={info['output_bytes_per_block']} "
        f"raw_ch={info['raw_fallback_channels']} "
        f"rle_ch={info['rle_channels']} checksum=0x{info['checksum']:08x}"
    )
    if info["mode"] == MODE_OSPI_RX:
        print(
            f"spi flags=0x{info['flags']:08x} result=0x{info['spi_result_flags']:08x} "
            f"cmd/addr/dummy={info['spi_cmd_bits']}/"
            f"{info['spi_addr_bits']}/{info['spi_dummy_bits']} "
            f"misc={info['spi_misc_reg_hex']} ctrl={info['spi_ctrl_reg_hex']} "
            f"user={info['spi_user_reg_hex']} user1={info['spi_user1_reg_hex']} "
            f"user2={info['spi_user2_reg_hex']} ms_dlen={info['spi_ms_dlen_reg_hex']} "
            f"sentinel_unchanged={info['spi_sentinel_unchanged']}"
        )
    if info["mode"] == MODE_OSPI_ENCODER:
        print(
            f"workers={info['worker_count']} raw_ring="
            f"{info['raw_ring_high_watermark']}/{info['raw_ring_depth']} "
            f"overflow={info['raw_ring_overflow']} "
            f"ospi_iters={info['ospi_completed_iterations']} "
            f"ospi_us min/avg/max={info['ospi_min_us']}/"
            f"{info['ospi_avg_us']}/{info['ospi_max_us']} "
            f"dma2d_count={info['dma2d_write_count']} "
            f"dma2d_us avg/max={info['dma2d_write_avg_us']}/"
            f"{info['dma2d_write_max_us']} "
            f"total_us avg/max={info['total_avg_us']}/{info['total_max_us']}"
        )
        print(
            f"spi flags=0x{info['flags']:08x} result=0x{info['spi_result_flags']:08x} "
            f"cmd/addr/dummy={info['spi_cmd_bits']}/"
            f"{info['spi_addr_bits']}/{info['spi_dummy_bits']} "
            f"misc={info['spi_misc_reg_hex']} ctrl={info['spi_ctrl_reg_hex']} "
            f"user={info['spi_user_reg_hex']} user1={info['spi_user1_reg_hex']} "
            f"user2={info['spi_user2_reg_hex']} ms_dlen={info['spi_ms_dlen_reg_hex']}"
        )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser()
    parser.add_argument("--timeout-ms", type=int, default=10000)
    sub = parser.add_subparsers(dest="cmd", required=True)

    def add_common(p: argparse.ArgumentParser) -> None:
        p.add_argument("--iterations", type=int, default=1024)
        p.add_argument("--block-bytes", type=int, default=32256)
        p.add_argument("--channels", type=int, default=16)
        p.add_argument("--pattern", type=int, default=1,
                       help="1=unique worst-case, 2=alternating, 3=zero")
        p.add_argument("--json", action="store_true")

    add_common(sub.add_parser("encoder"))

    ospi = sub.add_parser("ospi-rx")
    add_common(ospi)
    ospi.add_argument("--spi-clock-hz", type=int, default=80000000)
    ospi.add_argument("--spi-chunk-bytes", type=int, default=32256)
    ospi.add_argument("--spi-queue-depth", type=int, default=4)
    ospi.add_argument("--spi-cmd-bits", type=int, default=0)
    ospi.add_argument("--spi-addr-bits", type=int, default=0)
    ospi.add_argument("--spi-dummy-bits", type=int, default=0)
    ospi.add_argument("--sdr", action="store_true",
                      help="disable SPI_DEVICE_DDRCLK")
    ospi.add_argument("--single", action="store_true",
                      help="disable SPI_TRANS_MODE_OCT")
    ospi.add_argument("--dtr-half-bitlen", action="store_true",
                      help="force DTR half-bitlen mode; this is already the DTR default")
    ospi.add_argument("--dtr-full-bitlen", action="store_true",
                      help="diagnostic: keep SPI ms_dlen equal to DMA bit length")

    combined = sub.add_parser("ospi-encoder")
    add_common(combined)
    combined.set_defaults(iterations=256)
    combined.add_argument("--spi-clock-hz", type=int, default=80000000)
    combined.add_argument("--spi-chunk-bytes", type=int, default=32256)
    combined.add_argument("--spi-queue-depth", type=int, default=4)
    combined.add_argument("--spi-cmd-bits", type=int, default=0)
    combined.add_argument("--spi-addr-bits", type=int, default=0)
    combined.add_argument("--spi-dummy-bits", type=int, default=0)
    combined.add_argument("--workers", type=int, choices=(1, 2), default=1)
    combined.add_argument("--sdr", action="store_true",
                          help="disable SPI_DEVICE_DDRCLK")
    combined.add_argument("--single", action="store_true",
                          help="disable SPI_TRANS_MODE_OCT")
    combined.add_argument("--dtr-half-bitlen", action="store_true",
                          help="force DTR half-bitlen mode; this is already the DTR default")
    combined.add_argument("--dtr-full-bitlen", action="store_true",
                          help="diagnostic: keep SPI ms_dlen equal to DMA bit length")

    status = sub.add_parser("status")
    status.add_argument("--json", action="store_true")
    clear = sub.add_parser("clear")
    clear.add_argument("--json", action="store_true")
    return parser


def main() -> int:
    args = build_parser().parse_args()
    try:
        if args.cmd == "encoder":
            info = run_encoder(args)
        elif args.cmd == "ospi-rx":
            info = run_ospi_rx(args)
        elif args.cmd == "ospi-encoder":
            info = run_ospi_encoder(args)
        elif args.cmd == "status":
            info = ctrl_status(find_device(), args.timeout_ms)
        elif args.cmd == "clear":
            dev = find_device()
            ctrl_clear(dev, args.timeout_ms)
            if getattr(args, "json", False):
                info = ctrl_status(dev, args.timeout_ms)
            else:
                return 0
        else:
            raise AssertionError(args.cmd)
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if getattr(args, "json", False):
        print(json.dumps(info, indent=2, sort_keys=True))
    else:
        print_summary(info)
    if args.cmd in ("status", "clear"):
        return 0
    return 0 if info.get("state") == 2 and info.get("last_error") == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
