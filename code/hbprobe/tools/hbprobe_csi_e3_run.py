#!/usr/bin/env python3
"""Run or replay the complete HBProbe CSI E3 capture/export/decode flow."""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import sys
import time
from types import ModuleType
from typing import Any


SCRIPT_PATH = Path(__file__).resolve()
TOOLS_DIR = SCRIPT_PATH.parent


def _load_module(name: str, path: Path) -> ModuleType:
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load Python module from {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    try:
        spec.loader.exec_module(module)
    except Exception:
        sys.modules.pop(name, None)
        raise
    return module


capture = _load_module(
    "_hbprobe_csi_capture_shared",
    TOOLS_DIR / "hbprobe_csi_capture.py",
)

MANIFEST_FLAG_TRIGGER_SEEN = 1 << 0
EXPORT_CLEANUP_TIMEOUT_S = 2.0
EXPORT_ZLP_LEGACY_GRACE_S = 0.25
# Exact frame-sized reads also complete against firmware without block ZLPs.
USB_READ_BYTES = capture.CSI_FRAME_BYTES
SYNTHETIC_PATTERN_NAME = "pb_lv9_synthetic_counter16_cm_20260731"
SYNTHETIC_CHANNEL_COUNT = 8
SYNTHETIC_CHANNEL_BYTES = 128
ARTIFACT_NAMES = (
    "capture.log",
    "summary.json",
    "capture.prlb",
    "capture.e3",
    "manifest.e3sm",
    *(f"channel{channel}.packed" for channel in range(8)),
)


class CaptureSessionError(RuntimeError):
    def __init__(
        self,
        message: str,
        *,
        capture_status: dict | None = None,
        manifest: dict | None = None,
    ):
        super().__init__(message)
        self.capture_status = capture_status
        self.manifest = manifest


def _synthetic_expected_byte(channel: int, byte_offset: int) -> int:
    if channel == 0:
        return 0xAA
    if channel == 1:
        return 0xCC
    if channel == 2:
        return 0xF0
    return 0xFF if byte_offset & (1 << (channel - 3)) else 0x00


def validate_synthetic_pattern(blocks) -> dict:
    bytes_checked = 0
    for block in blocks:
        for channel in range(SYNTHETIC_CHANNEL_COUNT):
            data = block.channel_bytes[channel]
            if data is None:
                raise RuntimeError(
                    "synthetic pattern validation needs all 8 channels: "
                    f"block_id=0x{block.block_id:04x} channel={channel} is disabled"
                )
            if len(data) != SYNTHETIC_CHANNEL_BYTES:
                raise RuntimeError(
                    "synthetic pattern channel length mismatch: "
                    f"block_id=0x{block.block_id:04x} channel={channel} "
                    f"expected={SYNTHETIC_CHANNEL_BYTES} actual={len(data)}"
                )
            for byte_offset, actual in enumerate(data):
                expected = _synthetic_expected_byte(channel, byte_offset)
                if actual != expected:
                    raise RuntimeError(
                        "synthetic pattern mismatch: "
                        f"block_id=0x{block.block_id:04x} channel={channel} "
                        f"byte_offset={byte_offset} "
                        f"expected=0x{expected:02x} actual=0x{actual:02x}"
                    )
                bytes_checked += 1
    return {
        "status": "passed",
        "pattern": SYNTHETIC_PATTERN_NAME,
        "blocks_checked": len(blocks),
        "channels_checked": SYNTHETIC_CHANNEL_COUNT,
        "bytes_checked": bytes_checked,
    }


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def positive_int(value: str) -> int:
    parsed = int(value, 0)
    if parsed <= 0:
        raise argparse.ArgumentTypeError("value must be greater than zero")
    return parsed


def positive_float(value: str) -> float:
    parsed = float(value)
    if parsed <= 0:
        raise argparse.ArgumentTypeError("value must be greater than zero")
    return parsed


class DurableLogger:
    """Append-only JSON log with each record flushed to stable storage."""

    def __init__(self, path: Path):
        self.path = path
        self._stream = path.open("w", encoding="utf-8", newline="\n")

    def emit(self, event: str, **fields: Any) -> None:
        record = {"timestamp_utc": utc_now(), "event": event, **fields}
        self._stream.write(json.dumps(record, sort_keys=True) + "\n")
        self._stream.flush()
        os.fsync(self._stream.fileno())

    def close(self) -> None:
        self._stream.close()

    def __enter__(self) -> "DurableLogger":
        return self

    def __exit__(self, exc_type, exc, traceback) -> None:
        self.close()


def find_decoder_path(explicit: Path | None = None) -> Path:
    candidates = []
    if explicit is not None:
        candidates.append(explicit)
    env_path = os.environ.get("HBPROBE_E3_DECODER")
    if env_path:
        candidates.append(Path(env_path))
    candidates.append(
        SCRIPT_PATH.parents[4]
        / "gw1nlv4qn88_frontend"
        / "integration"
        / "product_csi_8ch_1g_20260719"
        / "scripts"
        / "e3_stream_capture.py"
    )
    for candidate in candidates:
        resolved = candidate.expanduser().resolve()
        if resolved.is_file():
            return resolved
    searched = ", ".join(str(path) for path in candidates)
    raise FileNotFoundError(
        "cannot find frontend e3_stream_capture.py; "
        f"use --decoder-path or HBPROBE_E3_DECODER (searched: {searched})"
    )


def load_decoder(path: Path | None = None) -> tuple[ModuleType, Path]:
    resolved = find_decoder_path(path)
    digest = hashlib.sha256(str(resolved).encode("utf-8")).hexdigest()[:12]
    return _load_module(f"_hbprobe_e3_stream_capture_{digest}", resolved), resolved


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _write_json(path: Path, value: dict) -> None:
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(
        json.dumps(value, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    temporary.replace(path)


def prepare_output_dir(
    requested: Path | None,
    *,
    overwrite: bool,
) -> Path:
    if requested is None:
        stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
        requested = Path.cwd() / f"e3_capture_{stamp}"
    output_dir = requested.expanduser().resolve()
    if output_dir.exists() and any(output_dir.iterdir()) and not overwrite:
        raise FileExistsError(
            f"output directory is not empty: {output_dir}; use --overwrite"
        )
    output_dir.mkdir(parents=True, exist_ok=True)
    if overwrite:
        for name in ARTIFACT_NAMES:
            artifact = output_dir / name
            if artifact.is_file() or artifact.is_symlink():
                artifact.unlink()
            elif artifact.exists():
                raise IsADirectoryError(
                    f"expected output artifact is a directory: {artifact}"
                )
    return output_dir


def parse_prlb_file(
    raw: bytes,
    manifest_override: bytes | None = None,
) -> dict:
    parser = capture.EndpointParser(0)
    parsed = parser.feed(raw)
    if parser.resync_bytes:
        raise RuntimeError(
            f"offline PRLB input needed {parser.resync_bytes} resync bytes"
        )
    if parser.carry:
        raise RuntimeError(
            f"offline PRLB input ends with {len(parser.carry)} incomplete bytes"
        )

    blocks = {}
    for block in parsed:
        sequence = block["sequence"]
        if sequence in blocks:
            raise RuntimeError(f"duplicate PRLB sequence {sequence}")
        blocks[sequence] = block
    if not blocks:
        raise RuntimeError("offline PRLB input contains no complete blocks")

    starts = [
        block for block in blocks.values()
        if block["flags"] & capture.FLAG_SESSION_START
    ]
    ends = [
        block for block in blocks.values()
        if block["flags"] & capture.FLAG_SESSION_END
    ]
    if len(starts) != 1 or len(ends) != 1:
        raise RuntimeError("offline PRLB input needs one SESSION_START and SESSION_END")

    first = starts[0]
    in_band_manifest = None
    if first["flags"] & capture.FLAG_HAS_MANIFEST:
        if len(first["payload"]) < capture.MANIFEST_BYTES:
            raise RuntimeError("first PRLB block has a truncated in-band E3SM")
        in_band_manifest = first["payload"][:capture.MANIFEST_BYTES]
    if manifest_override is not None and in_band_manifest is not None:
        if manifest_override != in_band_manifest:
            raise RuntimeError("offline and in-band E3SM bytes differ")
    manifest_raw = (
        manifest_override
        if manifest_override is not None
        else in_band_manifest
    )
    if manifest_raw is None:
        raise RuntimeError("offline PRLB input has no E3SM manifest")

    manifest = capture.parse_manifest(manifest_raw)
    end_sequence = ends[0]["sequence"]
    stream, ordered = capture.assemble_export(
        manifest_raw,
        manifest,
        blocks,
        end_sequence,
    )
    canonical_prlb = b"".join(
        block["header_raw"] + block["payload"] for block in ordered
    )
    return {
        "manifest_raw": manifest_raw,
        "manifest": manifest,
        "stream": stream,
        "ordered": ordered,
        "prlb": canonical_prlb,
        "endpoint_resync_bytes": {"offline": parser.resync_bytes},
    }


def _is_usb_timeout(exc: BaseException) -> bool:
    return (
        capture.usb1 is not None
        and isinstance(exc, capture.usb1.USBErrorTimeout)
    )


def bounded_timeout_ms(deadline: float, requested_ms: int) -> int:
    remaining_ms = int((deadline - time.monotonic()) * 1000)
    if remaining_ms <= 0:
        return 0
    return max(1, min(requested_ms, remaining_ms))


def expected_export_wire_bytes(manifest: dict) -> int:
    remaining = manifest["retained_frame_count"]
    generation = manifest["retained_first_generation"]
    capacity = manifest["ring_capacity_frames"]
    blocks = 0
    while remaining:
        slot = generation % capacity
        frame_count = min(4, remaining, capacity - slot)
        blocks += 1
        generation += frame_count
        remaining -= frame_count
    return (
        manifest["retained_frame_count"] * capture.CSI_FRAME_BYTES
        + blocks * capture.PRLB_HEADER_BYTES
        + capture.MANIFEST_BYTES
    )


def drain_failed_export(
    handle,
    *,
    remaining_bytes: int,
    bulk_timeout_ms: int,
) -> dict:
    drained = 0
    deadline = time.monotonic() + EXPORT_CLEANUP_TIMEOUT_S
    while remaining_bytes > 0 and time.monotonic() < deadline:
        progress = False
        for endpoint in capture.EP_IN:
            timeout_ms = bounded_timeout_ms(deadline, bulk_timeout_ms)
            if timeout_ms == 0:
                break
            try:
                chunk = bytes(
                    handle.bulkRead(
                        endpoint,
                        USB_READ_BYTES,
                        timeout=timeout_ms,
                    )
                )
            except Exception as exc:
                if _is_usb_timeout(exc):
                    continue
                return {
                    "drained_bytes": drained,
                    "remaining_bytes": remaining_bytes,
                    "error": f"{type(exc).__name__}: {exc}",
                }
            if chunk:
                progress = True
                drained += len(chunk)
                remaining_bytes = max(0, remaining_bytes - len(chunk))
        if not progress:
            time.sleep(min(0.001, max(0.0, deadline - time.monotonic())))
    return {
        "drained_bytes": drained,
        "remaining_bytes": remaining_bytes,
        "error": None,
    }


def collect_dual_endpoint_export(
    handle,
    manifest_raw: bytes,
    manifest: dict,
    *,
    export_timeout_s: float,
    bulk_timeout_ms: int,
    logger: DurableLogger,
) -> dict:
    first_sequence = manifest["first_prlb_sequence"]
    expected_wire_bytes = expected_export_wire_bytes(manifest)
    capture.control_write(handle, capture.REQ_EXPORT, value=2)
    wire_bytes_received = 0
    try:
        logger.emit(
            "export_started",
            request=f"0x{capture.REQ_EXPORT:02x}",
            endpoints=[f"0x{ep:02x}" for ep in capture.EP_IN],
            expected_wire_bytes=expected_wire_bytes,
        )

        parsers = {
            endpoint: capture.EndpointParser(endpoint)
            for endpoint in capture.EP_IN
        }
        blocks = {}
        end_sequence = None
        endpoint_used = {endpoint: False for endpoint in capture.EP_IN}
        endpoint_zlp_seen = {endpoint: False for endpoint in capture.EP_IN}
        any_zlp_observed = False
        terminal_ready_at = None
        started = time.monotonic()
        deadline = started + export_timeout_s
        while time.monotonic() < deadline:
            progress = False
            for endpoint in capture.EP_IN:
                timeout_ms = bounded_timeout_ms(deadline, bulk_timeout_ms)
                if timeout_ms == 0:
                    break
                try:
                    chunk = bytes(
                        handle.bulkRead(
                            endpoint,
                            USB_READ_BYTES,
                            timeout=timeout_ms,
                        )
                    )
                except Exception as exc:
                    if _is_usb_timeout(exc):
                        continue
                    raise
                if not chunk:
                    if endpoint_used[endpoint] and not endpoint_zlp_seen[endpoint]:
                        endpoint_zlp_seen[endpoint] = True
                        any_zlp_observed = True
                        progress = True
                    continue
                progress = True
                wire_bytes_received += len(chunk)
                for block in parsers[endpoint].feed(chunk):
                    endpoint_used[endpoint] = True
                    endpoint_zlp_seen[endpoint] = False
                    sequence = block["sequence"]
                    if sequence in blocks:
                        raise RuntimeError(f"duplicate PRLB sequence {sequence}")
                    blocks[sequence] = block
                    if block["flags"] & capture.FLAG_SESSION_END:
                        if end_sequence is not None and end_sequence != sequence:
                            raise RuntimeError("multiple SESSION_END sequences")
                        end_sequence = sequence
            terminal_complete = False
            if end_sequence is not None:
                if end_sequence < first_sequence:
                    raise RuntimeError("SESSION_END precedes this session")
                terminal_complete = all(
                    sequence in blocks
                    for sequence in range(first_sequence, end_sequence + 1)
                )
                if terminal_complete and all(
                    endpoint_zlp_seen[endpoint]
                    for endpoint in capture.EP_IN
                    if endpoint_used[endpoint]
                ):
                    break
            if terminal_complete:
                now = time.monotonic()
                if terminal_ready_at is None:
                    terminal_ready_at = now
                if (
                    not any_zlp_observed
                    and now - terminal_ready_at >= EXPORT_ZLP_LEGACY_GRACE_S
                ):
                    logger.emit(
                        "export_legacy_no_zlp",
                        grace_seconds=EXPORT_ZLP_LEGACY_GRACE_S,
                        endpoints=[
                            f"0x{endpoint:02x}"
                            for endpoint in capture.EP_IN
                            if endpoint_used[endpoint]
                            and not endpoint_zlp_seen[endpoint]
                        ],
                    )
                    break
            else:
                terminal_ready_at = None
            if wire_bytes_received >= expected_wire_bytes and not terminal_complete:
                raise RuntimeError(
                    "received the complete expected USB byte count without a "
                    "contiguous SESSION_END"
                )
            if not progress:
                time.sleep(min(0.001, max(0.0, deadline - time.monotonic())))
        else:
            raise RuntimeError("timed out waiting for complete dual-endpoint export")

        resync = {
            f"0x{endpoint:02x}": parser.resync_bytes
            for endpoint, parser in parsers.items()
        }
        if any(resync.values()):
            raise RuntimeError(
                f"USB endpoint PRLB resynchronization occurred: {resync}"
            )
        incomplete = {
            f"0x{endpoint:02x}": len(parser.carry)
            for endpoint, parser in parsers.items()
            if parser.carry
        }
        if incomplete:
            raise RuntimeError(
                f"USB endpoints end with incomplete PRLB bytes: {incomplete}"
            )
        if wire_bytes_received != expected_wire_bytes:
            raise RuntimeError(
                "USB export byte count mismatch: "
                f"{wire_bytes_received} != {expected_wire_bytes}"
            )

        stream, ordered = capture.assemble_export(
            manifest_raw,
            manifest,
            blocks,
            end_sequence,
        )
        elapsed = max(time.monotonic() - started, 1e-9)
        canonical_prlb = b"".join(
            block["header_raw"] + block["payload"] for block in ordered
        )
        logger.emit(
            "export_complete",
            blocks=len(ordered),
            e3_bytes=len(stream),
            elapsed_seconds=elapsed,
            mebibytes_per_second=len(canonical_prlb) / elapsed / (1024 * 1024),
        )
        return {
            "manifest_raw": manifest_raw,
            "manifest": manifest,
            "stream": stream,
            "ordered": ordered,
            "prlb": canonical_prlb,
            "endpoint_resync_bytes": resync,
            "export_elapsed_seconds": elapsed,
        }
    except Exception:
        cleanup = drain_failed_export(
            handle,
            remaining_bytes=max(0, expected_wire_bytes - wire_bytes_received),
            bulk_timeout_ms=bulk_timeout_ms,
        )
        logger.emit("export_failure_cleanup", **cleanup)
        raise


def wait_for_frozen(
    handle,
    *,
    timeout_s: float,
    interval_ms: int,
    logger: DurableLogger,
) -> dict:
    deadline = time.monotonic() + timeout_s
    previous_state = None
    while True:
        status = capture.read_status(handle)
        if status["state"] != previous_state:
            logger.emit(
                "capture_state",
                state=status["state_name"],
                state_id=status["state"],
                last_error=status["last_error"],
            )
            previous_state = status["state"]
        if status["state"] == 7:
            raise CaptureSessionError(
                "P4 capture entered error state "
                f"(last_error={status['last_error']}, "
                f"fpga_pipeline_status=0x{status['fpga_pipeline_status']:02x})",
                capture_status=status,
            )
        if status["state"] == 6:
            return status
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RuntimeError("capture poll timed out before FROZEN")
        time.sleep(min(interval_ms / 1000.0, remaining))


def validate_frozen_session(manifest: dict, status: dict, args) -> None:
    status_pipeline = status.get("fpga_pipeline_status", 0)
    manifest_pipeline = manifest.get("fpga_pipeline_status", 0)
    if status_pipeline != 0 or manifest_pipeline != 0:
        pipeline_status = status_pipeline | manifest_pipeline
        faults = capture.decode_capture_state_flags(
            pipeline_status << capture.FPGA_PIPELINE_STATUS_SHIFT
        )["fpga_pipeline_faults"]
        raise CaptureSessionError(
            "FPGA capture pipeline fault "
            f"(status=0x{status_pipeline:02x}, "
            f"manifest=0x{manifest_pipeline:02x}, "
            f"faults={','.join(faults) or 'unknown'})",
            capture_status=status,
            manifest=manifest,
        )
    if manifest["flags"] & capture.MANIFEST_FLAG_DATA_INVALID:
        raise CaptureSessionError(
            "capture manifest marks the session DATA_INVALID",
            capture_status=status,
            manifest=manifest,
        )
    if manifest["retained_frame_count"] == 0:
        raise RuntimeError("capture manifest retains no CSI transport frames")

    expected_manifest = {
        "sample_rate_hz": args.sample_rate_hz,
        "channel_enable": args.channels,
        "trigger_mode": args.trigger,
        "trigger_mask": args.trigger_mask,
        "trigger_value": args.trigger_value,
        "ring_capacity_frames": args.slots,
        "pre_trigger_frames": args.pre_frames,
        "prefill_frames": args.prefill_frames,
        "post_trigger_frames": args.post_frames,
        "stop_guard_frames": args.guard_frames,
        "lane_rate_bps": args.lane_rate_mbps * 1_000_000,
    }
    mismatches = [
        f"{key}={manifest[key]!r}, expected {expected!r}"
        for key, expected in expected_manifest.items()
        if manifest[key] != expected
    ]
    expected_status = {
        "version": capture.CAPTURE_VERSION,
        "session_id": manifest["session_id"],
        "frame_bytes": capture.CSI_FRAME_BYTES,
        "slot_count": manifest["ring_capacity_frames"],
        "export_frame_count": manifest["retained_frame_count"],
        "config_errors": 0,
    }
    mismatches.extend(
        f"status.{key}={status[key]!r}, expected {expected!r}"
        for key, expected in expected_status.items()
        if status[key] != expected
    )
    if mismatches:
        raise RuntimeError(
            "frozen status/config does not match E3SM: " + "; ".join(mismatches)
        )


def run_with_handle(handle, args, logger: DurableLogger) -> tuple[dict, dict]:
    config_payload = capture.pack_config(args)
    started = False
    frozen = False
    try:
        capture.control_write(handle, capture.REQ_CONFIG, config_payload)
        logger.emit(
            "capture_configured",
            request=f"0x{capture.REQ_CONFIG:02x}",
            bytes=len(config_payload),
            channels=f"0x{args.channels:02x}",
        )
        started = True
        capture.control_write(handle, capture.REQ_START)
        logger.emit("capture_started", request=f"0x{capture.REQ_START:02x}")
        status = wait_for_frozen(
            handle,
            timeout_s=args.poll_timeout_s,
            interval_ms=args.poll_interval_ms,
            logger=logger,
        )
        frozen = True
        manifest_raw, manifest = capture.read_manifest(handle)
        logger.emit(
            "manifest_read",
            request=f"0x{capture.REQ_MANIFEST:02x}",
            session_id=manifest["session_id"],
            retained_frames=manifest["retained_frame_count"],
        )
        validate_frozen_session(manifest, status, args)
        export = collect_dual_endpoint_export(
            handle,
            manifest_raw,
            manifest,
            export_timeout_s=args.export_timeout_s,
            bulk_timeout_ms=args.bulk_timeout_ms,
            logger=logger,
        )
        export["requested_source_synthetic"] = args.source == "synthetic"
        return export, status
    except Exception:
        if started and not frozen:
            try:
                capture.control_write(handle, capture.REQ_STOP)
                logger.emit(
                    "capture_stop_requested_after_error",
                    request=f"0x{capture.REQ_STOP:02x}",
                )
            except Exception as stop_exc:
                logger.emit(
                    "capture_stop_failed",
                    error=f"{type(stop_exc).__name__}: {stop_exc}",
                )
        raise


def open_selected_device(context, args):
    matches = []
    for device in context.getDeviceList(skip_on_error=True):
        try:
            if (
                device.getVendorID() != args.vid
                or device.getProductID() != args.pid
            ):
                continue
            bus = device.getBusNumber()
            address = device.getDeviceAddress()
        except Exception:
            continue
        if args.bus is not None and bus != args.bus:
            continue
        if args.address is not None and address != args.address:
            continue
        matches.append((bus, address, device))

    selector = f"{args.vid:04x}:{args.pid:04x}"
    if args.bus is not None:
        selector += f" bus {args.bus}"
    if args.address is not None:
        selector += f" address {args.address}"
    if not matches:
        raise RuntimeError(f"HBProbe {selector} not found")
    if len(matches) != 1:
        locations = ", ".join(
            f"bus {bus} address {address}"
            for bus, address, _ in matches
        )
        raise RuntimeError(
            f"multiple HBProbe devices match {selector}: {locations}; "
            "select one with --bus and --address"
        )

    handle = matches[0][2].open()
    try:
        handle.claimInterface(capture.INTERFACE_LA)
    except Exception:
        close = getattr(handle, "close", None)
        if close is not None:
            try:
                close()
            except Exception:
                pass
        raise
    return handle


def run_hardware(args, logger: DurableLogger) -> tuple[dict, dict]:
    if capture.usb1 is None:
        raise RuntimeError(
            "python-libusb1 is required for device access: "
            "python -m pip install libusb1"
        )
    with capture.usb1.USBContext() as context:
        handle = open_selected_device(context, args)
        primary_error = False
        try:
            return run_with_handle(handle, args, logger)
        except BaseException:
            primary_error = True
            raise
        finally:
            cleanup_error = None
            try:
                handle.releaseInterface(capture.INTERFACE_LA)
            except Exception as exc:
                cleanup_error = exc
                logger.emit(
                    "usb_release_failed",
                    error=f"{type(exc).__name__}: {exc}",
                )
            close = getattr(handle, "close", None)
            if close is not None:
                try:
                    close()
                except Exception as exc:
                    if cleanup_error is None:
                        cleanup_error = exc
                    logger.emit(
                        "usb_close_failed",
                        error=f"{type(exc).__name__}: {exc}",
                    )
            if cleanup_error is not None and not primary_error:
                raise cleanup_error


def decode_and_write(
    export: dict,
    output_dir: Path,
    *,
    decoder_path: Path | None,
    source: str,
    status: dict | None,
    logger: DurableLogger,
) -> dict:
    manifest = export["manifest"]
    prlb_path = output_dir / "capture.prlb"
    e3_path = output_dir / "capture.e3"
    manifest_path = output_dir / "manifest.e3sm"
    prlb_path.write_bytes(export["prlb"])
    e3_path.write_bytes(export["stream"])
    manifest_path.write_bytes(export["manifest_raw"])
    logger.emit(
        "raw_artifacts_written",
        prlb_bytes=len(export["prlb"]),
        e3_bytes=len(export["stream"]),
    )

    decoder, resolved_decoder = load_decoder(decoder_path)
    config = decoder.SessionConfig(
        manifest["trigger_mode"],
        manifest["trigger_mask"],
        manifest["trigger_value"],
        manifest["channel_enable"],
        manifest["sample_rate_hz"],
    )
    logger.emit("decode_started", decoder_path=str(resolved_decoder))
    session = decoder.decode_capture(
        (export["stream"],),
        config,
        cut_tolerant=True,
    )
    if not session.blocks:
        raise RuntimeError("E3 decode produced no complete sample blocks")
    requested_source = export.get("requested_source_synthetic")
    if (
        requested_source is not None
        and session.blocks[0].source_synthetic != requested_source
    ):
        raise RuntimeError(
            "E3 source_synthetic does not match the requested input source"
        )

    if requested_source is True:
        synthetic_pattern = validate_synthetic_pattern(session.blocks)
        logger.emit("synthetic_pattern_validated", **synthetic_pattern)
    else:
        synthetic_pattern = {
            "status": "not_checked",
            "pattern": SYNTHETIC_PATTERN_NAME,
            "reason": (
                "external_source"
                if requested_source is False
                else "source_request_unavailable"
            ),
            "blocks_checked": 0,
            "channels_checked": 0,
            "bytes_checked": 0,
        }

    trigger_seen = bool(manifest["flags"] & MANIFEST_FLAG_TRIGGER_SEEN)
    trigger_blocks = [
        block.block_id for block in session.blocks if block.trigger_block
    ]
    if not trigger_seen and trigger_blocks:
        raise RuntimeError(
            "E3SM says no trigger was seen, but E3 marks trigger block(s): "
            + ", ".join(f"0x{block_id:04x}" for block_id in trigger_blocks)
        )

    trigger = None
    if trigger_seen:
        location = session.locate_trigger()
        trigger = {
            "mode": location.mode.value,
            "block_id": location.block_id,
            "sample_offset": location.sample_offset,
            "session_sample_index": location.session_sample_index,
            "sample_word": location.sample_word,
            "time_seconds": location.time_seconds,
        }

    channel_paths = []
    channel_sizes = []
    for channel in range(decoder.CHANNEL_COUNT):
        packed = b"".join(
            block.channel_bytes[channel] or b""
            for block in session.blocks
        )
        channel_path = output_dir / f"channel{channel}.packed"
        channel_path.write_bytes(packed)
        channel_paths.append(channel_path.name)
        channel_sizes.append(len(packed))

    diagnostics = [
        {
            "code": item.code,
            "message": item.message,
            "stream_offset": item.stream_offset,
            "frame_index": item.frame_index,
        }
        for item in session.diagnostics
    ]
    total_samples = len(session.blocks) * decoder.SAMPLES_PER_BLOCK
    elapsed = export.get("export_elapsed_seconds")
    summary = {
        "schema_version": 1,
        "status": "ok",
        "source": source,
        "completed_utc": utc_now(),
        "decoder_path": str(resolved_decoder),
        "manifest": manifest,
        "capture_status": status,
        "transport": {
            "prlb_blocks": len(export["ordered"]),
            "prlb_bytes": len(export["prlb"]),
            "e3_bytes": len(export["stream"]),
            "first_sequence": export["ordered"][0]["sequence"],
            "last_sequence": export["ordered"][-1]["sequence"],
            "endpoint_resync_bytes": export["endpoint_resync_bytes"],
            "export_elapsed_seconds": elapsed,
            "mebibytes_per_second": (
                len(export["prlb"]) / elapsed / (1024 * 1024)
                if elapsed
                else None
            ),
            "prlb_sha256": _sha256(export["prlb"]),
            "e3_sha256": _sha256(export["stream"]),
        },
        "decode": {
            "frames": len(session.frames),
            "blocks": len(session.blocks),
            "samples_per_enabled_channel": total_samples,
            "trigger_seen": trigger_seen,
            "source_synthetic": (
                session.blocks[0].source_synthetic if session.blocks else None
            ),
            "first_block_id": (
                session.blocks[0].block_id if session.blocks else None
            ),
            "last_block_id": (
                session.blocks[-1].block_id if session.blocks else None
            ),
            "trigger": trigger,
            "diagnostics": diagnostics,
            "synthetic_pattern": synthetic_pattern,
        },
        "artifacts": {
            "prlb": prlb_path.name,
            "e3": e3_path.name,
            "manifest": manifest_path.name,
            "channels": channel_paths,
            "channel_bytes": channel_sizes,
            "log": "capture.log",
        },
    }
    _write_json(output_dir / "summary.json", summary)
    logger.emit(
        "decode_complete",
        frames=len(session.frames),
        blocks=len(session.blocks),
        samples_per_enabled_channel=total_samples,
        diagnostics=len(diagnostics),
    )
    return summary


def add_output_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--overwrite", action="store_true")
    parser.add_argument("--decoder-path", type=Path)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vid", type=capture.parse_int, default=capture.VID)
    parser.add_argument("--pid", type=capture.parse_int, default=capture.PID)
    parser.add_argument("--bus", type=capture.parse_int)
    parser.add_argument("--address", type=capture.parse_int)
    subparsers = parser.add_subparsers(dest="command", required=True)

    run = subparsers.add_parser(
        "run",
        help="configure, capture, export over two endpoints, and decode",
    )
    capture.add_config_arguments(run)
    add_output_arguments(run)
    run.add_argument("--poll-timeout-s", type=positive_float, default=60.0)
    run.add_argument("--poll-interval-ms", type=positive_int, default=100)
    run.add_argument("--export-timeout-s", type=positive_float, default=60.0)
    run.add_argument("--bulk-timeout-ms", type=positive_int, default=50)

    offline = subparsers.add_parser(
        "offline",
        help="validate and decode a previously saved canonical PRLB stream",
    )
    offline.add_argument("--input", type=Path, required=True)
    offline.add_argument("--manifest-input", type=Path)
    add_output_arguments(offline)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    output_dir = prepare_output_dir(
        args.output_dir,
        overwrite=args.overwrite,
    )
    with DurableLogger(output_dir / "capture.log") as logger:
        logger.emit("run_started", command=args.command)
        try:
            if args.command == "run":
                export, status = run_hardware(args, logger)
                source = "hardware"
            else:
                manifest_override = (
                    args.manifest_input.read_bytes()
                    if args.manifest_input is not None
                    else None
                )
                export = parse_prlb_file(
                    args.input.read_bytes(),
                    manifest_override,
                )
                status = None
                source = "offline"
                logger.emit(
                    "offline_prlb_loaded",
                    input=str(args.input.resolve()),
                    bytes=args.input.stat().st_size,
                )
            summary = decode_and_write(
                export,
                output_dir,
                decoder_path=args.decoder_path,
                source=source,
                status=status,
                logger=logger,
            )
            logger.emit("run_complete", summary=str(output_dir / "summary.json"))
        except Exception as exc:
            artifacts = {"log": "capture.log"}
            for key, name in (
                ("prlb", "capture.prlb"),
                ("e3", "capture.e3"),
                ("manifest", "manifest.e3sm"),
            ):
                if (output_dir / name).is_file():
                    artifacts[key] = name
            failure = {
                "schema_version": 1,
                "status": "failed",
                "source": "hardware" if args.command == "run" else "offline",
                "completed_utc": utc_now(),
                "error": f"{type(exc).__name__}: {exc}",
                "artifacts": artifacts,
            }
            capture_status = getattr(exc, "capture_status", None)
            manifest = getattr(exc, "manifest", None)
            if capture_status is not None:
                failure["capture_status"] = capture_status
            if manifest is not None:
                failure["manifest"] = manifest
            pipeline_status = 0
            if capture_status is not None:
                pipeline_status |= capture_status.get(
                    "fpga_pipeline_status", 0
                )
            if manifest is not None:
                pipeline_status |= manifest.get("fpga_pipeline_status", 0)
            if pipeline_status != 0:
                decoded = capture.decode_capture_state_flags(
                    pipeline_status << capture.FPGA_PIPELINE_STATUS_SHIFT
                )
                failure["fpga_pipeline"] = {
                    "status": pipeline_status,
                    "faults": decoded["fpga_pipeline_faults"],
                }
            _write_json(output_dir / "summary.json", failure)
            logger.emit("run_failed", error=failure["error"])
            raise
    print(json.dumps(summary, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"error: {type(error).__name__}: {error}", file=sys.stderr)
        raise SystemExit(1)
