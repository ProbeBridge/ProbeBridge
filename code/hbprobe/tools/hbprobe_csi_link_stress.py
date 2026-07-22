#!/usr/bin/env python3
"""Run an FPGA-to-ESP32-P4 CSI-2 link soak test.

The default profile matches the frozen F7 transmitter image:

* two CSI-2 data lanes at 1,000 Mbps/lane
* RAW8, 1920 bytes/line, 546 lines/frame
* deterministic 8-bit incrementing payload on every line

The P4 stress worker recycles PSRAM DMA buffers immediately.  CSI packet
CRC/ECC/status registers provide link-integrity coverage; the stress worker
does not compare every received payload byte in software.
"""

import argparse
import csv
import hashlib
import os
import subprocess
import sys
import time
from contextlib import contextmanager
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path

import hbprobe_csi_rx_smoke as csi
import hbprobe_fpga_spi as fpga


EXPECTED_FPGA_VERSION = 0xC7
EXPECTED_FPGA_BUILD_ID = 0xF7
EXPECTED_BITSTREAM_SHA256 = (
    "0dd699e1603cb975d24995504b7af4226ce8682f61fe66e4d7fe554b296fc0bb"
)

LANE_RATE_MBPS = 1000
LANES = 2
H_RES = 1920
V_RES = 546
FRAME_BYTES = H_RES * V_RES
BYTE_CLOCK_KHZ = 125_000
DATA_TYPE_RAW8 = 0x2A
FRAME_GAP_CLOCK_HZ = 50_000_000
DEFAULT_FRAME_GAP_TICKS = 10000
DEFAULT_MIN_PAYLOAD_MBPS = 1700.0
FPGA_CTRL_IDLE = 0x04
FPGA_CTRL_CONTINUOUS = 0x05
FPGA_CTRL_FINISH_CURRENT = 0x07
P4_BASE_STATUS_VERSION = 5
P4_STRESS_STATUS_VERSION = 2
CSI_BRIDGE_ERROR_MASK = 0x1F

TOOLS_DIR = Path(__file__).resolve().parent
PROBEBRIDGE_ROOT = Path(__file__).resolve().parents[3]
HBPN_ROOT = Path(__file__).resolve().parents[4]
DEFAULT_OUTPUT_DIR = PROBEBRIDGE_ROOT / "capture" / "csi_link_stress"
DEFAULT_BITSTREAM = (
    HBPN_ROOT
    / "gw1nlv4qn88_frontend"
    / "integration"
    / "paused_csi_20260711_from_product_stage_a_osr8_only"
    / "reports"
    / "csi_custom_tx_experiments"
    / "build_f7_custom_2lane_1000m_sys_framegap"
    / "f7_1000m_sysgap_timing_clean.fs"
)
DEFAULT_PROGRAMMER = (
    HBPN_ROOT
    / "gw1nlv4qn88_frontend"
    / "skill"
    / "program_gowin_gw1n_ram_openocd.py"
)

DIAG_ERROR_FIELDS = (
    "csi_host_int_st_main",
    "csi_host_int_st_phy_fatal",
    "csi_host_int_st_pkt_fatal",
    "csi_host_int_st_phy",
    "csi_host_int_st_bndry_frame_fatal",
    "csi_host_int_st_seq_frame_fatal",
    "csi_host_int_st_crc_frame_fatal",
    "csi_host_int_st_pld_crc_fatal",
    "csi_host_int_st_data_id",
    "csi_host_int_st_ecc_corrected",
    "csi_brg_int_st",
)

CSV_FIELDS = (
    "run_id",
    "timestamp_utc",
    "event",
    "result",
    "detail",
    "window",
    "host_elapsed_s",
    "interval_s",
    "frames_total",
    "frames_delta",
    "bytes_total",
    "bytes_delta",
    "payload_mbps_interval",
    "payload_mbps_total",
    "physical_utilization_pct",
    "last_received_size",
    "receiver_error_events",
    "sticky_indicator_bits",
    "p4_state",
    "p4_active",
    "p4_last_error",
    "p4_task_errors",
    "p4_task_error_delta",
    "p4_timeouts",
    "p4_timeout_delta",
    "dropped_frames",
    "dropped_delta",
    "buffer_starvation",
    "starvation_delta",
    "ring_buffers",
    "ring_in_use",
    "ring_high_watermark",
    "startup_discard_clear_count",
    "csi_host_int_st_main",
    "csi_host_int_st_phy_fatal",
    "csi_host_int_st_pkt_fatal",
    "csi_host_int_st_phy",
    "csi_host_int_st_bndry_frame_fatal",
    "csi_host_int_st_seq_frame_fatal",
    "csi_host_int_st_crc_frame_fatal",
    "csi_host_int_st_pld_crc_fatal",
    "csi_host_int_st_data_id",
    "csi_host_int_st_ecc_corrected",
    "csi_brg_int_raw",
    "csi_brg_int_st",
    "fpga_version",
    "fpga_build_id",
    "fpga_ctrl",
    "fpga_status",
    "fpga_frame_count16",
    "fpga_payload_underflow",
    "usb_poll_errors",
    "low_rate_windows",
    "no_progress_windows",
    "lane_rate_mbps",
    "lanes",
    "h_res",
    "v_res",
    "frame_bytes",
    "frame_gap_ticks",
    "pattern",
    "reference_fs_sha256",
)


def utc_timestamp():
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def parse_int(value):
    return int(value, 0)


def positive_float(value):
    parsed = float(value)
    if parsed <= 0:
        raise argparse.ArgumentTypeError("must be greater than zero")
    return parsed


def nonnegative_float(value):
    parsed = float(value)
    if parsed < 0:
        raise argparse.ArgumentTypeError("must be zero or greater")
    return parsed


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


@contextmanager
def prevent_system_sleep(enabled):
    if not enabled or os.name != "nt":
        yield
        return

    import ctypes

    es_continuous = 0x80000000
    es_system_required = 0x00000001
    kernel32 = ctypes.windll.kernel32
    if kernel32.SetThreadExecutionState(es_continuous | es_system_required) == 0:
        raise RuntimeError("SetThreadExecutionState failed")
    try:
        yield
    finally:
        kernel32.SetThreadExecutionState(es_continuous)


class DurableLogger:
    def __init__(self, output_dir, prefix="csi_2lane_1g_stress"):
        output_dir.mkdir(parents=True, exist_ok=True)
        stamp = datetime.now().astimezone().strftime("%Y%m%d_%H%M%S")
        self.run_id = f"{stamp}_{os.getpid()}"
        base = output_dir / f"{prefix}_{self.run_id}"
        self.text_path = base.with_suffix(".log")
        self.csv_path = base.with_suffix(".csv")
        self._text = self.text_path.open("x", encoding="utf-8", buffering=1)
        try:
            self._csv_file = self.csv_path.open(
                "x", encoding="utf-8", newline="", buffering=1
            )
        except BaseException:
            self._text.close()
            raise
        self._writer = csv.DictWriter(
            self._csv_file, fieldnames=CSV_FIELDS, extrasaction="ignore"
        )
        self._writer.writeheader()
        self._sync(self._csv_file)

    @staticmethod
    def _sync(stream):
        stream.flush()
        os.fsync(stream.fileno())

    def emit(self, message):
        line = f"{utc_timestamp()} {message}"
        print(line, flush=True)
        self._text.write(line + "\n")
        self._sync(self._text)

    def write_row(self, values):
        row = {name: "" for name in CSV_FIELDS}
        row.update(values)
        row["run_id"] = self.run_id
        row.setdefault("timestamp_utc", utc_timestamp())
        if not row["timestamp_utc"]:
            row["timestamp_utc"] = utc_timestamp()
        self._writer.writerow(row)
        self._sync(self._csv_file)

    def close(self):
        self._sync(self._csv_file)
        self._sync(self._text)
        self._csv_file.close()
        self._text.close()


@contextmanager
def fpga_spi_session(dev, clock_hz):
    fpga.ctrl_config(dev, clock_hz, 0)
    primary_error = None
    try:
        yield
    except BaseException as exc:
        primary_error = exc
        raise
    finally:
        try:
            fpga.ctrl_release(dev)
        except BaseException as release_error:
            if primary_error is None:
                raise
            if hasattr(primary_error, "add_note"):
                primary_error.add_note(f"FPGA SPI release failed: {release_error}")


def _read8(dev, address, label):
    return fpga.spi_reg_read8_checked(dev, address, label)


def _read_frame_count16(dev):
    frame_hi_1 = _read8(dev, 0x06, "frame count high")
    frame_lo = _read8(dev, 0x05, "frame count low")
    frame_hi_2 = _read8(dev, 0x06, "frame count high verify")
    if frame_hi_1 != frame_hi_2:
        frame_lo = _read8(dev, 0x05, "frame count low retry")
    return (frame_hi_2 << 8) | frame_lo


def read_fpga_identity(dev, clock_hz):
    with fpga_spi_session(dev, clock_hz):
        return {
            "version": _read8(dev, 0x00, "F7 version"),
            "build_id": _read8(dev, 0x01, "F7 build ID"),
        }


def read_fpga_snapshot(dev, clock_hz):
    with fpga_spi_session(dev, clock_hz):
        version = _read8(dev, 0x00, "F7 version")
        build_id = _read8(dev, 0x01, "F7 build ID")
        status = _read8(dev, 0x03, "F7 status")
        ctrl = _read8(dev, 0x10, "F7 control")
        payload_bytes = (
            _read8(dev, 0x11, "payload bytes low")
            | (_read8(dev, 0x25, "payload bytes high") << 8)
        )
        lane_rate = (
            _read8(dev, 0x20, "lane rate low")
            | (_read8(dev, 0x21, "lane rate high") << 8)
        )
        byte_clock = (
            _read8(dev, 0x22, "byte clock low")
            | (_read8(dev, 0x23, "byte clock middle") << 8)
            | (_read8(dev, 0x29, "byte clock high") << 16)
        )
        lines = (
            _read8(dev, 0x26, "line count low")
            | ((_read8(dev, 0x27, "line count high") & 0x03) << 8)
        )
        frame_gap_ticks = (
            _read8(dev, 0x13, "frame gap low")
            | (_read8(dev, 0x24, "frame gap high") << 8)
        )
        frame_count = _read_frame_count16(dev)
        return {
            "version": version,
            "build_id": build_id,
            "status": status,
            "ctrl": ctrl,
            "payload_bytes": payload_bytes,
            "lane_rate_mbps": lane_rate,
            "byte_clock_khz": byte_clock,
            "lanes": _read8(dev, 0x14, "lane count"),
            "data_type": _read8(dev, 0x16, "CSI data type"),
            "packet_gap": _read8(dev, 0x18, "packet gap"),
            "lines": lines,
            "frame_gap_ticks": frame_gap_ticks,
            "frame_gap_clock_mhz": _read8(dev, 0x2B, "frame gap clock MHz"),
            "frame_count16": frame_count,
            "payload_underflow": _read8(dev, 0x2A, "payload underflow") & 1,
        }


def set_fpga_control(dev, clock_hz, value):
    with fpga_spi_session(dev, clock_hz):
        fpga.spi_reg_write8_checked(dev, 0x10, value, "write F7 control")
        readback = _read8(dev, 0x10, "read F7 control")
    if readback != value:
        raise RuntimeError(
            f"F7 control readback mismatch: wrote 0x{value:02x}, got 0x{readback:02x}"
        )


def set_fpga_frame_gap(dev, clock_hz, ticks):
    with fpga_spi_session(dev, clock_hz):
        fpga.spi_reg_write8_checked(dev, 0x13, ticks & 0xFF, "write frame gap low")
        fpga.spi_reg_write8_checked(
            dev, 0x24, (ticks >> 8) & 0xFF, "write frame gap high"
        )
        readback = _read8(dev, 0x13, "read frame gap low")
        readback |= _read8(dev, 0x24, "read frame gap high") << 8
    if readback != ticks:
        raise RuntimeError(
            f"FPGA frame-gap readback mismatch: wrote {ticks}, got {readback}"
        )


def finish_current_fpga_frame(dev, clock_hz, timeout_s=0.25, stable_s=0.010):
    """Switch continuous TX to single-shot and wait for a complete frame."""
    with fpga_spi_session(dev, clock_hz):
        frame_before = _read_frame_count16(dev)
        fpga.spi_reg_write8_checked(
            dev, 0x10, FPGA_CTRL_FINISH_CURRENT, "finish current F7 frame"
        )
        readback = _read8(dev, 0x10, "read finish-current control")
        if readback != FPGA_CTRL_FINISH_CURRENT:
            raise RuntimeError(
                f"F7 finish-current readback mismatch: 0x{readback:02x}"
            )

        deadline = time.monotonic() + timeout_s
        quiet_frame = None
        quiet_since = None
        while time.monotonic() < deadline:
            status = _read8(dev, 0x03, "finish-current status")
            frame_count = _read_frame_count16(dev)
            if frame_count != frame_before and (status & 0x20) == 0:
                now = time.monotonic()
                if quiet_frame != frame_count:
                    quiet_frame = frame_count
                    quiet_since = now
                elif quiet_since is not None and now - quiet_since >= stable_s:
                    control = _read8(dev, 0x10, "finish-current control verify")
                    if (
                        control == FPGA_CTRL_FINISH_CURRENT
                        and status & 0xC0 == 0xC0
                        and status & 0x03 == 0x03
                    ):
                        return
            else:
                quiet_frame = None
                quiet_since = None
            time.sleep(0.001)
    raise RuntimeError(f"F7 did not finish the current frame within {timeout_s:.3f}s")


def validate_fpga_snapshot(snapshot, frame_gap_ticks=DEFAULT_FRAME_GAP_TICKS):
    expected = {
        "version": EXPECTED_FPGA_VERSION,
        "build_id": EXPECTED_FPGA_BUILD_ID,
        "payload_bytes": H_RES,
        "lane_rate_mbps": LANE_RATE_MBPS,
        "byte_clock_khz": BYTE_CLOCK_KHZ,
        "lanes": LANES,
        "data_type": DATA_TYPE_RAW8,
        "packet_gap": 0,
        "lines": V_RES,
        "frame_gap_ticks": frame_gap_ticks,
        "frame_gap_clock_mhz": FRAME_GAP_CLOCK_HZ // 1_000_000,
    }
    mismatches = []
    for name, wanted in expected.items():
        actual = snapshot[name]
        if actual != wanted:
            mismatches.append(f"{name}={actual}, expected {wanted}")
    if mismatches:
        raise RuntimeError("wrong FPGA CSI image/configuration: " + "; ".join(mismatches))


def validate_fpga_runtime(snapshot, frame_gap_ticks=DEFAULT_FRAME_GAP_TICKS):
    validate_fpga_snapshot(snapshot, frame_gap_ticks)
    mismatches = []
    if snapshot["ctrl"] != FPGA_CTRL_CONTINUOUS:
        mismatches.append(
            f"ctrl=0x{snapshot['ctrl']:02x}, expected 0x{FPGA_CTRL_CONTINUOUS:02x}"
        )
    if snapshot["status"] & 0xC0 != 0xC0:
        mismatches.append(
            f"PLL/ready status=0x{snapshot['status']:02x}, expected bits[7:6]=11"
        )
    if snapshot["status"] & 0x03 != 0x01:
        mismatches.append(
            f"runtime control status=0x{snapshot['status']:02x}, expected bits[1:0]=01"
        )
    if mismatches:
        raise RuntimeError("FPGA CSI transmitter is not healthy: " + "; ".join(mismatches))


def validate_fpga_quiescent(snapshot, frame_gap_ticks=DEFAULT_FRAME_GAP_TICKS):
    validate_fpga_snapshot(snapshot, frame_gap_ticks)
    mismatches = []
    if snapshot["ctrl"] != FPGA_CTRL_FINISH_CURRENT:
        mismatches.append(
            f"ctrl=0x{snapshot['ctrl']:02x}, expected 0x{FPGA_CTRL_FINISH_CURRENT:02x}"
        )
    if snapshot["status"] & 0xC0 != 0xC0:
        mismatches.append(f"PLL/ready status=0x{snapshot['status']:02x}")
    if snapshot["status"] & 0x03 != 0x03:
        mismatches.append(f"finish-current status=0x{snapshot['status']:02x}")
    if snapshot["status"] & 0x20:
        mismatches.append(f"formatter still busy, status=0x{snapshot['status']:02x}")
    if mismatches:
        raise RuntimeError("FPGA CSI transmitter did not quiesce: " + "; ".join(mismatches))


def diagnostic_faults(status):
    missing = [name for name in DIAG_ERROR_FIELDS if name not in status]
    if missing:
        raise RuntimeError(
            "P4 CSI status ABI has no diagnostic fields: " + ", ".join(missing)
        )
    faults = {name: status[name] for name in DIAG_ERROR_FIELDS if status[name] != 0}
    bridge_raw_errors = status.get("csi_brg_int_raw", 0) & CSI_BRIDGE_ERROR_MASK
    if bridge_raw_errors:
        faults["csi_brg_int_raw_masked"] = bridge_raw_errors
    return faults


def format_faults(faults):
    return ",".join(f"{name}=0x{value:08x}" for name, value in faults.items())


def validate_p4_arm_status(base, stress, stress_buffers):
    if base.get("version") != P4_BASE_STATUS_VERSION:
        raise RuntimeError(
            f"unsupported P4 CSI base status version {base.get('version')}; "
            f"expected {P4_BASE_STATUS_VERSION}"
        )
    if stress.get("version") != P4_STRESS_STATUS_VERSION:
        raise RuntimeError(
            f"unsupported P4 CSI stress status version {stress.get('version')}; "
            f"expected {P4_STRESS_STATUS_VERSION}"
        )
    if stress["state"] != 1 or not stress["active"]:
        raise RuntimeError(
            f"P4 stress worker is not running: state={stress['state']} "
            f"active={stress['active']} error={stress['last_error']}"
        )
    if stress["last_error"] != 0:
        raise RuntimeError(f"P4 stress worker arm error {stress['last_error']}")
    expected = {
        "lane_bit_rate_mbps": LANE_RATE_MBPS,
        "data_lane_num": LANES,
        "h_res": H_RES,
        "v_res": V_RES,
        "frame_bytes": FRAME_BYTES,
    }
    mismatches = []
    for name, wanted in expected.items():
        if base.get(name) != wanted:
            mismatches.append(f"{name}={base.get(name)}, expected {wanted}")
    frame_cfg = csi.decode_frame_cfg(base.get("csi_brg_frame_cfg", 0))
    if frame_cfg["hadr"] != H_RES // 8 or frame_cfg["vadr"] != V_RES:
        mismatches.append(
            f"bridge frame={frame_cfg['hadr']}x8 by {frame_cfg['vadr']}"
        )
    if (base.get("csi_brg_csi_en", 0) & 1) == 0:
        mismatches.append("CSI bridge is disabled")
    if stress["ring_buffer_count"] != stress_buffers:
        mismatches.append(
            f"ring buffers={stress['ring_buffer_count']}, expected {stress_buffers}"
        )
    if base.get("csi_phy_hsfreq_applied") != 0x2A:
        mismatches.append(
            f"HSFREQRANGE={base.get('csi_phy_hsfreq_applied')}, expected 0x2a"
        )
    if mismatches:
        raise RuntimeError("P4 CSI receiver did not arm correctly: " + "; ".join(mismatches))
    faults = diagnostic_faults(base)
    if faults:
        raise RuntimeError("P4 CSI diagnostics were dirty before TX: " + format_faults(faults))


def stop_p4_stress(dev, timeout_s, poll_s=0.05):
    # STOP is idempotent for the stress worker.  Send it before querying so a
    # failed diagnostic read cannot leave DMA running during exception cleanup.
    dev.ctrl_transfer(csi.CTRL_OUT, csi.REQ_CSI_RX_SMOKE_STOP, 0, 0, None)
    status = csi.get_stress_status(dev)
    deadline = time.monotonic() + timeout_s
    while status["active"] and time.monotonic() < deadline:
        time.sleep(poll_s)
        status = csi.get_stress_status(dev)
    if status["active"]:
        raise RuntimeError(f"P4 CSI stress STOP timed out after {timeout_s:.1f}s")
    return status


def query_p4_with_retries(dev, attempts, retry_delay_s):
    last_error = None
    for attempt in range(1, attempts + 1):
        try:
            return csi.get_status(dev), csi.get_stress_status(dev), attempt - 1
        except Exception as exc:
            last_error = exc
            if attempt < attempts:
                time.sleep(retry_delay_s)
    raise RuntimeError(f"P4 USB status polling failed after {attempts} attempts") from last_error


def wait_for_p4_armed(dev, stress_buffers, minimum_settle_s, timeout_s):
    start = time.monotonic()
    deadline = start + timeout_s
    last_base = None
    last_stress = None
    while time.monotonic() < deadline:
        last_base = csi.get_status(dev)
        last_stress = csi.get_stress_status(dev)
        ready = (
            last_stress["state"] == 1
            and bool(last_stress["active"])
            and last_stress["last_error"] == 0
            and (last_base.get("csi_brg_csi_en", 0) & 1) != 0
            and last_stress["ring_buffer_count"] == stress_buffers
        )
        if ready and time.monotonic() - start >= minimum_settle_s:
            validate_p4_arm_status(last_base, last_stress, stress_buffers)
            return last_base, last_stress
        if last_stress["state"] == 3 or last_stress["last_error"] != 0:
            raise RuntimeError(
                f"P4 CSI stress arm failed: state={last_stress['state']} "
                f"error={last_stress['last_error']}"
            )
        time.sleep(0.05)
    raise RuntimeError(
        "P4 CSI receiver arm timed out; "
        f"last state={None if last_stress is None else last_stress['state']} "
        f"csi_en={None if last_base is None else last_base.get('csi_brg_csi_en')}"
    )


def validate_warmup_status(base0, stress0, base, stress, minimum_frames):
    if stress["state"] != 1 or not stress["active"] or stress["last_error"] != 0:
        raise RuntimeError(
            f"P4 stress worker stopped during warm-up: state={stress['state']} "
            f"active={stress['active']} error={stress['last_error']}"
        )
    frames = HealthMonitor._delta(
        stress["completed_frames"], stress0["completed_frames"], "warm-up frames"
    )
    bytes_received = HealthMonitor._delta(
        stress["completed_bytes"], stress0["completed_bytes"], "warm-up bytes"
    )
    dropped = HealthMonitor._delta(
        stress["dropped_frame_count"], stress0["dropped_frame_count"], "warm-up drops"
    )
    starvation = HealthMonitor._delta(
        stress["buffer_starvation_count"],
        stress0["buffer_starvation_count"],
        "warm-up starvation",
    )
    task_errors = HealthMonitor._delta(
        base["error_count"], base0["error_count"], "warm-up task errors"
    )
    timeouts = HealthMonitor._delta(
        base["timeout_count"], base0["timeout_count"], "warm-up timeouts"
    )
    if dropped or starvation or task_errors or timeouts:
        raise RuntimeError(
            "P4 receiver failed during warm-up: "
            f"drops={dropped} starvation={starvation} "
            f"task_errors={task_errors} timeouts={timeouts}"
        )
    faults = diagnostic_faults(base)
    startup_bridge_raw = faults.pop("csi_brg_int_raw_masked", 0)
    startup_bridge_st = faults.pop("csi_brg_int_st", 0)
    startup_bridge = startup_bridge_raw | startup_bridge_st
    if startup_bridge & ~0x04 or faults:
        detail = dict(faults)
        if startup_bridge:
            detail["csi_brg_startup_status"] = startup_bridge
        raise RuntimeError("CSI diagnostics failed during warm-up: " + format_faults(detail))
    if frames:
        if stress["last_received_size"] != FRAME_BYTES:
            raise RuntimeError(
                f"warm-up frame size={stress['last_received_size']}, expected {FRAME_BYTES}"
            )
        if bytes_received != frames * FRAME_BYTES:
            raise RuntimeError(
                f"warm-up byte accounting mismatch: bytes={bytes_received} frames={frames}"
            )
    return frames, startup_bridge


def warmup_and_clear_startup_discard(
    dev,
    base0,
    stress0,
    minimum_frames,
    timeout_s,
    post_clear_guard_s,
    usb_attempts,
    usb_retry_delay_s,
):
    deadline = time.monotonic() + timeout_s
    retries_total = 0
    base = base0
    stress = stress0
    frames = 0
    startup_bridge = 0
    while time.monotonic() < deadline:
        base, stress, retries = query_p4_with_retries(
            dev, usb_attempts, usb_retry_delay_s
        )
        retries_total += retries
        frames, startup_bridge = validate_warmup_status(
            base0, stress0, base, stress, minimum_frames
        )
        if frames >= minimum_frames:
            break
        time.sleep(0.02)
    else:
        raise RuntimeError(
            f"CSI warm-up timed out after {timeout_s:.1f}s: "
            f"received {frames}/{minimum_frames} frames"
        )

    clear_count = stress["startup_discard_clear_count"]
    clear_request_error = None
    try:
        dev.ctrl_transfer(
            csi.CTRL_OUT, csi.REQ_CSI_RX_STRESS_DISCARD_CLEAR, 0, 0, None
        )
    except Exception as exc:
        # The device may have performed this one-shot request even if the USB
        # status stage was lost. Never retransmit it; resolve by reading the ACK.
        clear_request_error = exc
    clear_deadline = time.monotonic() + min(2.0, timeout_s)
    expected_clear_count = clear_count + 1
    while time.monotonic() < clear_deadline:
        base, stress, retries = query_p4_with_retries(
            dev, usb_attempts, usb_retry_delay_s
        )
        retries_total += retries
        validate_warmup_status(base0, stress0, base, stress, minimum_frames)
        if stress["startup_discard_clear_count"] == expected_clear_count:
            # A3 (base) is read before A7 (stress), so the first pair can straddle
            # the clear acknowledgement. Read one stable post-ack pair before
            # deciding whether the discard bit reasserted.
            base, stress, retries = query_p4_with_retries(
                dev, usb_attempts, usb_retry_delay_s
            )
            retries_total += retries
            if stress["startup_discard_clear_count"] != expected_clear_count:
                raise RuntimeError("P4 CSI discard-clear acknowledgement changed unexpectedly")
            validate_warmup_status(base0, stress0, base, stress, minimum_frames)
            if (base.get("csi_brg_csi_en", 0) & 1) == 0:
                raise RuntimeError("P4 CSI bridge disabled after warm-up clear")
            faults = diagnostic_faults(base)
            if faults:
                raise RuntimeError(
                    "CSI diagnostics reasserted immediately after warm-up clear: "
                    + format_faults(faults)
                )
            if post_clear_guard_s:
                guard_frames = stress["completed_frames"]
                time.sleep(post_clear_guard_s)
                base, stress, retries = query_p4_with_retries(
                    dev, usb_attempts, usb_retry_delay_s
                )
                retries_total += retries
                validate_warmup_status(
                    base0, stress0, base, stress, minimum_frames
                )
                if stress["startup_discard_clear_count"] != expected_clear_count:
                    raise RuntimeError("P4 CSI discard-clear count changed during guard")
                if (base.get("csi_brg_csi_en", 0) & 1) == 0:
                    raise RuntimeError("P4 CSI bridge disabled during post-clear guard")
                if stress["completed_frames"] <= guard_frames:
                    raise RuntimeError("P4 CSI receiver made no frame progress during guard")
                faults = diagnostic_faults(base)
                if faults:
                    raise RuntimeError(
                        "CSI diagnostics reasserted during post-clear guard: "
                        + format_faults(faults)
                    )
            return base, stress, retries_total, frames, startup_bridge
        if stress["startup_discard_clear_count"] > expected_clear_count:
            raise RuntimeError("P4 CSI discard-clear count advanced more than once")
        time.sleep(0.02)
    detail = "P4 did not acknowledge the CSI diagnostic clear request"
    if clear_request_error is not None:
        detail += f" after USB completion error: {clear_request_error}"
    raise RuntimeError(detail)


@dataclass
class SampleAnalysis:
    row: dict
    console: str
    new_failures: list
    failed: bool


@dataclass
class HealthMonitor:
    baseline_base: dict
    baseline_stress: dict
    start_time: float
    min_payload_mbps: float
    rate_grace_s: float
    low_rate_limit: int
    no_progress_limit: int
    previous_time: float = field(init=False)
    previous_stress: dict = field(init=False)
    previous_base: dict = field(init=False)
    bridge_raw_or: int = 0
    sticky_or: dict = field(init=False)
    window: int = 0
    low_rate_windows: int = 0
    no_progress_windows: int = 0
    failure_keys: set = field(default_factory=set)

    def __post_init__(self):
        self.previous_time = self.start_time
        self.previous_stress = dict(self.baseline_stress)
        self.previous_base = dict(self.baseline_base)
        self.sticky_or = {name: 0 for name in DIAG_ERROR_FIELDS}

    @staticmethod
    def _delta(current, previous, label):
        if current < previous:
            raise RuntimeError(
                f"counter regressed ({label}): {previous} -> {current}; P4 reset/session loss"
            )
        return current - previous

    def sample(
        self,
        now,
        base,
        stress,
        fpga_snapshot,
        usb_poll_errors,
        check_performance=True,
        require_coverage=False,
    ):
        self.window += 1
        interval_s = max(now - self.previous_time, 1e-9)
        elapsed_s = max(now - self.start_time, 1e-9)
        frames_delta = self._delta(
            stress["completed_frames"],
            self.previous_stress["completed_frames"],
            "completed_frames",
        )
        bytes_delta = self._delta(
            stress["completed_bytes"],
            self.previous_stress["completed_bytes"],
            "completed_bytes",
        )
        dropped_delta = self._delta(
            stress["dropped_frame_count"],
            self.previous_stress["dropped_frame_count"],
            "dropped_frame_count",
        )
        starvation_delta = self._delta(
            stress["buffer_starvation_count"],
            self.previous_stress["buffer_starvation_count"],
            "buffer_starvation_count",
        )
        task_error_total = self._delta(
            base["error_count"], self.baseline_base["error_count"], "error_count"
        )
        timeout_total = self._delta(
            base["timeout_count"], self.baseline_base["timeout_count"], "timeout_count"
        )
        task_error_delta = self._delta(
            base["error_count"], self.previous_base["error_count"], "error_count window"
        )
        timeout_delta = self._delta(
            base["timeout_count"], self.previous_base["timeout_count"], "timeout_count window"
        )
        dropped_total = self._delta(
            stress["dropped_frame_count"],
            self.baseline_stress["dropped_frame_count"],
            "dropped_frame_count baseline",
        )
        starvation_total = self._delta(
            stress["buffer_starvation_count"],
            self.baseline_stress["buffer_starvation_count"],
            "buffer_starvation_count baseline",
        )
        clear_count_delta = self._delta(
            stress["startup_discard_clear_count"],
            self.baseline_stress["startup_discard_clear_count"],
            "startup_discard_clear_count",
        )
        frames_total = self._delta(
            stress["completed_frames"],
            self.baseline_stress["completed_frames"],
            "completed_frames baseline",
        )
        bytes_total = self._delta(
            stress["completed_bytes"],
            self.baseline_stress["completed_bytes"],
            "completed_bytes baseline",
        )

        current_faults = diagnostic_faults(base)
        for name in DIAG_ERROR_FIELDS:
            self.sticky_or[name] |= base[name]
        self.bridge_raw_or |= base.get("csi_brg_int_raw", 0) & CSI_BRIDGE_ERROR_MASK
        sticky_bits = sum(value.bit_count() for value in self.sticky_or.values())
        sticky_bits += self.bridge_raw_or.bit_count()
        # Firmware starvation also increments dropped_frame_count, so do not
        # count the same receiver event twice.
        receiver_error_events = dropped_total + task_error_total + timeout_total
        interval_mbps = bytes_delta * 8.0 / interval_s / 1_000_000.0
        total_mbps = bytes_total * 8.0 / elapsed_s / 1_000_000.0

        if check_performance:
            if bytes_delta == 0:
                self.no_progress_windows += 1
            else:
                self.no_progress_windows = 0
            if (
                self.min_payload_mbps > 0
                and elapsed_s >= self.rate_grace_s
                and interval_mbps < self.min_payload_mbps
            ):
                self.low_rate_windows += 1
            else:
                self.low_rate_windows = 0

        candidates = []
        if dropped_total:
            candidates.append(("drops", f"dropped_frames={dropped_total}"))
        if starvation_total:
            candidates.append(("starvation", f"buffer_starvation={starvation_total}"))
        if task_error_total:
            candidates.append(("task_errors", f"p4_task_errors={task_error_total}"))
        if timeout_total:
            candidates.append(("timeouts", f"p4_timeouts={timeout_total}"))
        if current_faults:
            candidates.append(("csi_diag", format_faults(current_faults)))
        if clear_count_delta:
            candidates.append(
                (
                    "discard_clear_repeated",
                    f"startup_discard_clear_count changed by {clear_count_delta}",
                )
            )
        if (base.get("csi_brg_csi_en", 0) & 1) == 0:
            candidates.append(("bridge_disabled", "P4 CSI bridge is disabled"))
        if stress["last_error"] != 0 or base["last_error"] != 0:
            candidates.append(
                (
                    "last_error",
                    f"last_error stress={stress['last_error']} base={base['last_error']}",
                )
            )
        if stress["state"] != 1 or not stress["active"]:
            candidates.append(
                (
                    "worker_stopped",
                    f"worker state={stress['state']} active={stress['active']}",
                )
            )
        if frames_total and stress["last_received_size"] != FRAME_BYTES:
            candidates.append(
                (
                    "frame_size",
                    f"last_received_size={stress['last_received_size']}, expected {FRAME_BYTES}",
                )
            )
        if bytes_total != frames_total * FRAME_BYTES:
            candidates.append(
                (
                    "byte_accounting",
                    f"bytes={bytes_total}, frames={frames_total}, frame_bytes={FRAME_BYTES}",
                )
            )
        if fpga_snapshot["payload_underflow"]:
            candidates.append(("fpga_underflow", "FPGA payload_underflow=1"))
        if check_performance and self.no_progress_windows >= self.no_progress_limit:
            candidates.append(
                (
                    "no_progress",
                    f"no payload progress for {self.no_progress_windows} windows",
                )
            )
        if check_performance and self.low_rate_windows >= self.low_rate_limit:
            candidates.append(
                (
                    "low_rate",
                    f"payload {interval_mbps:.3f} Mbps below "
                    f"{self.min_payload_mbps:.3f} Mbps for "
                    f"{self.low_rate_windows} windows",
                )
            )
        if require_coverage and (frames_total == 0 or bytes_total == 0):
            candidates.append(("no_coverage", "no complete CSI frame was received"))

        new_failures = []
        for key, detail in candidates:
            if key not in self.failure_keys:
                self.failure_keys.add(key)
                new_failures.append(detail)

        result = "FAIL" if self.failure_keys else "PASS"
        if not self.failure_keys and (
            self.low_rate_windows > 0 or self.no_progress_windows > 0
        ):
            result = "WARN"

        detail_parts = [detail for _key, detail in candidates]
        if not detail_parts and current_faults:
            detail_parts.append(format_faults(current_faults))
        row = {
            "timestamp_utc": utc_timestamp(),
            "event": "SAMPLE",
            "result": result,
            "detail": "; ".join(detail_parts),
            "window": self.window,
            "host_elapsed_s": f"{elapsed_s:.6f}",
            "interval_s": f"{interval_s:.6f}",
            "frames_total": frames_total,
            "frames_delta": frames_delta,
            "bytes_total": bytes_total,
            "bytes_delta": bytes_delta,
            "payload_mbps_interval": f"{interval_mbps:.6f}",
            "payload_mbps_total": f"{total_mbps:.6f}",
            "physical_utilization_pct": f"{interval_mbps / (LANES * LANE_RATE_MBPS) * 100:.6f}",
            "last_received_size": stress["last_received_size"],
            "receiver_error_events": receiver_error_events,
            "sticky_indicator_bits": sticky_bits,
            "p4_state": stress["state"],
            "p4_active": stress["active"],
            "p4_last_error": stress["last_error"],
            "p4_task_errors": base["error_count"],
            "p4_task_error_delta": task_error_delta,
            "p4_timeouts": base["timeout_count"],
            "p4_timeout_delta": timeout_delta,
            "dropped_frames": dropped_total,
            "dropped_delta": dropped_delta,
            "buffer_starvation": starvation_total,
            "starvation_delta": starvation_delta,
            "ring_buffers": stress["ring_buffer_count"],
            "ring_in_use": stress["ring_buffers_in_use"],
            "ring_high_watermark": stress["ring_high_watermark"],
            "startup_discard_clear_count": stress["startup_discard_clear_count"],
            "csi_brg_int_raw": f"0x{base.get('csi_brg_int_raw', 0):08x}",
            "fpga_version": f"0x{fpga_snapshot['version']:02x}",
            "fpga_build_id": f"0x{fpga_snapshot['build_id']:02x}",
            "fpga_ctrl": f"0x{fpga_snapshot['ctrl']:02x}",
            "fpga_status": f"0x{fpga_snapshot['status']:02x}",
            "fpga_frame_count16": fpga_snapshot["frame_count16"],
            "fpga_payload_underflow": fpga_snapshot["payload_underflow"],
            "usb_poll_errors": usb_poll_errors,
            "low_rate_windows": self.low_rate_windows,
            "no_progress_windows": self.no_progress_windows,
            "lane_rate_mbps": LANE_RATE_MBPS,
            "lanes": LANES,
            "h_res": H_RES,
            "v_res": V_RES,
            "frame_bytes": FRAME_BYTES,
            "frame_gap_ticks": fpga_snapshot["frame_gap_ticks"],
            "pattern": "counter8_per_line_00_to_ff",
            "reference_fs_sha256": EXPECTED_BITSTREAM_SHA256,
        }
        for name in DIAG_ERROR_FIELDS:
            row[name] = f"0x{base[name]:08x}"

        console = (
            f"[{result}] t={elapsed_s:10.1f}s frames={frames_total:12d} "
            f"(+{frames_delta:4d}) payload={interval_mbps:8.3f}Mbps "
            f"util={interval_mbps / (LANES * LANE_RATE_MBPS) * 100:6.2f}% "
            f"rx_errors={receiver_error_events} sticky={sticky_bits} "
            f"drop={dropped_total} starve={starvation_total} "
            f"ring={stress['ring_buffers_in_use']}/{stress['ring_buffer_count']} "
            f"hwm={stress['ring_high_watermark']}"
        )
        self.previous_time = now
        self.previous_stress = dict(stress)
        self.previous_base = dict(base)
        return SampleAnalysis(row, console, new_failures, bool(self.failure_keys))


def common_metadata():
    return {
        "lane_rate_mbps": LANE_RATE_MBPS,
        "lanes": LANES,
        "h_res": H_RES,
        "v_res": V_RES,
        "frame_bytes": FRAME_BYTES,
        "pattern": "counter8_per_line_00_to_ff",
        "reference_fs_sha256": EXPECTED_BITSTREAM_SHA256,
    }


def initial_row(event, result, detail=""):
    return {
        **common_metadata(),
        "timestamp_utc": utc_timestamp(),
        "event": event,
        "result": result,
        "detail": detail,
    }


def program_fpga(args, logger):
    bitstream = args.bitstream.resolve()
    programmer = args.programmer.resolve()
    if not bitstream.is_file():
        raise RuntimeError(f"FPGA bitstream not found: {bitstream}")
    if not programmer.is_file():
        raise RuntimeError(f"OpenOCD SRAM programmer not found: {programmer}")
    actual_hash = sha256_file(bitstream)
    if actual_hash != EXPECTED_BITSTREAM_SHA256 and not args.allow_bitstream_hash_mismatch:
        raise RuntimeError(
            f"bitstream SHA256 mismatch: {actual_hash}; "
            f"expected {EXPECTED_BITSTREAM_SHA256}"
        )
    command = [
        sys.executable,
        str(programmer),
        str(bitstream),
        "--adapter-khz",
        str(args.adapter_khz),
    ]
    logger.emit(
        f"Programming FPGA SRAM at {args.adapter_khz} kHz: {bitstream} "
        f"sha256={actual_hash}"
    )
    subprocess.run(command, check=True)
    time.sleep(args.program_settle_s)
    logger.emit("FPGA SRAM programming completed")


def build_parser():
    parser = argparse.ArgumentParser(
        description=(
            "Infinite FPGA -> P4 CSI-2 2x1Gbps soak test with live CSV/text logging. "
            "Press Ctrl+C for an orderly stop."
        )
    )
    parser.add_argument(
        "--duration-s",
        type=nonnegative_float,
        default=0.0,
        help="run time after TX enable; 0 (default) runs until Ctrl+C",
    )
    parser.add_argument("--interval-s", type=positive_float, default=1.0)
    parser.add_argument("--stress-buffers", type=int, choices=range(2, 9), default=4)
    parser.add_argument(
        "--min-payload-mbps",
        type=nonnegative_float,
        default=DEFAULT_MIN_PAYLOAD_MBPS,
        help="minimum interval payload rate; 0 disables the rate check",
    )
    parser.add_argument("--rate-grace-s", type=nonnegative_float, default=5.0)
    parser.add_argument("--low-rate-windows", type=int, default=3)
    parser.add_argument("--no-progress-windows", type=int, default=3)
    parser.add_argument("--arm-settle-s", type=nonnegative_float, default=2.0)
    parser.add_argument("--arm-timeout-s", type=positive_float, default=8.0)
    parser.add_argument("--warmup-frames", type=int, default=32)
    parser.add_argument("--warmup-timeout-s", type=positive_float, default=5.0)
    parser.add_argument("--post-clear-guard-s", type=nonnegative_float, default=0.25)
    parser.add_argument("--stop-timeout-s", type=positive_float, default=5.0)
    parser.add_argument("--drain-s", type=nonnegative_float, default=0.25)
    parser.add_argument("--spi-clock-hz", type=parse_int, default=1_000_000)
    parser.add_argument(
        "--frame-gap-ticks",
        type=parse_int,
        default=DEFAULT_FRAME_GAP_TICKS,
        help="idle 50MHz clock ticks between complete CSI frames (0..65535)",
    )
    parser.add_argument("--fpga-poll-interval-s", type=positive_float, default=10.0)
    parser.add_argument("--usb-poll-attempts", type=int, default=3)
    parser.add_argument("--usb-retry-delay-s", type=positive_float, default=0.2)
    parser.add_argument("--stop-on-error", action="store_true")
    parser.add_argument(
        "--prevent-sleep",
        action="store_true",
        help="keep Windows awake while this process is running",
    )
    parser.add_argument("--output-dir", type=Path, default=DEFAULT_OUTPUT_DIR)
    parser.add_argument("--program-fpga", action="store_true")
    parser.add_argument("--bitstream", type=Path, default=DEFAULT_BITSTREAM)
    parser.add_argument("--programmer", type=Path, default=DEFAULT_PROGRAMMER)
    parser.add_argument("--adapter-khz", type=int, default=10_000)
    parser.add_argument("--program-settle-s", type=nonnegative_float, default=0.5)
    parser.add_argument("--allow-bitstream-hash-mismatch", action="store_true")
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="validate arguments and print the plan without touching hardware",
    )
    return parser


def validate_args(args):
    if args.low_rate_windows <= 0:
        raise ValueError("--low-rate-windows must be greater than zero")
    if args.no_progress_windows <= 0:
        raise ValueError("--no-progress-windows must be greater than zero")
    if args.usb_poll_attempts <= 0:
        raise ValueError("--usb-poll-attempts must be greater than zero")
    if args.warmup_frames <= 0:
        raise ValueError("--warmup-frames must be greater than zero")
    if args.spi_clock_hz < 1_000 or args.spi_clock_hz > 40_000_000:
        raise ValueError("--spi-clock-hz must be in 1000..40000000")
    if args.frame_gap_ticks < 0 or args.frame_gap_ticks > 0xFFFF:
        raise ValueError("--frame-gap-ticks must be in 0..65535")
    if args.adapter_khz < 1 or args.adapter_khz > 10_000:
        raise ValueError("--adapter-khz must be in 1..10000")
    if args.arm_settle_s >= args.arm_timeout_s:
        raise ValueError("--arm-settle-s must be less than --arm-timeout-s")


def dry_run(args):
    print("FPGA -> P4 CSI stress plan")
    print(f"  link: {LANES} lanes x {LANE_RATE_MBPS} Mbps")
    print(f"  frame: RAW8 {H_RES}x{V_RES} = {FRAME_BYTES} bytes")
    print("  payload: deterministic counter8, reset at every line")
    print(f"  duration: {'until Ctrl+C' if args.duration_s == 0 else str(args.duration_s) + ' s'}")
    print(f"  sample interval: {args.interval_s} s")
    print(f"  warm-up: {args.warmup_frames} frames, then clear diagnostic latches")
    print(
        f"  inter-frame gap: {args.frame_gap_ticks} x 50MHz ticks "
        f"({args.frame_gap_ticks / FRAME_GAP_CLOCK_HZ * 1e6:.3f} us)"
    )
    print(f"  output directory: {args.output_dir.resolve()}")
    print(f"  program FPGA: {args.program_fpga}")
    print(f"  prevent system sleep: {args.prevent_sleep}")
    if args.program_fpga:
        print(f"  bitstream: {args.bitstream.resolve()}")
        print(f"  programmer: {args.programmer.resolve()}")
        if args.bitstream.is_file():
            print(f"  bitstream sha256: {sha256_file(args.bitstream)}")
    return 0


def run(args):
    logger = DurableLogger(args.output_dir)
    dev = None
    fpga_verified = False
    p4_started = False
    p4_start_attempted = False
    tx_start_attempted = False
    monitor = None
    last_analysis = None
    measurement_end_time = None
    last_fpga = None
    last_fpga_poll = 0.0
    usb_poll_errors = 0
    link_failed = False
    setup_failed = False
    cleanup_failed = False
    termination = "not_started"
    logger.emit(f"Text log: {logger.text_path}")
    logger.emit(f"CSV log:  {logger.csv_path}")
    logger.emit(f"System sleep prevention: {'enabled' if args.prevent_sleep else 'disabled'}")
    logger.write_row(initial_row("START", "SETUP"))

    try:
        if args.program_fpga:
            program_fpga(args, logger)

        dev = csi.find_device()
        identity = read_fpga_identity(dev, args.spi_clock_hz)
        if identity["version"] != EXPECTED_FPGA_VERSION or identity["build_id"] != EXPECTED_FPGA_BUILD_ID:
            raise RuntimeError(
                f"FPGA is version/build 0x{identity['version']:02x}/0x{identity['build_id']:02x}; "
                f"expected 0x{EXPECTED_FPGA_VERSION:02x}/0x{EXPECTED_FPGA_BUILD_ID:02x}. "
                "Load the frozen F7 image or rerun with --program-fpga."
            )

        set_fpga_control(dev, args.spi_clock_hz, FPGA_CTRL_IDLE)
        set_fpga_frame_gap(dev, args.spi_clock_hz, args.frame_gap_ticks)
        fpga_verified = True
        last_fpga = read_fpga_snapshot(dev, args.spi_clock_hz)
        validate_fpga_snapshot(last_fpga, args.frame_gap_ticks)
        logger.emit(
            f"FPGA preflight PASS version/build=0x{last_fpga['version']:02x}/"
            f"0x{last_fpga['build_id']:02x} lane_rate={last_fpga['lane_rate_mbps']}Mbps "
            f"byteclk={last_fpga['byte_clock_khz']}kHz "
            f"frame_gap={last_fpga['frame_gap_ticks']}ticks@50MHz"
        )

        try:
            existing = csi.get_stress_status(dev)
        except Exception as exc:
            raise RuntimeError(
                "P4 firmware does not expose the CSI stress ABI (USB request 0xA7). "
                "Build and flash ProbeBridge with HBPROBE_ENABLE_CSI_RX_SMOKE=ON. "
                f"Underlying query error: {exc}"
            ) from exc
        if existing.get("version") != P4_STRESS_STATUS_VERSION:
            raise RuntimeError(
                f"unsupported P4 CSI stress status version {existing.get('version')}; "
                f"expected {P4_STRESS_STATUS_VERSION}"
            )
        if existing["active"]:
            logger.emit("Stopping an existing P4 CSI stress session")
            stop_p4_stress(dev, args.stop_timeout_s)

        csi.configure_device(
            dev,
            LANE_RATE_MBPS,
            LANES,
            H_RES,
            V_RES,
            "trm",
            20,
            stress_buffers=args.stress_buffers,
            force_extended=True,
        )
        p4_start_attempted = True
        dev.ctrl_transfer(csi.CTRL_OUT, csi.REQ_CSI_RX_STRESS_START, 0, 0, None)
        p4_started = True
        base0, stress0 = wait_for_p4_armed(
            dev, args.stress_buffers, args.arm_settle_s, args.arm_timeout_s
        )
        last_fpga = read_fpga_snapshot(dev, args.spi_clock_hz)
        if last_fpga["payload_underflow"]:
            raise RuntimeError("FPGA payload_underflow was already set before TX start")
        logger.emit(
            f"P4 RX armed: hsfreq=0x{base0['csi_phy_hsfreq_applied']:02x} "
            f"ring={stress0['ring_buffer_count']} frame_bytes={base0['frame_bytes']}"
        )
        logger.write_row(initial_row("ARMED", "PASS"))

        base0, stress0, retries = query_p4_with_retries(
            dev, args.usb_poll_attempts, args.usb_retry_delay_s
        )
        usb_poll_errors += retries
        validate_p4_arm_status(base0, stress0, args.stress_buffers)
        enable_before = time.monotonic()
        tx_start_attempted = True
        set_fpga_control(dev, args.spi_clock_hz, FPGA_CTRL_CONTINUOUS)
        enable_after = time.monotonic()
        last_fpga = read_fpga_snapshot(dev, args.spi_clock_hz)
        validate_fpga_runtime(last_fpga, args.frame_gap_ticks)
        logger.emit(
            f"TX enabled: 2x1000Mbps continuous RAW8 counter; "
            f"control latency={(enable_after - enable_before) * 1000:.3f}ms"
        )
        logger.write_row(initial_row("TX_ENABLED", "PASS"))

        base0, stress0, retries, warmup_frames, startup_bridge = (
            warmup_and_clear_startup_discard(
                dev,
                base0,
                stress0,
                args.warmup_frames,
                args.warmup_timeout_s,
                args.post_clear_guard_s,
                args.usb_poll_attempts,
                args.usb_retry_delay_s,
            )
        )
        usb_poll_errors += retries
        last_fpga = read_fpga_snapshot(dev, args.spi_clock_hz)
        validate_fpga_runtime(last_fpga, args.frame_gap_ticks)
        start_time = time.monotonic()
        monitor = HealthMonitor(
            base0,
            stress0,
            start_time,
            args.min_payload_mbps,
            args.rate_grace_s,
            args.low_rate_windows,
            args.no_progress_windows,
        )
        last_fpga_poll = start_time
        termination = "running"
        logger.emit(
            f"Warm-up PASS: frames={warmup_frames} "
            f"startup_bridge=0x{startup_bridge:02x}; diagnostics cleared, "
            "measurement started"
        )
        logger.write_row(initial_row("WARMUP_CLEARED", "PASS"))

        next_poll = time.monotonic() + args.interval_s
        deadline = None if args.duration_s == 0 else start_time + args.duration_s
        while True:
            now = time.monotonic()
            if deadline is not None and now >= deadline:
                termination = "duration_complete"
                break
            sleep_until = next_poll if deadline is None else min(next_poll, deadline)
            time.sleep(max(0.0, sleep_until - now))
            now = time.monotonic()
            if deadline is not None and now >= deadline and now < next_poll:
                termination = "duration_complete"
                break

            base, stress, retries = query_p4_with_retries(
                dev, args.usb_poll_attempts, args.usb_retry_delay_s
            )
            usb_poll_errors += retries
            sample_time = time.monotonic()
            if sample_time - last_fpga_poll >= args.fpga_poll_interval_s:
                last_fpga = read_fpga_snapshot(dev, args.spi_clock_hz)
                validate_fpga_runtime(last_fpga, args.frame_gap_ticks)
                last_fpga_poll = sample_time
            analysis = monitor.sample(
                sample_time, base, stress, last_fpga, usb_poll_errors
            )
            last_analysis = analysis
            logger.write_row(analysis.row)
            logger.emit(analysis.console)
            for failure in analysis.new_failures:
                logger.emit(f"FIRST_ERROR: {failure}")
            link_failed = link_failed or analysis.failed
            if analysis.failed and args.stop_on_error:
                termination = "stop_on_error"
                break
            next_poll += args.interval_s
            loop_time = time.monotonic()
            if next_poll <= loop_time:
                next_poll = loop_time + args.interval_s

    except KeyboardInterrupt:
        setup_failed = monitor is None
        termination = "setup_interrupted" if setup_failed else "user_stop"
        logger.emit("Ctrl+C received; stopping TX and P4 RX")
        stop_result = "ERROR" if setup_failed else ("FAIL" if link_failed else "PASS")
        logger.write_row(initial_row("USER_STOP", stop_result))
    except BaseException as exc:
        termination = "exception"
        setup_failed = monitor is None
        if monitor is not None:
            link_failed = True
        logger.emit(f"ERROR: {type(exc).__name__}: {exc}")
        logger.write_row(initial_row("EXCEPTION", "ERROR", f"{type(exc).__name__}: {exc}"))
    finally:
        quiescent_fpga = None
        if dev is not None and fpga_verified and tx_start_attempted:
            try:
                finish_current_fpga_frame(dev, args.spi_clock_hz)
                measurement_end_time = time.monotonic()
                quiescent_fpga = read_fpga_snapshot(dev, args.spi_clock_hz)
                validate_fpga_quiescent(quiescent_fpga, args.frame_gap_ticks)
                last_fpga = quiescent_fpga
                logger.emit("FPGA completed the current frame and stopped scheduling")
                if args.drain_s:
                    time.sleep(args.drain_s)
            except BaseException as exc:
                if monitor is None:
                    cleanup_failed = True
                else:
                    link_failed = True
                logger.emit(f"FINALIZATION ERROR: failed to quiesce FPGA TX: {exc}")

        if dev is not None and p4_start_attempted and monitor is not None:
            try:
                base_final, stress_final, retries = query_p4_with_retries(
                    dev, args.usb_poll_attempts, args.usb_retry_delay_s
                )
                usb_poll_errors += retries
                if last_fpga is not None:
                    sample_time = (
                        measurement_end_time
                        if measurement_end_time is not None
                        else time.monotonic()
                    )
                    analysis = monitor.sample(
                        sample_time,
                        base_final,
                        stress_final,
                        last_fpga,
                        usb_poll_errors,
                        check_performance=False,
                        require_coverage=True,
                    )
                    last_analysis = analysis
                    analysis.row["event"] = "FINAL_QUIESCENT"
                    logger.write_row(analysis.row)
                    logger.emit(analysis.console)
                    for failure in analysis.new_failures:
                        logger.emit(f"FIRST_ERROR: {failure}")
                    link_failed = link_failed or analysis.failed
            except BaseException as exc:
                link_failed = True
                logger.emit(f"FINAL SNAPSHOT ERROR: {exc}")

        if dev is not None and fpga_verified:
            try:
                set_fpga_control(dev, args.spi_clock_hz, FPGA_CTRL_IDLE)
                logger.emit("FPGA TX placed in idle/reset")
            except BaseException as exc:
                cleanup_failed = True
                logger.emit(f"CLEANUP ERROR: failed to place FPGA TX in idle: {exc}")

        if dev is not None and p4_start_attempted:
            try:
                stopped = stop_p4_stress(dev, args.stop_timeout_s)
                if stopped["state"] != 2 or stopped["last_error"] != 0:
                    if p4_started or stopped["active"] or stopped["last_error"] != 0:
                        raise RuntimeError(
                            f"P4 stop result state={stopped['state']} "
                            f"active={stopped['active']} "
                            f"last_error={stopped['last_error']}"
                        )
                logger.emit(
                    f"P4 RX stopped: frames={stopped['completed_frames']} "
                    f"bytes={stopped['completed_bytes']} drops={stopped['dropped_frame_count']} "
                    f"starvation={stopped['buffer_starvation_count']}"
                )
            except BaseException as exc:
                cleanup_failed = True
                logger.emit(f"CLEANUP ERROR: failed to stop P4 CSI stress: {exc}")

        if dev is not None:
            try:
                fpga.close_device(dev)
            except BaseException as exc:
                cleanup_failed = True
                logger.emit(f"CLEANUP ERROR: USB release failed: {exc}")

        if cleanup_failed or setup_failed:
            result = "ERROR"
            exit_code = 2
        elif link_failed:
            result = "FAIL"
            exit_code = 1
        else:
            result = "PASS"
            exit_code = 0
        summary_row = (
            dict(last_analysis.row)
            if last_analysis is not None
            else initial_row("SUMMARY", result)
        )
        summary_row.update(
            {
                "timestamp_utc": utc_timestamp(),
                "event": "SUMMARY",
                "result": result,
                "detail": f"termination={termination}",
            }
        )
        logger.write_row(summary_row)
        totals = ""
        if last_analysis is not None:
            totals = (
                f" frames={last_analysis.row['frames_total']}"
                f" bytes={last_analysis.row['bytes_total']}"
                f" avg_payload={last_analysis.row['payload_mbps_total']}Mbps"
                f" rx_errors={last_analysis.row['receiver_error_events']}"
                f" sticky={last_analysis.row['sticky_indicator_bits']}"
            )
        logger.emit(
            f"SUMMARY result={result} termination={termination}{totals} "
            f"text={logger.text_path} csv={logger.csv_path}"
        )
        logger.close()
    return exit_code


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        validate_args(args)
        if args.dry_run:
            return dry_run(args)
        with prevent_system_sleep(args.prevent_sleep):
            return run(args)
    except KeyboardInterrupt:
        print("Interrupted before the stress session started", file=sys.stderr)
        return 130
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
