#!/usr/bin/env python3

import importlib.util
from pathlib import Path
import struct
import unittest
import zlib


TOOL_PATH = Path(__file__).resolve().parents[1] / "tools" / "hbprobe_csi_capture.py"
SPEC = importlib.util.spec_from_file_location("hbprobe_csi_capture", TOOL_PATH)
capture = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(capture)


def make_manifest(flags=0, capture_state_flags=0):
    raw = bytearray(capture.MANIFEST_BYTES)
    raw[:4] = capture.MANIFEST_MAGIC
    struct.pack_into("<HHQ", raw, 4, 1, capture.MANIFEST_BYTES, 7)
    struct.pack_into(
        "<BBHHHHHIHH", raw, 16,
        2, 8, flags, 1, 1, 0xFF, 0, capture.SAMPLE_RATE_HZ,
        1024, capture.CSI_FRAME_BYTES,
    )
    struct.pack_into(
        "<7I", raw, 36, 8, 4, 4, 2, 0, 6, capture_state_flags,
    )
    struct.pack_into("<QQQI", raw, 64, 6, 8, 12, 1_000_000_000)
    struct.pack_into("<4I", raw, 92, 0, 0, 0, 0)
    struct.pack_into("<QQ", raw, 108, 12, 100)
    struct.pack_into("<I", raw, 124, zlib.crc32(raw[:124]) & 0xFFFFFFFF)
    return bytes(raw), capture.parse_manifest(bytes(raw))


def make_block(sequence, flags, slot, generation, frames, manifest=b""):
    payload = manifest + b"".join(frames)
    payload_crc = zlib.crc32(payload) & 0xFFFFFFFF
    header = bytearray(struct.pack(
        capture.PRLB_FMT,
        0x424C5250, 1, capture.PRLB_HEADER_BYTES, flags,
        capture.PRLB_MODE_E3, sequence, slot, capture.PRLB_BLOCK_BYTES,
        len(payload), len(frames), capture.SAMPLE_RATE_HZ, 0xFF,
        generation, payload_crc, 0,
    ))
    struct.pack_into("<I", header, 60, zlib.crc32(header[:60]) & 0xFFFFFFFF)
    return bytes(header) + payload


def feed_irregular(parser, data):
    blocks = []
    widths = (1, 3, 61, 127, 4093, 17, 8191)
    offset = 0
    index = 0
    while offset < len(data):
        end = min(len(data), offset + widths[index % len(widths)])
        blocks.extend(parser.feed(data[offset:end]))
        offset = end
        index += 1
    return blocks


class CaptureExportTest(unittest.TestCase):
    def setUp(self):
        self.manifest_raw, self.manifest = make_manifest()
        self.frames = [
            bytes([(generation * 29) & 0xFF]) * capture.CSI_FRAME_BYTES
            for generation in range(6, 12)
        ]
        first_flags = capture.FLAG_SESSION_START | capture.FLAG_HAS_MANIFEST
        last_flags = (capture.FLAG_WRAP | capture.FLAG_FINAL |
                      capture.FLAG_STOP | capture.FLAG_SESSION_END)
        first_raw = make_block(100, first_flags, 6, 6, self.frames[:2],
                               self.manifest_raw)
        last_raw = make_block(101, last_flags, 0, 8, self.frames[2:])
        first = feed_irregular(capture.EndpointParser(0x85), first_raw)
        last = feed_irregular(capture.EndpointParser(0x86), last_raw)
        self.assertEqual(len(first), 1)
        self.assertEqual(len(last), 1)
        self.blocks = {101: last[0], 100: first[0]}

    def assemble(self, blocks=None, manifest=None):
        return capture.assemble_export(
            self.manifest_raw,
            self.manifest if manifest is None else manifest,
            self.blocks if blocks is None else blocks,
            101,
        )

    def mutated_blocks(self):
        return {sequence: dict(block) for sequence, block in self.blocks.items()}

    def test_irregular_dual_endpoint_export(self):
        stream, ordered = self.assemble()
        self.assertEqual(stream, b"".join(self.frames))
        self.assertEqual([block["sequence"] for block in ordered], [100, 101])

    def test_invalid_markers_are_rejected(self):
        manifest = dict(self.manifest)
        manifest["flags"] |= capture.MANIFEST_FLAG_DATA_INVALID
        with self.assertRaisesRegex(RuntimeError, "manifest.*DATA_INVALID"):
            self.assemble(manifest=manifest)

        blocks = self.mutated_blocks()
        blocks[101]["flags"] |= capture.FLAG_DATA_INVALID
        with self.assertRaisesRegex(RuntimeError, "payload DATA_INVALID"):
            self.assemble(blocks=blocks)

    def test_physical_ring_rules_are_rejected(self):
        blocks = self.mutated_blocks()
        blocks[101]["block_index"] = 1
        with self.assertRaisesRegex(RuntimeError, "block_index"):
            self.assemble(blocks=blocks)

        blocks = self.mutated_blocks()
        blocks[101]["flags"] &= ~capture.FLAG_WRAP
        with self.assertRaisesRegex(RuntimeError, "WRAP"):
            self.assemble(blocks=blocks)

        blocks = self.mutated_blocks()
        blocks[100]["frame_count"] = 3
        with self.assertRaisesRegex(RuntimeError, "physical ring tail"):
            self.assemble(blocks=blocks)

    def test_terminal_flags_are_last_only(self):
        blocks = self.mutated_blocks()
        blocks[100]["flags"] |= capture.FLAG_FINAL
        with self.assertRaisesRegex(RuntimeError, "FINAL/STOP/SESSION_END"):
            self.assemble(blocks=blocks)

        blocks = self.mutated_blocks()
        blocks[101]["flags"] &= ~capture.FLAG_STOP
        with self.assertRaisesRegex(RuntimeError, "FINAL/STOP/SESSION_END"):
            self.assemble(blocks=blocks)

    def test_session_echo_is_frozen(self):
        blocks = self.mutated_blocks()
        blocks[101]["channel_mask"] = 0x03
        with self.assertRaisesRegex(RuntimeError, "session echo"):
            self.assemble(blocks=blocks)

    def test_cli_defaults_to_implemented_eight_channels(self):
        args = capture.build_parser().parse_args(["config"])
        packed = capture.pack_config(args)
        config = struct.unpack("<22I", packed[12:])
        self.assertEqual(config[17], capture.IMPLEMENTED_CHANNEL_MASK)
        self.assertEqual(config[17], 0xFF)

        args.channels = 0x1FF
        with self.assertRaisesRegex(ValueError, "implements channel mask"):
            capture.pack_config(args)

    def test_pipeline_status_is_decoded_without_changing_wire_size(self):
        pipeline_status = 0xA5
        state_flags = pipeline_status << capture.FPGA_PIPELINE_STATUS_SHIFT
        raw, manifest = make_manifest(
            capture.MANIFEST_FLAG_DATA_INVALID,
            state_flags,
        )
        self.assertEqual(len(raw), capture.MANIFEST_BYTES)
        self.assertEqual(manifest["capture_ring_state_flags"], 0)
        self.assertEqual(manifest["fpga_pipeline_status"], pipeline_status)
        self.assertEqual(
            manifest["fpga_pipeline_faults"],
            [
                "csi_error",
                "frame_fifo_overflow",
                "backend_capacity_stop",
                "capture_capacity_stop",
            ],
        )
        self.assertIn(
            "csi_error,frame_fifo_overflow,backend_capacity_stop,"
            "capture_capacity_stop",
            capture.data_invalid_message(manifest),
        )

        status_values = {key: 0 for key in capture.STATUS_KEYS}
        status_values.update(
            magic=capture.STATUS_MAGIC,
            version=1,
            size=capture.STATUS_BYTES,
            state=7,
            ring_state_flags=state_flags | 0x5A,
        )
        status_raw = struct.pack(
            capture.STATUS_FMT,
            *(status_values[key] for key in capture.STATUS_KEYS),
        )

        class FakeHandle:
            def controlRead(self, *args, **kwargs):
                return status_raw

        status = capture.read_status(FakeHandle())
        self.assertEqual(status["capture_ring_state_flags"], 0x5A)
        self.assertEqual(status["fpga_pipeline_status"], pipeline_status)
        self.assertEqual(
            status["fpga_pipeline_faults"],
            manifest["fpga_pipeline_faults"],
        )


if __name__ == "__main__":
    unittest.main()
