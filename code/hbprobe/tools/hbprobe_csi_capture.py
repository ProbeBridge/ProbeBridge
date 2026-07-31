#!/usr/bin/env python3
"""Control and export the ESP32-P4 CSI-carried E3 capture path."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import time
import zlib

try:
    import usb1
except ModuleNotFoundError:
    usb1 = None


VID = 0x0D28
PID = 0x0205
INTERFACE_LA = 4
EP_IN = (0x85, 0x86)
CTRL_OUT = 0x40
CTRL_IN = 0xC0

REQ_CONFIG = 0xA8
REQ_START = 0xA9
REQ_STOP = 0xAA
REQ_STATUS = 0xAB
REQ_MANIFEST = 0xAC
REQ_EXPORT = 0xAD

CONTROL_MAGIC = 0x43433345
CONTROL_VERSION = 1
CONTROL_BYTES = 100
CAPTURE_MAGIC = 0x43495343
CAPTURE_VERSION = 1
CAPTURE_BYTES = 88
SAMPLE_RATE_HZ = 160_000_000
CSI_FRAME_BYTES = 15_360
IMPLEMENTED_CHANNEL_MASK = 0xFF

STATUS_MAGIC = 0x53495343
STATUS_BYTES = 232
STATUS_FMT = "<4Ii3I10Q30I"
STATUS_STATES = {
    0: "idle",
    1: "starting",
    2: "prefill",
    3: "armed",
    4: "triggered",
    5: "stopping",
    6: "frozen",
    7: "error",
}
STATUS_KEYS = (
    "magic", "version", "size", "state", "last_error", "config_errors",
    "ring_state_flags", "runtime_flags", "session_id", "history_alloc_bytes",
    "next_submit_generation", "next_complete_generation",
    "history_end_generation", "irq_anchor_generation",
    "stop_target_generation", "sacrificial_completed_frames",
    "invalid_completed_frames", "stop_race_history_frames", "frame_bytes",
    "slot_count", "prefill_ready", "trigger_seen", "stop_target_reached",
    "irq_count", "new_trans_count", "trans_done_count", "last_received_size",
    "cache_sync_error_count", "spi_error_count", "vdma_error_count",
    "export_flags", "export_frame_count", "export_first_slot",
    "export_first_span_frames", "export_second_span_frames", "gpio_irq_level",
    "csi_host_int_st_main", "csi_host_int_st_phy_fatal",
    "csi_host_int_st_pkt_fatal", "csi_host_int_st_phy",
    "csi_host_int_st_bndry_frame_fatal", "csi_host_int_st_seq_frame_fatal",
    "csi_host_int_st_crc_frame_fatal", "csi_host_int_st_pld_crc_fatal",
    "csi_host_int_st_data_id", "csi_host_int_st_ecc_corrected",
    "csi_bridge_int_raw", "csi_error_indication_count",
)
FPGA_PIPELINE_STATUS_SHIFT = 8
FPGA_PIPELINE_STATUS_MASK = 0xFF << FPGA_PIPELINE_STATUS_SHIFT
FPGA_PIPELINE_FAULTS = (
    (1 << 7, "csi_error"),
    (1 << 6, "frame_fifo_underflow"),
    (1 << 5, "frame_fifo_overflow"),
    (1 << 4, "integration_error"),
    (1 << 3, "backend_error"),
    (1 << 2, "backend_capacity_stop"),
    (1 << 1, "capture_error"),
    (1 << 0, "capture_capacity_stop"),
)

MANIFEST_BYTES = 128
MANIFEST_MAGIC = b"E3SM"
MANIFEST_KNOWN_FLAGS = 0x003F
MANIFEST_FLAG_DATA_INVALID = 1 << 5
TRIGGER_NAMES = {0: "off", 1: "level", 2: "rise", 3: "fall"}

PRLB_MAGIC = b"PRLB"
PRLB_HEADER_BYTES = 64
PRLB_BLOCK_BYTES = 65_024
PRLB_MODE_E3 = 3
PRLB_FMT = "<IHHIIQIIIIIIQII"
FLAG_FINAL = 1 << 0
FLAG_STOP = 1 << 1
FLAG_WRAP = 1 << 2
FLAG_SESSION_START = 1 << 8
FLAG_SESSION_END = 1 << 9
FLAG_HAS_MANIFEST = 1 << 10
FLAG_DATA_INVALID = 1 << 11
KNOWN_PRLB_FLAGS = 0x00000F07


def parse_int(value: str) -> int:
    return int(value, 0)


def open_device(context: usb1.USBContext, args):
    handle = context.openByVendorIDAndProductID(
        args.vid, args.pid, skip_on_error=True,
    )
    if handle is None:
        raise RuntimeError(f"HBProbe {args.vid:04x}:{args.pid:04x} not found")
    handle.claimInterface(INTERFACE_LA)
    return handle


def control_write(handle, request: int, payload: bytes = b"", value: int = 0):
    handle.controlWrite(
        CTRL_OUT, request, value, 0, payload, timeout=5000,
    )


def control_read(handle, request: int, length: int) -> bytes:
    return bytes(handle.controlRead(
        CTRL_IN, request, 0, 0, length, timeout=5000,
    ))


def pack_config(args) -> bytes:
    trigger_modes = {"level": 0, "rise": 1, "fall": 2}
    if args.sample_rate_hz != SAMPLE_RATE_HZ:
        raise ValueError(f"sample rate is fixed at {SAMPLE_RATE_HZ} samples/s/channel")
    if args.channels == 0 or args.channels & ~IMPLEMENTED_CHANNEL_MASK:
        raise ValueError(
            f"this product implements channel mask 0x{IMPLEMENTED_CHANNEL_MASK:02x}"
        )
    if (args.trigger_mask == 0 or
            args.trigger_mask & ~IMPLEMENTED_CHANNEL_MASK or
            args.trigger_mask & ~args.channels):
        raise ValueError("trigger mask must select implemented, enabled channels")
    if args.trigger_value & ~0xFF:
        raise ValueError("trigger value must fit in 8 bits")
    capture = (
        CAPTURE_MAGIC,
        CAPTURE_VERSION,
        CAPTURE_BYTES,
        args.slots,
        args.pre_frames,
        args.prefill_frames,
        args.post_frames,
        args.guard_frames,
        args.safety_slots,
        args.lane_rate_mbps,
        1920,
        8,
        args.lanes,
        int(args.phy_clk_25m),
        int(args.hsfreq is not None),
        args.hsfreq or 0,
        int(args.source == "synthetic"),
        args.channels,
        trigger_modes[args.trigger],
        args.trigger_mask,
        args.trigger_value,
        args.trigger_timeout_ms,
    )
    packed_capture = struct.pack("<22I", *capture)
    packed = struct.pack(
        "<IHHI", CONTROL_MAGIC, CONTROL_VERSION, CONTROL_BYTES,
        args.sample_rate_hz,
    ) + packed_capture
    if len(packed) != CONTROL_BYTES:
        raise AssertionError("control config packing changed")
    return packed


def decode_capture_state_flags(state_flags: int) -> dict:
    pipeline_status = (
        state_flags & FPGA_PIPELINE_STATUS_MASK
    ) >> FPGA_PIPELINE_STATUS_SHIFT
    return {
        "capture_ring_state_flags": state_flags & 0xFF,
        "fpga_pipeline_status": pipeline_status,
        "fpga_pipeline_faults": [
            name for bit, name in FPGA_PIPELINE_FAULTS
            if pipeline_status & bit
        ],
    }


def data_invalid_message(manifest: dict) -> str:
    pipeline_status = manifest.get("fpga_pipeline_status", 0)
    if pipeline_status == 0:
        return "capture manifest marks the session DATA_INVALID"
    faults = ",".join(manifest.get("fpga_pipeline_faults", ())) or "unknown"
    return (
        "capture manifest marks the session DATA_INVALID "
        f"(FPGA pipeline status 0x{pipeline_status:02x}: {faults})"
    )


def read_status(handle) -> dict:
    raw = control_read(handle, REQ_STATUS, STATUS_BYTES)
    if len(raw) != STATUS_BYTES:
        raise RuntimeError(f"short capture status: {len(raw)} bytes")
    values = struct.unpack(STATUS_FMT, raw)
    status = dict(zip(STATUS_KEYS, values))
    if status["magic"] != STATUS_MAGIC or status["size"] != STATUS_BYTES:
        raise RuntimeError("capture status magic/size mismatch")
    status["state_name"] = STATUS_STATES.get(status["state"], "unknown")
    status.update(decode_capture_state_flags(status["ring_state_flags"]))
    return status


def parse_manifest(raw: bytes) -> dict:
    if len(raw) != MANIFEST_BYTES or raw[:4] != MANIFEST_MAGIC:
        raise RuntimeError("bad E3SM size or magic")
    version, size, session_id = struct.unpack_from("<HHQ", raw, 4)
    stored_crc = struct.unpack_from("<I", raw, 124)[0]
    expected_crc = zlib.crc32(raw[:124]) & 0xFFFFFFFF
    if version != 1 or size != MANIFEST_BYTES:
        raise RuntimeError(f"unsupported E3SM version/size {version}/{size}")
    if stored_crc != expected_crc:
        raise RuntimeError(
            f"E3SM CRC mismatch: stored 0x{stored_crc:08x}, "
            f"expected 0x{expected_crc:08x}"
        )
    fields = struct.unpack_from("<BBHHHHHIHH", raw, 16)
    (trigger_mode, channel_count, flags, trigger_mask, trigger_value,
     channel_enable, reserved, sample_rate_hz, samples_per_block,
     transport_frame_bytes) = fields
    if (trigger_mode not in TRIGGER_NAMES or channel_count != 8 or reserved != 0 or
            sample_rate_hz != SAMPLE_RATE_HZ or samples_per_block != 1024 or
            transport_frame_bytes != CSI_FRAME_BYTES or
            flags & ~MANIFEST_KNOWN_FLAGS):
        raise RuntimeError("E3SM fixed field or flag validation failed")
    values32 = struct.unpack_from("<7I", raw, 36)
    retained_first, irq_generation, stop_generation, lane_rate = struct.unpack_from(
        "<QQQI", raw, 64,
    )
    errors = struct.unpack_from("<4I", raw, 92)
    completed, first_sequence = struct.unpack_from("<QQ", raw, 108)
    ring_capacity = values32[0]
    retained_count = values32[5]
    if (channel_enable == 0 or channel_enable & ~0xFF or lane_rate == 0 or
            ring_capacity == 0 or retained_count > ring_capacity or
            (trigger_mode != 0 and
             (trigger_mask == 0 or trigger_mask & ~channel_enable))):
        raise RuntimeError("E3SM session field validation failed")
    manifest = {
        "version": version,
        "session_id": session_id,
        "trigger_mode": TRIGGER_NAMES[trigger_mode],
        "trigger_mask": trigger_mask,
        "trigger_value": trigger_value,
        "channel_enable": channel_enable,
        "sample_rate_hz": sample_rate_hz,
        "flags": flags,
        "ring_capacity_frames": ring_capacity,
        "pre_trigger_frames": values32[1],
        "prefill_frames": values32[2],
        "post_trigger_frames": values32[3],
        "stop_guard_frames": values32[4],
        "retained_frame_count": retained_count,
        "capture_state_flags": values32[6],
        "retained_first_generation": retained_first,
        "irq_completed_generation": irq_generation,
        "stop_generation_exclusive": stop_generation,
        "lane_rate_bps": lane_rate,
        "csi_error_count": errors[0],
        "vdma_error_count": errors[1],
        "dropped_frame_count": errors[2],
        "usb_error_count": errors[3],
        "csi_completed_frame_count": completed,
        "first_prlb_sequence": first_sequence,
        "crc32": stored_crc,
    }
    manifest.update(decode_capture_state_flags(manifest["capture_state_flags"]))
    return manifest


def read_manifest(handle) -> tuple[bytes, dict]:
    raw = control_read(handle, REQ_MANIFEST, MANIFEST_BYTES)
    return raw, parse_manifest(raw)


class EndpointParser:
    def __init__(self, endpoint: int):
        self.endpoint = endpoint
        self.carry = bytearray()
        self.resync_bytes = 0

    def feed(self, data: bytes):
        self.carry.extend(data)
        blocks = []
        while True:
            if len(self.carry) < 4:
                break
            if self.carry[:4] != PRLB_MAGIC:
                offset = self.carry.find(PRLB_MAGIC, 1)
                if offset < 0:
                    keep = min(3, len(self.carry))
                    self.resync_bytes += len(self.carry) - keep
                    del self.carry[:-keep]
                    break
                self.resync_bytes += offset
                del self.carry[:offset]
            if len(self.carry) < PRLB_HEADER_BYTES:
                break
            header_raw = bytes(self.carry[:PRLB_HEADER_BYTES])
            values = struct.unpack(PRLB_FMT, header_raw)
            (magic, version, header_bytes, flags, mode, sequence, block_index,
             block_bytes, payload_bytes, frame_count, sample_rate_hz,
             channel_mask, first_generation, payload_crc, header_crc) = values
            if (magic != 0x424C5250 or version != 1 or
                    header_bytes != PRLB_HEADER_BYTES or mode != PRLB_MODE_E3 or
                    block_bytes != PRLB_BLOCK_BYTES or flags & ~KNOWN_PRLB_FLAGS or
                    frame_count < 1 or frame_count > 4 or
                    sample_rate_hz != SAMPLE_RATE_HZ or
                    channel_mask == 0 or channel_mask & ~0xFF):
                del self.carry[0]
                self.resync_bytes += 1
                continue
            expected_payload = frame_count * CSI_FRAME_BYTES
            if flags & FLAG_HAS_MANIFEST:
                expected_payload += MANIFEST_BYTES
            if payload_bytes != expected_payload:
                raise RuntimeError(f"sequence {sequence}: invalid payload length")
            total = PRLB_HEADER_BYTES + payload_bytes
            if len(self.carry) < total:
                break
            payload = bytes(self.carry[PRLB_HEADER_BYTES:total])
            del self.carry[:total]
            if (zlib.crc32(header_raw[:60]) & 0xFFFFFFFF) != header_crc:
                raise RuntimeError(f"sequence {sequence}: PRLB header CRC mismatch")
            if (zlib.crc32(payload) & 0xFFFFFFFF) != payload_crc:
                raise RuntimeError(f"sequence {sequence}: PRLB payload CRC mismatch")
            blocks.append({
                "endpoint": self.endpoint,
                "header_raw": header_raw,
                "payload": payload,
                "flags": flags,
                "sequence": sequence,
                "block_index": block_index,
                "frame_count": frame_count,
                "sample_rate_hz": sample_rate_hz,
                "channel_mask": channel_mask,
                "first_generation": first_generation,
            })
        return blocks


def assemble_export(manifest_raw: bytes, manifest: dict, blocks: dict,
                    end_sequence: int | None) -> tuple[bytes, list]:
    if manifest["flags"] & MANIFEST_FLAG_DATA_INVALID:
        raise RuntimeError(data_invalid_message(manifest))

    first_sequence = manifest["first_prlb_sequence"]
    if end_sequence is None or end_sequence < first_sequence:
        raise RuntimeError("invalid or missing PRLB SESSION_END sequence")
    expected_sequences = set(range(first_sequence, end_sequence + 1))
    missing = expected_sequences - blocks.keys()
    extra = blocks.keys() - expected_sequences
    if missing:
        raise RuntimeError(f"missing PRLB sequence {min(missing)}")
    if extra:
        raise RuntimeError("received PRLB sequence outside this session")
    ordered = [blocks[sequence] for sequence in range(first_sequence,
                                                       end_sequence + 1)]

    terminal_flags = FLAG_FINAL | FLAG_STOP | FLAG_SESSION_END
    ring_capacity = manifest["ring_capacity_frames"]
    expected_generation = manifest["retained_first_generation"]
    stream = bytearray()
    total_frames = 0
    for index, block in enumerate(ordered):
        flags = block["flags"]
        first = index == 0
        last = index == len(ordered) - 1
        if bool(flags & FLAG_SESSION_START) != first:
            raise RuntimeError("SESSION_START must appear only on the first block")
        if not first and flags & FLAG_HAS_MANIFEST:
            raise RuntimeError("HAS_MANIFEST must appear only on the first block")
        expected_terminal = terminal_flags if last else 0
        if (flags & terminal_flags) != expected_terminal:
            raise RuntimeError("FINAL/STOP/SESSION_END must appear together only on the last block")
        if flags & FLAG_DATA_INVALID:
            raise RuntimeError(
                f"sequence {block['sequence']} marks payload DATA_INVALID"
            )
        if (block["sample_rate_hz"] != manifest["sample_rate_hz"] or
                block["channel_mask"] != manifest["channel_enable"]):
            raise RuntimeError("PRLB session echo differs from E3SM")
        if block["first_generation"] != expected_generation:
            raise RuntimeError(
                f"transport generation gap at sequence {block['sequence']}: "
                f"got {block['first_generation']}, expected {expected_generation}"
            )

        expected_slot = expected_generation % ring_capacity
        if block["block_index"] != expected_slot:
            raise RuntimeError(
                f"sequence {block['sequence']}: block_index "
                f"{block['block_index']} != expected slot {expected_slot}"
            )
        if block["block_index"] + block["frame_count"] > ring_capacity:
            raise RuntimeError(
                f"sequence {block['sequence']}: block crosses the physical ring tail"
            )
        expected_wrap = not first and block["block_index"] == 0
        if bool(flags & FLAG_WRAP) != expected_wrap:
            raise RuntimeError(
                f"sequence {block['sequence']}: WRAP flag/slot mismatch"
            )

        payload = block["payload"]
        if first and flags & FLAG_HAS_MANIFEST:
            if payload[:MANIFEST_BYTES] != manifest_raw:
                raise RuntimeError("in-band and control E3SM bytes differ")
            payload = payload[MANIFEST_BYTES:]
        if len(payload) != block["frame_count"] * CSI_FRAME_BYTES:
            raise RuntimeError("PRLB frame boundary validation failed")
        stream.extend(payload)
        total_frames += block["frame_count"]
        expected_generation += block["frame_count"]

    if total_frames != manifest["retained_frame_count"]:
        raise RuntimeError(
            f"exported {total_frames} frames, manifest says "
            f"{manifest['retained_frame_count']}"
        )
    return bytes(stream), ordered


def export_capture(handle, args):
    manifest_raw, manifest = read_manifest(handle)
    if manifest["flags"] & MANIFEST_FLAG_DATA_INVALID:
        raise RuntimeError(data_invalid_message(manifest))
    first_sequence = manifest["first_prlb_sequence"]
    control_write(handle, REQ_EXPORT, value=2)

    parsers = {ep: EndpointParser(ep) for ep in EP_IN}
    blocks = {}
    end_sequence = None
    deadline = time.monotonic() + args.export_timeout_s
    while time.monotonic() < deadline:
        progress = False
        for ep in EP_IN:
            try:
                chunk = bytes(handle.bulkRead(ep, PRLB_BLOCK_BYTES,
                                              timeout=args.bulk_timeout_ms))
            except usb1.USBErrorTimeout:
                continue
            if not chunk:
                continue
            progress = True
            for block in parsers[ep].feed(chunk):
                sequence = block["sequence"]
                if sequence in blocks:
                    raise RuntimeError(f"duplicate PRLB sequence {sequence}")
                blocks[sequence] = block
                if block["flags"] & FLAG_SESSION_END:
                    if end_sequence is not None and end_sequence != sequence:
                        raise RuntimeError("multiple SESSION_END sequences")
                    end_sequence = sequence
        if end_sequence is not None:
            if end_sequence < first_sequence:
                raise RuntimeError("SESSION_END precedes this session")
            expected = range(first_sequence, end_sequence + 1)
            if all(sequence in blocks for sequence in expected):
                break
        if not progress:
            time.sleep(0.001)
    else:
        raise RuntimeError("timed out waiting for complete dual-endpoint export")

    stream, ordered = assemble_export(manifest_raw, manifest, blocks,
                                      end_sequence)
    total_frames = sum(block["frame_count"] for block in ordered)
    output = Path(args.output)
    output.write_bytes(stream)
    if args.prlb_output:
        Path(args.prlb_output).write_bytes(b"".join(
            block["header_raw"] + block["payload"] for block in ordered
        ))
    print(json.dumps({
        "output": str(output),
        "bytes": len(stream),
        "frames": total_frames,
        "blocks": len(ordered),
        "first_sequence": first_sequence,
        "last_sequence": end_sequence,
        "endpoint_resync_bytes": {
            f"0x{ep:02x}": parser.resync_bytes for ep, parser in parsers.items()
        },
    }, indent=2))


def add_config_arguments(parser):
    parser.add_argument("--sample-rate-hz", type=int, default=SAMPLE_RATE_HZ)
    parser.add_argument("--slots", type=int, default=512)
    parser.add_argument("--pre-frames", type=int, default=256)
    parser.add_argument("--prefill-frames", type=int, default=260)
    parser.add_argument("--post-frames", type=int, default=64)
    parser.add_argument("--guard-frames", type=int, default=4)
    parser.add_argument("--safety-slots", type=int, default=2)
    parser.add_argument("--lane-rate-mbps", type=int, default=1000)
    parser.add_argument("--lanes", type=int, choices=(1, 2), default=2)
    parser.add_argument("--phy-clk-25m", action="store_true")
    parser.add_argument("--hsfreq", type=parse_int)
    parser.add_argument("--source", choices=("external", "synthetic"),
                        default="synthetic")
    parser.add_argument("--channels", type=parse_int,
                        default=IMPLEMENTED_CHANNEL_MASK)
    parser.add_argument("--trigger", choices=("level", "rise", "fall"),
                        default="rise")
    parser.add_argument("--trigger-mask", type=parse_int, default=0x01)
    parser.add_argument("--trigger-value", type=parse_int, default=0x01)
    parser.add_argument("--trigger-timeout-ms", type=int, default=0)


def build_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vid", type=parse_int, default=VID)
    parser.add_argument("--pid", type=parse_int, default=PID)
    sub = parser.add_subparsers(dest="command", required=True)
    add_config_arguments(sub.add_parser("config"))
    sub.add_parser("start")
    sub.add_parser("stop")
    sub.add_parser("status")
    poll = sub.add_parser("poll")
    poll.add_argument("--timeout-s", type=float, default=60.0)
    poll.add_argument("--interval-ms", type=int, default=100)
    manifest = sub.add_parser("manifest", aliases=["get-e3sm"])
    manifest.add_argument("--output")
    export = sub.add_parser("export")
    export.add_argument("--output", default="capture.e3")
    export.add_argument("--prlb-output")
    export.add_argument("--export-timeout-s", type=float, default=60.0)
    export.add_argument("--bulk-timeout-ms", type=int, default=50)
    return parser


def main():
    args = build_parser().parse_args()
    if usb1 is None:
        raise SystemExit(
            "python-libusb1 is required for device access: "
            "python -m pip install libusb1"
        )
    with usb1.USBContext() as context:
        handle = open_device(context, args)
        try:
            if args.command == "config":
                control_write(handle, REQ_CONFIG, pack_config(args))
                print("capture configuration accepted")
            elif args.command == "start":
                control_write(handle, REQ_START)
                print("capture started")
            elif args.command == "stop":
                control_write(handle, REQ_STOP)
                print("capture stop requested")
            elif args.command == "status":
                print(json.dumps(read_status(handle), indent=2))
            elif args.command == "poll":
                deadline = time.monotonic() + args.timeout_s
                while True:
                    status = read_status(handle)
                    if status["state"] in (6, 7):
                        print(json.dumps(status, indent=2))
                        if status["state"] == 7:
                            raise SystemExit(2)
                        break
                    if time.monotonic() >= deadline:
                        raise RuntimeError("capture poll timed out")
                    time.sleep(args.interval_ms / 1000.0)
            elif args.command in ("manifest", "get-e3sm"):
                raw, manifest = read_manifest(handle)
                if args.output:
                    Path(args.output).write_bytes(raw)
                print(json.dumps(manifest, indent=2))
            elif args.command == "export":
                export_capture(handle, args)
        finally:
            handle.releaseInterface(INTERFACE_LA)


if __name__ == "__main__":
    main()
