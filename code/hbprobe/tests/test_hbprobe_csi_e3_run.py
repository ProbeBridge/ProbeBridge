#!/usr/bin/env python3

from contextlib import redirect_stdout
import importlib.util
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock
import zlib


TOOL_PATH = (
    Path(__file__).resolve().parents[1]
    / "tools"
    / "hbprobe_csi_e3_run.py"
)
SPEC = importlib.util.spec_from_file_location("hbprobe_csi_e3_run", TOOL_PATH)
run = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = run
SPEC.loader.exec_module(run)
capture = run.capture


def rle_encode(data):
    encoded = bytearray()
    value = data[0]
    length = 1
    for next_value in data[1:]:
        if next_value == value:
            length += 1
        else:
            encoded.extend((length - 1, value))
            value = next_value
            length = 1
    encoded.extend((length - 1, value))
    return bytes(encoded)


def make_e3_frame(
    group,
    block_id,
    channels,
    trigger,
    source_synthetic=True,
):
    sizes = []
    rle_mask = 0
    payload = bytearray()
    for local_channel in range(4):
        data = channels[group * 4 + local_channel]
        encoded = rle_encode(data)
        if len(encoded) <= 126:
            stored = encoded
            rle_mask |= 1 << local_channel
        else:
            stored = data
        sizes.append(len(stored))
        payload.extend(stored)
        payload.extend(bytes((-len(stored)) % 4))
    frame_words = 3 + len(payload) // 4
    word0 = (
        (0xF7 << 24)
        | (int(trigger) << 23)
        | (int(source_synthetic) << 22)
        | (group << 20)
        | (0xF << 16)
        | block_id
    )
    word1 = (
        (0xE3 << 24)
        | (rle_mask << 20)
        | ((block_id & 3) << 18)
        | (frame_words << 10)
        | sum(sizes)
    )
    word2 = sum(size << (8 * index) for index, size in enumerate(sizes))
    return struct.pack("<III", word0, word1, word2) + bytes(payload)


def make_transport_frame_from_channels(
    block_id,
    channels,
    trigger=False,
    source_synthetic=True,
):
    e3 = (
        make_e3_frame(
            0,
            block_id,
            channels,
            trigger,
            source_synthetic,
        )
        + make_e3_frame(
            1,
            block_id,
            channels,
            trigger,
            source_synthetic,
        )
    )
    return e3 + bytes(capture.CSI_FRAME_BYTES - len(e3))


def make_transport_frame(block_id, channel0, trigger):
    raw = bytes(0x55 if index & 1 else 0xAA for index in range(128))
    channels = (
        channel0,
        raw,
        bytes(128),
        raw,
        bytes((0xF0,)) * 128,
        raw,
        bytes((0xCC,)) * 128,
        raw,
    )
    return make_transport_frame_from_channels(block_id, channels, trigger)


def make_manifest(trigger_seen=True):
    raw = bytearray(capture.MANIFEST_BYTES)
    raw[:4] = capture.MANIFEST_MAGIC
    struct.pack_into("<HHQ", raw, 4, 1, capture.MANIFEST_BYTES, 7)
    struct.pack_into(
        "<BBHHHHHIHH",
        raw,
        16,
        2,
        8,
        run.MANIFEST_FLAG_TRIGGER_SEEN if trigger_seen else 0,
        1,
        1,
        0xFF,
        0,
        capture.SAMPLE_RATE_HZ,
        1024,
        capture.CSI_FRAME_BYTES,
    )
    struct.pack_into("<7I", raw, 36, 4, 1, 1, 1, 0, 2, 0)
    struct.pack_into("<QQQI", raw, 64, 3, 4, 5, 1_000_000_000)
    struct.pack_into("<4I", raw, 92, 0, 0, 0, 0)
    struct.pack_into("<QQ", raw, 108, 5, 100)
    struct.pack_into("<I", raw, 124, zlib.crc32(raw[:124]) & 0xFFFFFFFF)
    return bytes(raw), capture.parse_manifest(bytes(raw))


def make_prlb_block(sequence, flags, slot, generation, frame, manifest=b""):
    payload = manifest + frame
    header = bytearray(
        struct.pack(
            capture.PRLB_FMT,
            0x424C5250,
            1,
            capture.PRLB_HEADER_BYTES,
            flags,
            capture.PRLB_MODE_E3,
            sequence,
            slot,
            capture.PRLB_BLOCK_BYTES,
            len(payload),
            1,
            capture.SAMPLE_RATE_HZ,
            0xFF,
            generation,
            zlib.crc32(payload) & 0xFFFFFFFF,
            0,
        )
    )
    struct.pack_into("<I", header, 60, zlib.crc32(header[:60]) & 0xFFFFFFFF)
    return bytes(header) + payload


def make_fixture(manifest_trigger_seen=True, e3_trigger=None):
    if e3_trigger is None:
        e3_trigger = manifest_trigger_seen
    manifest_raw, manifest = make_manifest(manifest_trigger_seen)
    previous = bytes(128)
    rising = (
        b"\x00" + bytes((0xFF,)) * 127
        if e3_trigger
        else bytes(128)
    )
    frame0 = make_transport_frame(10, previous, False)
    frame1 = make_transport_frame(11, rising, e3_trigger)
    first = make_prlb_block(
        100,
        capture.FLAG_SESSION_START | capture.FLAG_HAS_MANIFEST,
        3,
        3,
        frame0,
        manifest_raw,
    )
    last = make_prlb_block(
        101,
        capture.FLAG_WRAP | capture.FLAG_FINAL | capture.FLAG_STOP
        | capture.FLAG_SESSION_END,
        0,
        4,
        frame1,
    )
    return manifest_raw, manifest, previous, rising, first, last


def make_synthetic_channels():
    return tuple(
        bytes((value,)) * 128
        for value in (
            0xAA,
            0xCC,
            0xF0,
        )
    ) + tuple(
        bytes(
            0xFF if byte_offset & (1 << counter_bit) else 0x00
            for byte_offset in range(128)
        )
        for counter_bit in range(5)
    )


def make_synthetic_fixture(
    *,
    corrupt=False,
    source_synthetic=True,
    cut_edges=False,
):
    manifest_raw, _ = make_manifest(False)
    previous = make_synthetic_channels()
    current = list(make_synthetic_channels())
    if corrupt:
        channel6 = bytearray(current[6])
        channel6[73] ^= 0xFF
        current[6] = bytes(channel6)
    stream = (
        make_e3_frame(
            0,
            0xFFFF,
            previous,
            False,
            source_synthetic,
        )
        + make_e3_frame(
            1,
            0xFFFF,
            previous,
            False,
            source_synthetic,
        )
        + make_e3_frame(
            0,
            0x0000,
            tuple(current),
            False,
            source_synthetic,
        )
        + make_e3_frame(
            1,
            0x0000,
            tuple(current),
            False,
            source_synthetic,
        )
    )
    if cut_edges:
        prefix = list(make_synthetic_channels())
        prefix_channel7 = bytearray(prefix[7])
        prefix_channel7[0] = 0xFF
        prefix[7] = bytes(prefix_channel7)
        suffix = list(make_synthetic_channels())
        suffix_channel0 = bytearray(suffix[0])
        suffix_channel0[0] = 0xAB
        suffix[0] = bytes(suffix_channel0)
        stream = (
            make_e3_frame(
                1,
                0xFFFE,
                tuple(prefix),
                False,
                source_synthetic,
            )
            + stream
            + make_e3_frame(
                0,
                0x0001,
                tuple(suffix),
                False,
                source_synthetic,
            )
        )
    transport = stream + bytes(2 * capture.CSI_FRAME_BYTES - len(stream))
    frame0 = transport[:capture.CSI_FRAME_BYTES]
    frame1 = transport[capture.CSI_FRAME_BYTES:]
    first = make_prlb_block(
        100,
        capture.FLAG_SESSION_START | capture.FLAG_HAS_MANIFEST,
        3,
        3,
        frame0,
        manifest_raw,
    )
    last = make_prlb_block(
        101,
        capture.FLAG_WRAP | capture.FLAG_FINAL | capture.FLAG_STOP
        | capture.FLAG_SESSION_END,
        0,
        4,
        frame1,
    )
    return first, last


class NullLogger:
    def __init__(self):
        self.records = []

    def emit(self, event, **fields):
        self.records.append((event, fields))


def make_run_args():
    return run.build_parser().parse_args(
        [
            "run",
            "--slots",
            "4",
            "--pre-frames",
            "1",
            "--prefill-frames",
            "1",
            "--post-frames",
            "1",
            "--guard-frames",
            "0",
        ]
    )


class CsiE3RunTest(unittest.TestCase):
    def test_firmware_terminates_packet_aligned_payload_with_zlp(self):
        source = (
            Path(__file__).resolve().parents[1]
            / "main"
            / "hbprobe_csi_capture_usb.c"
        ).read_text(encoding="utf-8")
        submit_start = source.index("static bool hbprobe_csi_export_submit_phase")
        process_start = source.index(
            "static bool hbprobe_csi_export_process_completion"
        )
        submit_zlp = source.index(
            "case HBPROBE_CSI_EXPORT_PHASE_ZLP:", submit_start, process_start
        )
        submit_default = source.index("default:", submit_zlp, process_start)
        self.assertIn("data = NULL;", source[submit_zlp:submit_default])
        self.assertIn("bytes = 0U;", source[submit_zlp:submit_default])
        frames_case = source.index(
            "case HBPROBE_CSI_EXPORT_PHASE_FRAMES:",
            process_start,
        )
        completion_check = source.index(
            "endpoint->completed_bytes != endpoint->expected_bytes",
            process_start,
            frames_case,
        )
        self.assertLess(completion_check, frames_case)
        zlp_case = source.index(
            "case HBPROBE_CSI_EXPORT_PHASE_ZLP:", frames_case
        )
        default_case = source.index("default:", zlp_case)
        self.assertIn(
            "endpoint->phase = HBPROBE_CSI_EXPORT_PHASE_ZLP;",
            source[frames_case:zlp_case],
        )
        zlp_completion = source[zlp_case:default_case]
        self.assertIn("s_usb.frames_completed +=", zlp_completion)
        self.assertIn("s_usb.blocks_completed++;", zlp_completion)
        self.assertIn(
            "endpoint->phase = HBPROBE_CSI_EXPORT_PHASE_IDLE;",
            zlp_completion,
        )

    def test_device_selection_requires_unique_bus_and_address(self):
        class FakeHandle:
            def __init__(self):
                self.claimed = []

            def claimInterface(self, interface):
                self.claimed.append(interface)

        class FakeDevice:
            def __init__(self, bus, address):
                self.bus = bus
                self.address = address
                self.handle = FakeHandle()

            def getVendorID(self):
                return capture.VID

            def getProductID(self):
                return capture.PID

            def getBusNumber(self):
                return self.bus

            def getDeviceAddress(self):
                return self.address

            def open(self):
                return self.handle

        class FakeContext:
            def __init__(self):
                self.devices = [FakeDevice(1, 2), FakeDevice(1, 3)]

            def getDeviceList(self, skip_on_error):
                return self.devices

        context = FakeContext()
        ambiguous = run.build_parser().parse_args(["run"])
        with self.assertRaisesRegex(RuntimeError, "multiple HBProbe"):
            run.open_selected_device(context, ambiguous)

        selected_args = run.build_parser().parse_args(
            ["--bus", "1", "--address", "2", "run"]
        )
        selected = run.open_selected_device(context, selected_args)
        self.assertIs(selected, context.devices[0].handle)
        self.assertEqual(selected.claimed, [capture.INTERFACE_LA])

    def test_trigger_timeout_capture_without_trigger_is_still_decoded(self):
        _, _, previous, current, first, last = make_fixture(False)
        export = run.parse_prlb_file(first + last)
        with tempfile.TemporaryDirectory() as temporary:
            summary = run.decode_and_write(
                export,
                Path(temporary),
                decoder_path=None,
                source="offline",
                status=None,
                logger=NullLogger(),
            )

        self.assertFalse(summary["decode"]["trigger_seen"])
        self.assertIsNone(summary["decode"]["trigger"])
        self.assertEqual(
            summary["artifacts"]["channel_bytes"][0],
            len(previous + current),
        )

    def test_requested_synthetic_validates_counter16_pattern_across_wrap(self):
        first, last = make_synthetic_fixture(cut_edges=True)
        export = run.parse_prlb_file(first + last)
        export["requested_source_synthetic"] = True
        logger = NullLogger()
        with tempfile.TemporaryDirectory() as temporary:
            summary = run.decode_and_write(
                export,
                Path(temporary),
                decoder_path=None,
                source="hardware",
                status=None,
                logger=logger,
            )

        self.assertEqual(summary["decode"]["first_block_id"], 0xFFFF)
        self.assertEqual(summary["decode"]["last_block_id"], 0x0000)
        self.assertEqual(
            {
                diagnostic["code"]
                for diagnostic in summary["decode"]["diagnostics"]
            },
            {
                "stream_resync",
                "leading_partial_group",
                "trailing_partial_group",
            },
        )
        validation = summary["decode"]["synthetic_pattern"]
        self.assertEqual(
            validation,
            {
                "status": "passed",
                "pattern": run.SYNTHETIC_PATTERN_NAME,
                "blocks_checked": 2,
                "channels_checked": 8,
                "bytes_checked": 2 * 8 * 128,
            },
        )
        self.assertIn(
            ("synthetic_pattern_validated", validation),
            logger.records,
        )

    def test_requested_synthetic_reports_exact_pattern_mismatch(self):
        first, last = make_synthetic_fixture(corrupt=True)
        export = run.parse_prlb_file(first + last)
        export["requested_source_synthetic"] = True
        with tempfile.TemporaryDirectory() as temporary:
            with self.assertRaisesRegex(
                RuntimeError,
                (
                    "block_id=0x0000 channel=6 byte_offset=73 "
                    "expected=0xff actual=0x00"
                ),
            ):
                run.decode_and_write(
                    export,
                    Path(temporary),
                    decoder_path=None,
                    source="hardware",
                    status=None,
                    logger=NullLogger(),
                )

    def test_external_source_skips_synthetic_pattern_validation(self):
        first, last = make_synthetic_fixture(source_synthetic=False)
        export = run.parse_prlb_file(first + last)
        export["requested_source_synthetic"] = False
        with tempfile.TemporaryDirectory() as temporary:
            summary = run.decode_and_write(
                export,
                Path(temporary),
                decoder_path=None,
                source="hardware",
                status=None,
                logger=NullLogger(),
            )

        self.assertEqual(
            summary["decode"]["synthetic_pattern"],
            {
                "status": "not_checked",
                "pattern": run.SYNTHETIC_PATTERN_NAME,
                "reason": "external_source",
                "blocks_checked": 0,
                "channels_checked": 0,
                "bytes_checked": 0,
            },
        )

    def test_manifest_without_trigger_rejects_e3_trigger_marker(self):
        _, _, _, _, first, last = make_fixture(False, True)
        export = run.parse_prlb_file(first + last)
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary)
            with self.assertRaisesRegex(RuntimeError, "no trigger was seen"):
                run.decode_and_write(
                    export,
                    output,
                    decoder_path=None,
                    source="offline",
                    status=None,
                    logger=NullLogger(),
                )
            self.assertTrue((output / "capture.prlb").is_file())
            self.assertTrue((output / "capture.e3").is_file())
            self.assertTrue((output / "manifest.e3sm").is_file())

    def test_cut_tolerant_decode_rejects_capture_with_no_e3_blocks(self):
        manifest_raw, manifest = make_manifest(False)
        empty_frame = bytes(capture.CSI_FRAME_BYTES)
        first = make_prlb_block(
            100,
            capture.FLAG_SESSION_START | capture.FLAG_HAS_MANIFEST,
            3,
            3,
            empty_frame,
            manifest_raw,
        )
        last = make_prlb_block(
            101,
            capture.FLAG_WRAP | capture.FLAG_FINAL | capture.FLAG_STOP
            | capture.FLAG_SESSION_END,
            0,
            4,
            empty_frame,
        )
        export = run.parse_prlb_file(first + last)
        self.assertEqual(export["manifest"], manifest)
        with tempfile.TemporaryDirectory() as temporary:
            with self.assertRaisesRegex(RuntimeError, "no complete sample blocks"):
                run.decode_and_write(
                    export,
                    Path(temporary),
                    decoder_path=None,
                    source="offline",
                    status=None,
                    logger=NullLogger(),
                )

    def test_offline_cli_creates_log_and_summary(self):
        _, _, _, _, first, last = make_fixture()
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            input_path = root / "input.prlb"
            output_path = root / "decoded"
            input_path.write_bytes(first + last)
            with redirect_stdout(io.StringIO()):
                result = run.main(
                    [
                        "offline",
                        "--input",
                        str(input_path),
                        "--output-dir",
                        str(output_path),
                    ]
                )

            self.assertEqual(result, 0)
            self.assertTrue((output_path / "capture.log").is_file())
            summary = json.loads((output_path / "summary.json").read_text())
            self.assertEqual(summary["source"], "offline")
            self.assertEqual(summary["decode"]["blocks"], 2)

    def test_offline_prlb_writes_complete_decoded_artifacts(self):
        manifest_raw, _, previous, rising, first, last = make_fixture()
        export = run.parse_prlb_file(first + last)
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary)
            summary = run.decode_and_write(
                export,
                output,
                decoder_path=None,
                source="offline",
                status=None,
                logger=NullLogger(),
            )

            self.assertEqual(summary["status"], "ok")
            self.assertEqual(summary["decode"]["blocks"], 2)
            self.assertEqual(
                summary["decode"]["trigger"]["sample_offset"],
                8,
            )
            self.assertEqual(
                (output / "channel0.packed").read_bytes(),
                previous + rising,
            )
            for channel in range(8):
                self.assertEqual(
                    (output / f"channel{channel}.packed").stat().st_size,
                    256,
                )
            self.assertEqual((output / "manifest.e3sm").read_bytes(), manifest_raw)
            self.assertEqual((output / "capture.prlb").read_bytes(), first + last)
            self.assertEqual(
                json.loads((output / "summary.json").read_text())["status"],
                "ok",
            )

    def test_offline_rejects_payload_crc_corruption(self):
        _, _, _, _, first, last = make_fixture()
        corrupted = bytearray(first + last)
        corrupted[-1] ^= 0x01
        with self.assertRaisesRegex(RuntimeError, "payload CRC mismatch"):
            run.parse_prlb_file(bytes(corrupted))

    def test_external_manifest_must_match_in_band_manifest(self):
        _, _, _, _, first, last = make_fixture()
        mismatch = bytearray(make_manifest()[0])
        mismatch[20] ^= 0x01
        with self.assertRaisesRegex(RuntimeError, "E3SM bytes differ"):
            run.parse_prlb_file(first + last, bytes(mismatch))

    def test_handle_flow_uses_a8_a9_ab_ac_ad_and_both_endpoints(self):
        manifest_raw, _, _, _, first, last = make_fixture()
        status_values = {key: 0 for key in capture.STATUS_KEYS}
        status_values.update(
            magic=capture.STATUS_MAGIC,
            version=1,
            size=capture.STATUS_BYTES,
            state=6,
            session_id=7,
            frame_bytes=capture.CSI_FRAME_BYTES,
            slot_count=4,
            export_frame_count=2,
        )
        status_raw = struct.pack(
            capture.STATUS_FMT,
            *(status_values[key] for key in capture.STATUS_KEYS),
        )

        class FakeHandle:
            def __init__(self):
                self.control_requests = []
                self.endpoint_reads = []
                self.read_lengths = []
                self.endpoint_chunks = {
                    capture.EP_IN[0]: [
                        first[:capture.PRLB_HEADER_BYTES],
                        first[
                            capture.PRLB_HEADER_BYTES:
                            capture.PRLB_HEADER_BYTES + capture.MANIFEST_BYTES
                        ],
                        first[
                            capture.PRLB_HEADER_BYTES + capture.MANIFEST_BYTES:
                        ],
                    ],
                    capture.EP_IN[1]: [
                        last[:capture.PRLB_HEADER_BYTES],
                        last[capture.PRLB_HEADER_BYTES:],
                    ],
                }

            def controlWrite(
                self, request_type, request, value, index, payload, timeout
            ):
                self.control_requests.append(("write", request))

            def controlRead(
                self, request_type, request, value, index, length, timeout
            ):
                self.control_requests.append(("read", request))
                if request == capture.REQ_STATUS:
                    return status_raw
                if request == capture.REQ_MANIFEST:
                    return manifest_raw
                raise AssertionError(f"unexpected control request 0x{request:02x}")

            def bulkRead(self, endpoint, length, timeout):
                self.endpoint_reads.append(endpoint)
                self.read_lengths.append(length)
                chunks = self.endpoint_chunks[endpoint]
                return chunks.pop(0) if chunks else b""

        args = make_run_args()
        handle = FakeHandle()
        export, status = run.run_with_handle(handle, args, NullLogger())

        self.assertEqual(
            handle.control_requests,
            [
                ("write", capture.REQ_CONFIG),
                ("write", capture.REQ_START),
                ("read", capture.REQ_STATUS),
                ("read", capture.REQ_MANIFEST),
                ("write", capture.REQ_EXPORT),
            ],
        )
        self.assertEqual(
            handle.endpoint_reads,
            list(capture.EP_IN) * 4,
        )
        self.assertEqual(
            handle.read_lengths,
            [capture.CSI_FRAME_BYTES] * len(handle.endpoint_reads),
        )
        self.assertEqual(status["state"], 6)
        self.assertEqual(len(export["ordered"]), 2)

    def test_legacy_export_without_zlp_uses_bounded_grace(self):
        manifest_raw, manifest, _, _, first, last = make_fixture()

        class FakeHandle:
            def __init__(self):
                self.endpoint_chunks = {
                    capture.EP_IN[0]: [
                        first[:capture.PRLB_HEADER_BYTES],
                        first[
                            capture.PRLB_HEADER_BYTES:
                            capture.PRLB_HEADER_BYTES + capture.MANIFEST_BYTES
                        ],
                        first[
                            capture.PRLB_HEADER_BYTES + capture.MANIFEST_BYTES:
                        ],
                    ],
                    capture.EP_IN[1]: [
                        last[:capture.PRLB_HEADER_BYTES],
                        last[capture.PRLB_HEADER_BYTES:],
                    ],
                }

            def controlWrite(
                self, request_type, request, value, index, payload, timeout
            ):
                pass

            def bulkRead(self, endpoint, length, timeout):
                chunks = self.endpoint_chunks[endpoint]
                if chunks:
                    return chunks.pop(0)
                raise TimeoutError("legacy endpoint has no ZLP")

        logger = NullLogger()
        with (
            mock.patch.object(run, "EXPORT_ZLP_LEGACY_GRACE_S", 0.0),
            mock.patch.object(
                run,
                "_is_usb_timeout",
                side_effect=lambda error: isinstance(error, TimeoutError),
            ),
        ):
            export = run.collect_dual_endpoint_export(
                FakeHandle(),
                manifest_raw,
                manifest,
                export_timeout_s=1.0,
                bulk_timeout_ms=10,
                logger=logger,
            )

        self.assertEqual(len(export["ordered"]), 2)
        self.assertIn("export_legacy_no_zlp", dict(logger.records))

    def test_manifest_mismatch_is_rejected_before_export(self):
        _, manifest = make_manifest()
        status = {
            "version": capture.CAPTURE_VERSION,
            "session_id": manifest["session_id"] + 1,
            "frame_bytes": capture.CSI_FRAME_BYTES,
            "slot_count": manifest["ring_capacity_frames"],
            "export_frame_count": manifest["retained_frame_count"],
            "config_errors": 0,
        }
        with self.assertRaisesRegex(RuntimeError, "status.session_id"):
            run.validate_frozen_session(manifest, status, make_run_args())

    def test_pipeline_fault_rejects_frozen_capture_with_bit_names(self):
        _, manifest = make_manifest()
        pipeline_status = 0x48
        manifest = dict(manifest)
        manifest["flags"] |= capture.MANIFEST_FLAG_DATA_INVALID
        manifest.update(capture.decode_capture_state_flags(
            pipeline_status << capture.FPGA_PIPELINE_STATUS_SHIFT
        ))
        status = {
            "fpga_pipeline_status": pipeline_status,
        }
        with self.assertRaisesRegex(
            run.CaptureSessionError,
            "frame_fifo_underflow,backend_error",
        ) as caught:
            run.validate_frozen_session(manifest, status, make_run_args())
        self.assertIs(caught.exception.capture_status, status)
        self.assertIs(caught.exception.manifest, manifest)

    def test_failed_summary_retains_pipeline_status_and_names(self):
        pipeline_status = 0x81
        status = {
            "state": 7,
            "fpga_pipeline_status": pipeline_status,
            "fpga_pipeline_faults": [
                "csi_error",
                "capture_capacity_stop",
            ],
        }
        error = run.CaptureSessionError(
            "pipeline failed",
            capture_status=status,
        )
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "failed"
            with mock.patch.object(run, "run_hardware", side_effect=error):
                with self.assertRaises(run.CaptureSessionError):
                    run.main([
                        "run",
                        "--output-dir",
                        str(output),
                    ])
            summary = json.loads((output / "summary.json").read_text())
        self.assertEqual(summary["status"], "failed")
        self.assertEqual(
            summary["capture_status"]["fpga_pipeline_status"],
            pipeline_status,
        )
        self.assertEqual(summary["fpga_pipeline"], {
            "status": pipeline_status,
            "faults": [
                "csi_error",
                "capture_capacity_stop",
            ],
        })

    def test_parse_failure_drains_remaining_export_transfers(self):
        manifest_raw, manifest, _, _, first, last = make_fixture()
        bad_first = bytearray(first)
        struct.pack_into("<I", bad_first, 32, 1)

        class FakeHandle:
            def __init__(self):
                self.endpoint_chunks = {
                    capture.EP_IN[0]: [
                        bytes(bad_first[:capture.PRLB_HEADER_BYTES]),
                        first[
                            capture.PRLB_HEADER_BYTES:
                            capture.PRLB_HEADER_BYTES + capture.MANIFEST_BYTES
                        ],
                        first[
                            capture.PRLB_HEADER_BYTES + capture.MANIFEST_BYTES:
                        ],
                    ],
                    capture.EP_IN[1]: [
                        last[:capture.PRLB_HEADER_BYTES],
                        last[capture.PRLB_HEADER_BYTES:],
                    ],
                }

            def controlWrite(
                self, request_type, request, value, index, payload, timeout
            ):
                pass

            def bulkRead(self, endpoint, length, timeout):
                chunks = self.endpoint_chunks[endpoint]
                return chunks.pop(0) if chunks else b""

        handle = FakeHandle()
        logger = NullLogger()
        with self.assertRaisesRegex(RuntimeError, "invalid payload length"):
            run.collect_dual_endpoint_export(
                handle,
                manifest_raw,
                manifest,
                export_timeout_s=1.0,
                bulk_timeout_ms=10,
                logger=logger,
            )

        self.assertTrue(
            all(not chunks for chunks in handle.endpoint_chunks.values())
        )
        cleanup = dict(logger.records)["export_failure_cleanup"]
        self.assertEqual(cleanup["remaining_bytes"], 0)


if __name__ == "__main__":
    unittest.main()
