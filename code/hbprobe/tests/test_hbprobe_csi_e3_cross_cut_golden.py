#!/usr/bin/env python3

from __future__ import annotations

import hashlib
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent
HBPROBE_DIR = TEST_DIR.parent
TOOL_PATH = HBPROBE_DIR / "tools" / "hbprobe_csi_e3_run.py"
GENERATOR_PATH = TEST_DIR / "hbprobe_e3_cross_cut_golden.py"
FIXTURE_DIR = TEST_DIR / "fixtures"
FIXTURE_PATH = FIXTURE_DIR / "hbprobe_e3_cross_cut_v1.prlb"
ORACLE_PATH = FIXTURE_DIR / "hbprobe_e3_cross_cut_v1.json"
FIXTURE_SHA256 = (
    "32e2628b9978640f4ba4476c8dc51388318176b72e55966e5d15197862a18491"
)


def load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load module from {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


run = load_module("_hbprobe_csi_e3_run_cross_cut_test", TOOL_PATH)
golden = load_module("_hbprobe_e3_cross_cut_golden_test", GENERATOR_PATH)
capture = run.capture


class NullLogger:
    def __init__(self):
        self.records = []

    def emit(self, event, **fields):
        self.records.append((event, fields))


def file_sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


class OneByteDualEndpointHandle:
    def __init__(self, first_block: bytes, terminal_block: bytes):
        endpoint0, endpoint1 = capture.EP_IN
        self.streams = {
            endpoint0: first_block,
            endpoint1: terminal_block,
        }
        self.offsets = {endpoint0: 0, endpoint1: 0}
        self.completion_order = []
        self.export_requests = []

    def controlWrite(
        self,
        request_type,
        request,
        value,
        index,
        payload,
        timeout,
    ):
        self.export_requests.append((request, value))

    def bulkRead(self, endpoint, length, timeout):
        offset = self.offsets[endpoint]
        stream = self.streams[endpoint]
        if offset == len(stream):
            return b""
        chunk = stream[offset:offset + 1]
        offset += 1
        self.offsets[endpoint] = offset
        if offset == len(stream):
            self.completion_order.append(endpoint)
        return chunk


class CsiE3CrossCutGoldenTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.raw = FIXTURE_PATH.read_bytes()
        cls.oracle = json.loads(ORACLE_PATH.read_text(encoding="ascii"))
        first_bytes = cls.oracle["prlb_blocks"][0]["wire_bytes"]
        cls.first_block = cls.raw[:first_bytes]
        cls.terminal_block = cls.raw[first_bytes:]

    def test_static_fixture_matches_reproducible_generator(self):
        generated_raw, generated_oracle = golden.build_fixture()
        self.assertEqual(generated_raw, self.raw)
        self.assertEqual(generated_oracle, self.oracle)
        self.assertEqual(file_sha256(FIXTURE_PATH), FIXTURE_SHA256)
        self.assertEqual(self.oracle["fixture"]["sha256"], FIXTURE_SHA256)

    def test_offline_reverse_prlb_order_decodes_cross_cut_stream(self):
        export = run.parse_prlb_file(self.terminal_block + self.first_block)
        self.assertEqual(
            [block["sequence"] for block in export["ordered"]],
            [42, 43],
        )
        self.assertEqual(export["prlb"], self.raw)
        self.assertEqual(
            hashlib.sha256(export["stream"]).hexdigest(),
            self.oracle["transport"]["sha256"],
        )

        with tempfile.TemporaryDirectory() as temporary:
            output_dir = Path(temporary)
            summary = run.decode_and_write(
                export,
                output_dir,
                decoder_path=None,
                source="offline-golden",
                status=None,
                logger=NullLogger(),
            )

            e3_oracle = self.oracle["e3"]
            trigger_oracle = self.oracle["trigger"]
            self.assertEqual(summary["decode"]["frames"], e3_oracle["decoded_frames"])
            self.assertEqual(summary["decode"]["blocks"], e3_oracle["decoded_blocks"])
            self.assertEqual(
                summary["decode"]["first_block_id"],
                e3_oracle["first_complete_block_id"],
            )
            self.assertEqual(
                summary["decode"]["last_block_id"],
                e3_oracle["last_complete_block_id"],
            )
            self.assertEqual(
                summary["decode"]["trigger"]["block_id"],
                trigger_oracle["block_id"],
            )
            self.assertEqual(
                summary["decode"]["trigger"]["sample_offset"],
                trigger_oracle["sample_offset"],
            )
            self.assertEqual(
                summary["decode"]["trigger"]["session_sample_index"],
                trigger_oracle["session_sample_index"],
            )
            self.assertEqual(
                summary["decode"]["trigger"]["sample_word"],
                trigger_oracle["sample_word"],
            )
            self.assertEqual(
                [
                    diagnostic["code"]
                    for diagnostic in summary["decode"]["diagnostics"]
                ],
                e3_oracle["diagnostic_codes"],
            )
            self.assertEqual(
                (output_dir / "capture.prlb").read_bytes(),
                self.raw,
            )
            self.assertEqual(
                hashlib.sha256((output_dir / "capture.e3").read_bytes()).hexdigest(),
                self.oracle["transport"]["sha256"],
            )
            for channel_oracle in self.oracle["channels"]:
                channel = channel_oracle["channel"]
                path = output_dir / f"channel{channel}.packed"
                self.assertEqual(path.stat().st_size, channel_oracle["bytes"])
                self.assertEqual(file_sha256(path), channel_oracle["sha256"])

        decoder, _ = run.load_decoder(None)
        manifest = export["manifest"]
        config = decoder.SessionConfig(
            manifest["trigger_mode"],
            manifest["trigger_mask"],
            manifest["trigger_value"],
            manifest["channel_enable"],
            manifest["sample_rate_hz"],
        )
        session = decoder.decode_capture(
            (export["stream"],),
            config,
            cut_tolerant=True,
        )
        self.assertEqual(
            [block.block_id for block in session.blocks[:2]],
            [
                self.oracle["e3"]["first_complete_block_id"],
                self.oracle["e3"]["second_complete_block_id"],
            ],
        )
        marked = [
            (frame.header.block_id, frame.header.group)
            for frame in session.frames
            if frame.header.trigger_block
        ]
        self.assertEqual(
            marked,
            [
                (self.oracle["trigger"]["block_id"], group)
                for group in self.oracle["trigger"]["marked_groups"]
            ],
        )
        trigger_modes = {}
        for frame in session.frames:
            if frame.header.block_id != self.oracle["trigger"]["block_id"]:
                continue
            for payload in frame.channels:
                if payload.enabled:
                    trigger_modes[payload.global_channel] = payload.mode
        self.assertEqual(
            [trigger_modes[channel] for channel in range(8)],
            self.oracle["e3"]["channel_modes"],
        )

    def test_dual_endpoint_one_byte_chunks_reorder_terminal_completion(self):
        handle = OneByteDualEndpointHandle(
            self.first_block,
            self.terminal_block,
        )
        logger = NullLogger()
        manifest_raw = self.first_block[
            capture.PRLB_HEADER_BYTES:
            capture.PRLB_HEADER_BYTES + capture.MANIFEST_BYTES
        ]
        manifest = capture.parse_manifest(manifest_raw)
        export = run.collect_dual_endpoint_export(
            handle,
            manifest_raw,
            manifest,
            export_timeout_s=30.0,
            bulk_timeout_ms=1,
            logger=logger,
        )

        endpoint0, endpoint1 = capture.EP_IN
        self.assertEqual(handle.export_requests, [(capture.REQ_EXPORT, 2)])
        self.assertEqual(handle.completion_order, [endpoint1, endpoint0])
        self.assertEqual(
            [block["sequence"] for block in export["ordered"]],
            [42, 43],
        )
        self.assertEqual(export["prlb"], self.raw)
        self.assertEqual(
            hashlib.sha256(export["stream"]).hexdigest(),
            self.oracle["transport"]["sha256"],
        )
        self.assertEqual(
            export["endpoint_resync_bytes"],
            {f"0x{endpoint0:02x}": 0, f"0x{endpoint1:02x}": 0},
        )


if __name__ == "__main__":
    unittest.main()
