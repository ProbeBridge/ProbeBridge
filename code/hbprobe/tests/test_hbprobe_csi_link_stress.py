#!/usr/bin/env python3

import csv
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


TOOLS_DIR = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS_DIR))
TOOL_PATH = TOOLS_DIR / "hbprobe_csi_link_stress.py"
SPEC = importlib.util.spec_from_file_location("hbprobe_csi_link_stress", TOOL_PATH)
stress_tool = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = stress_tool
SPEC.loader.exec_module(stress_tool)


def base_status(**overrides):
    status = {
        "version": stress_tool.P4_BASE_STATUS_VERSION,
        "state": 1,
        "active": 1,
        "last_error": 0,
        "error_count": 0,
        "timeout_count": 0,
        "lane_bit_rate_mbps": stress_tool.LANE_RATE_MBPS,
        "data_lane_num": stress_tool.LANES,
        "h_res": stress_tool.H_RES,
        "v_res": stress_tool.V_RES,
        "frame_bytes": stress_tool.FRAME_BYTES,
        "csi_brg_csi_en": 1,
        "csi_brg_frame_cfg": (stress_tool.H_RES // 8) << 12 | stress_tool.V_RES,
        "csi_phy_hsfreq_applied": 0x2A,
        "csi_brg_int_raw": 0x20,
    }
    status.update({name: 0 for name in stress_tool.DIAG_ERROR_FIELDS})
    status.update(overrides)
    return status


def worker_status(frames=0, **overrides):
    status = {
        "version": stress_tool.P4_STRESS_STATUS_VERSION,
        "state": 1,
        "active": 1,
        "last_error": 0,
        "ring_buffer_count": 4,
        "ring_buffers_in_use": 1,
        "ring_high_watermark": 1,
        "last_received_size": 0 if frames == 0 else stress_tool.FRAME_BYTES,
        "startup_discard_clear_count": 0,
        "completed_frames": frames,
        "completed_bytes": frames * stress_tool.FRAME_BYTES,
        "buffer_starvation_count": 0,
        "dropped_frame_count": 0,
    }
    status.update(overrides)
    return status


def fpga_snapshot(**overrides):
    snapshot = {
        "version": stress_tool.EXPECTED_FPGA_VERSION,
        "build_id": stress_tool.EXPECTED_FPGA_BUILD_ID,
        "status": 0xC1,
        "ctrl": stress_tool.FPGA_CTRL_CONTINUOUS,
        "payload_bytes": stress_tool.H_RES,
        "lane_rate_mbps": stress_tool.LANE_RATE_MBPS,
        "byte_clock_khz": stress_tool.BYTE_CLOCK_KHZ,
        "lanes": stress_tool.LANES,
        "data_type": stress_tool.DATA_TYPE_RAW8,
        "packet_gap": 0,
        "lines": stress_tool.V_RES,
        "frame_gap_ticks": stress_tool.DEFAULT_FRAME_GAP_TICKS,
        "frame_gap_clock_mhz": stress_tool.FRAME_GAP_CLOCK_HZ // 1_000_000,
        "frame_count16": 0,
        "payload_underflow": 0,
    }
    snapshot.update(overrides)
    return snapshot


def monitor(**overrides):
    values = {
        "baseline_base": base_status(),
        "baseline_stress": worker_status(),
        "start_time": 0.0,
        "min_payload_mbps": 1800.0,
        "rate_grace_s": 0.0,
        "low_rate_limit": 3,
        "no_progress_limit": 3,
    }
    values.update(overrides)
    return stress_tool.HealthMonitor(**values)


class FpgaProfileTest(unittest.TestCase):
    def test_frozen_f7_snapshot_is_accepted(self):
        stress_tool.validate_fpga_snapshot(fpga_snapshot())

    def test_wrong_lane_rate_is_rejected(self):
        with self.assertRaisesRegex(RuntimeError, "lane_rate_mbps"):
            stress_tool.validate_fpga_snapshot(fpga_snapshot(lane_rate_mbps=800))

    def test_runtime_requires_continuous_control_and_pll_ready(self):
        stress_tool.validate_fpga_runtime(fpga_snapshot())
        with self.assertRaisesRegex(RuntimeError, "ctrl="):
            stress_tool.validate_fpga_runtime(
                fpga_snapshot(ctrl=stress_tool.FPGA_CTRL_IDLE, status=0xC0)
            )
        with self.assertRaisesRegex(RuntimeError, "PLL/ready"):
            stress_tool.validate_fpga_runtime(fpga_snapshot(status=0x81))

    def test_p4_arm_requires_full_clean_diagnostics(self):
        stress_tool.validate_p4_arm_status(base_status(), worker_status(), 4)
        dirty = base_status(csi_host_int_st_pld_crc_fatal=1)
        with self.assertRaisesRegex(RuntimeError, "dirty before TX"):
            stress_tool.validate_p4_arm_status(dirty, worker_status(), 4)

    def test_bridge_raw_error_bits_are_not_hidden_by_interrupt_mask(self):
        benign = base_status(csi_brg_int_raw=0x20)
        self.assertEqual(stress_tool.diagnostic_faults(benign), {})
        faulty = base_status(csi_brg_int_raw=0x24)
        self.assertEqual(
            stress_tool.diagnostic_faults(faulty)["csi_brg_int_raw_masked"], 0x04
        )


class HealthMonitorTest(unittest.TestCase):
    def test_clean_full_rate_samples_pass(self):
        health = monitor()
        first = health.sample(
            1.0, base_status(), worker_status(frames=219), fpga_snapshot(), 0
        )
        second = health.sample(
            2.0, base_status(), worker_status(frames=438), fpga_snapshot(), 0
        )

        self.assertEqual(first.row["result"], "PASS")
        self.assertEqual(second.row["result"], "PASS")
        self.assertEqual(second.row["frames_delta"], 219)
        self.assertEqual(second.row["receiver_error_events"], 0)
        self.assertGreater(float(second.row["payload_mbps_interval"]), 1800.0)

    def test_drop_crc_and_underflow_are_latched(self):
        health = monitor()
        base = base_status(csi_host_int_st_pld_crc_fatal=1)
        worker = worker_status(frames=1, dropped_frame_count=2)
        result = health.sample(
            1.0, base, worker, fpga_snapshot(payload_underflow=1), 0
        )

        self.assertEqual(result.row["result"], "FAIL")
        self.assertEqual(result.row["receiver_error_events"], 2)
        self.assertEqual(result.row["sticky_indicator_bits"], 1)
        self.assertTrue(any("dropped_frames=2" in item for item in result.new_failures))
        self.assertTrue(any("payload_underflow" in item for item in result.new_failures))

    def test_starvation_is_reported_but_not_double_counted(self):
        health = monitor()
        result = health.sample(
            1.0,
            base_status(),
            worker_status(
                frames=1, dropped_frame_count=1, buffer_starvation_count=1
            ),
            fpga_snapshot(),
            0,
        )
        self.assertEqual(result.row["receiver_error_events"], 1)
        self.assertEqual(result.row["dropped_frames"], 1)
        self.assertEqual(result.row["buffer_starvation"], 1)

    def test_low_rate_requires_configured_consecutive_windows(self):
        health = monitor(low_rate_limit=3)
        for index in range(1, 3):
            result = health.sample(
                float(index),
                base_status(),
                worker_status(frames=index * 100),
                fpga_snapshot(),
                0,
            )
            self.assertEqual(result.row["result"], "WARN")

        result = health.sample(
            3.0, base_status(), worker_status(frames=300), fpga_snapshot(), 0
        )
        self.assertEqual(result.row["result"], "FAIL")
        self.assertTrue(any("below" in item for item in result.new_failures))

    def test_final_stop_sample_does_not_create_performance_failure(self):
        health = monitor(low_rate_limit=1, no_progress_limit=1)
        result = health.sample(
            0.25,
            base_status(),
            worker_status(),
            fpga_snapshot(ctrl=stress_tool.FPGA_CTRL_IDLE),
            0,
            check_performance=False,
        )
        self.assertEqual(result.row["result"], "PASS")
        self.assertFalse(result.failed)

    def test_final_sample_requires_nonzero_coverage(self):
        health = monitor()
        result = health.sample(
            0.25,
            base_status(),
            worker_status(),
            fpga_snapshot(),
            0,
            check_performance=False,
            require_coverage=True,
        )
        self.assertEqual(result.row["result"], "FAIL")
        self.assertTrue(any("no complete CSI frame" in item for item in result.new_failures))

    def test_counter_regression_is_session_loss(self):
        health = monitor(baseline_stress=worker_status(frames=10))
        with self.assertRaisesRegex(RuntimeError, "counter regressed"):
            health.sample(
                1.0, base_status(), worker_status(frames=9), fpga_snapshot(), 0
            )

    def test_measurement_rejects_a_second_discard_clear(self):
        baseline = worker_status(startup_discard_clear_count=1)
        health = monitor(baseline_stress=baseline)
        result = health.sample(
            1.0,
            base_status(),
            worker_status(frames=219, startup_discard_clear_count=2),
            fpga_snapshot(),
            0,
        )
        self.assertTrue(result.failed)
        self.assertTrue(
            any("startup_discard_clear_count" in item for item in result.new_failures)
        )

    def test_base_error_delta_is_per_window_but_total_is_accumulated(self):
        health = monitor()
        first = health.sample(
            1.0, base_status(error_count=1), worker_status(frames=219), fpga_snapshot(), 0
        )
        second = health.sample(
            2.0, base_status(error_count=1), worker_status(frames=438), fpga_snapshot(), 0
        )
        self.assertEqual(first.row["p4_task_error_delta"], 1)
        self.assertEqual(second.row["p4_task_error_delta"], 0)
        self.assertEqual(second.row["receiver_error_events"], 1)


class WarmupTest(unittest.TestCase):
    def test_startup_discard_is_allowed_only_before_diagnostic_clear(self):
        frames, startup_bridge = stress_tool.validate_warmup_status(
            base_status(),
            worker_status(),
            base_status(csi_brg_int_raw=0x24),
            worker_status(frames=32),
            32,
        )
        self.assertEqual(frames, 32)
        self.assertEqual(startup_bridge, 0x04)

    def test_warmup_rejects_crc_or_bridge_overrun(self):
        with self.assertRaisesRegex(RuntimeError, "diagnostics failed"):
            stress_tool.validate_warmup_status(
                base_status(),
                worker_status(),
                base_status(csi_host_int_st_pld_crc_fatal=1),
                worker_status(frames=32),
                32,
            )
        with self.assertRaisesRegex(RuntimeError, "diagnostics failed"):
            stress_tool.validate_warmup_status(
                base_status(),
                worker_status(),
                base_status(csi_brg_int_raw=0x28),
                worker_status(frames=32),
                32,
            )

    def test_clear_completion_loss_is_resolved_by_ack_query(self):
        dev = mock.Mock()
        dev.ctrl_transfer.side_effect = RuntimeError("USB status stage lost")
        snapshots = [
            (base_status(csi_brg_int_raw=0x24), worker_status(frames=32), 0),
            (
                base_status(),
                worker_status(frames=33, startup_discard_clear_count=1),
                0,
            ),
            (
                base_status(),
                worker_status(frames=34, startup_discard_clear_count=1),
                0,
            ),
        ]
        with mock.patch.object(
            stress_tool, "query_p4_with_retries", side_effect=snapshots
        ):
            _base, stress, _retries, frames, startup_bridge = (
                stress_tool.warmup_and_clear_startup_discard(
                    dev,
                    base_status(),
                    worker_status(),
                    32,
                    1.0,
                    0.0,
                    1,
                    0.0,
                )
            )
        self.assertEqual(stress["startup_discard_clear_count"], 1)
        self.assertEqual(frames, 32)
        self.assertEqual(startup_bridge, 0x04)
        dev.ctrl_transfer.assert_called_once()

    def test_post_clear_guard_requires_frame_progress(self):
        dev = mock.Mock()
        snapshots = [
            (base_status(csi_brg_int_raw=0x24), worker_status(frames=32), 0),
            (
                base_status(),
                worker_status(frames=33, startup_discard_clear_count=1),
                0,
            ),
            (
                base_status(),
                worker_status(frames=34, startup_discard_clear_count=1),
                0,
            ),
            (
                base_status(),
                worker_status(frames=34, startup_discard_clear_count=1),
                0,
            ),
        ]
        with mock.patch.object(
            stress_tool, "query_p4_with_retries", side_effect=snapshots
        ), mock.patch.object(stress_tool.time, "sleep"):
            with self.assertRaisesRegex(RuntimeError, "no frame progress"):
                stress_tool.warmup_and_clear_startup_discard(
                    dev,
                    base_status(),
                    worker_status(),
                    32,
                    1.0,
                    0.25,
                    1,
                    0.0,
                )
class LoggingAndCliTest(unittest.TestCase):
    def test_default_cli_is_infinite_and_uses_known_profile(self):
        args = stress_tool.build_parser().parse_args([])
        stress_tool.validate_args(args)
        self.assertEqual(args.duration_s, 0.0)
        self.assertEqual(args.min_payload_mbps, 1700.0)
        self.assertEqual(args.stress_buffers, 4)
        self.assertEqual(args.frame_gap_ticks, 10000)

    def test_durable_logger_writes_csv_and_text(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            logger = stress_tool.DurableLogger(Path(temp_dir), prefix="test")
            logger.emit("sample line")
            logger.write_row(stress_tool.initial_row("SAMPLE", "PASS"))
            csv_path = logger.csv_path
            text_path = logger.text_path
            logger.close()

            with csv_path.open(newline="", encoding="utf-8") as stream:
                rows = list(csv.DictReader(stream))
            self.assertEqual(rows[0]["event"], "SAMPLE")
            self.assertEqual(rows[0]["result"], "PASS")
            self.assertIn("sample line", text_path.read_text(encoding="utf-8"))


class CleanupPrimitiveTest(unittest.TestCase):
    def test_stop_is_sent_before_status_query(self):
        events = []
        dev = mock.Mock()
        dev.ctrl_transfer.side_effect = lambda *_args: events.append("stop")
        done = worker_status(state=2, active=0)
        with mock.patch.object(
            stress_tool.csi,
            "get_stress_status",
            side_effect=lambda _dev: events.append("query") or done,
        ):
            result = stress_tool.stop_p4_stress(dev, timeout_s=0.1)

        self.assertEqual(events[:2], ["stop", "query"])
        self.assertEqual(result["state"], 2)

    def test_finish_current_waits_for_frame_and_idle_busy(self):
        dev = object()
        frame_reads = iter([10])

        def read_frame(_dev):
            return next(frame_reads, 11)

        def read_register(_dev, address, _label):
            if address == 0x10:
                return stress_tool.FPGA_CTRL_FINISH_CURRENT
            return 0xC3

        with mock.patch.object(stress_tool.fpga, "ctrl_config"), \
             mock.patch.object(stress_tool.fpga, "ctrl_release"), \
             mock.patch.object(stress_tool.fpga, "spi_reg_write8_checked") as write, \
             mock.patch.object(
                 stress_tool,
                 "_read_frame_count16",
                 side_effect=read_frame,
             ), \
             mock.patch.object(
                 stress_tool,
                 "_read8",
                 side_effect=read_register,
             ):
            stress_tool.finish_current_fpga_frame(dev, 1_000_000)

        write.assert_called_once_with(
            dev,
            0x10,
            stress_tool.FPGA_CTRL_FINISH_CURRENT,
            "finish current F7 frame",
        )


class RunCleanupTest(unittest.TestCase):
    @staticmethod
    def _args(output_dir, duration_s=0.01):
        args = stress_tool.build_parser().parse_args(
            ["--duration-s", str(duration_s), "--output-dir", str(output_dir)]
        )
        stress_tool.validate_args(args)
        return args

    def test_start_completion_error_still_attempts_p4_stop(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            dev = mock.Mock()
            dev.ctrl_transfer.side_effect = RuntimeError("START completion lost")
            idle = fpga_snapshot(ctrl=stress_tool.FPGA_CTRL_IDLE, status=0xC0)
            stopped = worker_status(state=0, active=0)
            events = []
            with mock.patch.object(stress_tool.csi, "find_device", return_value=dev), \
                 mock.patch.object(
                     stress_tool, "read_fpga_identity",
                     return_value={
                         "version": stress_tool.EXPECTED_FPGA_VERSION,
                         "build_id": stress_tool.EXPECTED_FPGA_BUILD_ID,
                     },
                  ), \
                  mock.patch.object(stress_tool, "set_fpga_control"), \
                  mock.patch.object(stress_tool, "set_fpga_frame_gap"), \
                  mock.patch.object(stress_tool, "read_fpga_snapshot", return_value=idle), \
                 mock.patch.object(
                     stress_tool.csi, "get_stress_status",
                     return_value=worker_status(state=0, active=0),
                 ), \
                 mock.patch.object(stress_tool.csi, "configure_device"), \
                 mock.patch.object(
                     stress_tool, "stop_p4_stress",
                     side_effect=lambda *_args: events.append("stop") or stopped,
                 ), \
                 mock.patch.object(stress_tool.fpga, "close_device"):
                result = stress_tool.run(self._args(Path(temp_dir)))

            self.assertEqual(result, 2)
            self.assertEqual(events, ["stop"])

    def test_final_snapshot_error_does_not_skip_p4_stop(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            dev = mock.Mock()
            idle = fpga_snapshot(ctrl=stress_tool.FPGA_CTRL_IDLE, status=0xC0)
            running = fpga_snapshot()
            quiescent = fpga_snapshot(
                ctrl=stress_tool.FPGA_CTRL_FINISH_CURRENT, status=0xC3
            )
            stopped = worker_status(state=2, active=0, frames=1)
            events = []
            with mock.patch.object(stress_tool.csi, "find_device", return_value=dev), \
                 mock.patch.object(
                     stress_tool, "read_fpga_identity",
                     return_value={
                         "version": stress_tool.EXPECTED_FPGA_VERSION,
                         "build_id": stress_tool.EXPECTED_FPGA_BUILD_ID,
                     },
                  ), \
                  mock.patch.object(stress_tool, "set_fpga_control"), \
                  mock.patch.object(stress_tool, "set_fpga_frame_gap"), \
                  mock.patch.object(
                     stress_tool,
                     "read_fpga_snapshot",
                     side_effect=[idle, idle, running, running, quiescent],
                 ), \
                 mock.patch.object(
                     stress_tool.csi, "get_stress_status",
                     return_value=worker_status(state=0, active=0),
                 ), \
                 mock.patch.object(stress_tool.csi, "configure_device"), \
                 mock.patch.object(
                     stress_tool,
                     "wait_for_p4_armed",
                     return_value=(base_status(), worker_status()),
                 ), \
                  mock.patch.object(
                      stress_tool,
                      "query_p4_with_retries",
                     side_effect=[
                         (base_status(), worker_status(), 0),
                          RuntimeError("final query failed"),
                      ],
                  ), \
                  mock.patch.object(
                      stress_tool,
                      "warmup_and_clear_startup_discard",
                      return_value=(base_status(), worker_status(frames=32), 0, 32, 4),
                  ), \
                  mock.patch.object(stress_tool, "finish_current_fpga_frame"), \
                 mock.patch.object(
                     stress_tool,
                     "stop_p4_stress",
                     side_effect=lambda *_args: events.append("stop") or stopped,
                 ), \
                 mock.patch.object(stress_tool.fpga, "close_device"):
                result = stress_tool.run(self._args(Path(temp_dir)))

            self.assertEqual(result, 1)
            self.assertEqual(events, ["stop"])

    def test_final_summary_excludes_post_tx_drain_from_payload_average(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            output_dir = Path(temp_dir)
            dev = mock.Mock()
            idle = fpga_snapshot(ctrl=stress_tool.FPGA_CTRL_IDLE, status=0xC0)
            running = fpga_snapshot()
            quiescent = fpga_snapshot(
                ctrl=stress_tool.FPGA_CTRL_FINISH_CURRENT, status=0xC3
            )
            final_frames = 34
            stopped = worker_status(state=2, active=0, frames=final_frames)
            clock = {"now": 0.0}

            def sleep(seconds):
                clock["now"] += seconds

            with mock.patch.object(stress_tool.csi, "find_device", return_value=dev), \
                 mock.patch.object(
                     stress_tool, "read_fpga_identity",
                     return_value={
                         "version": stress_tool.EXPECTED_FPGA_VERSION,
                         "build_id": stress_tool.EXPECTED_FPGA_BUILD_ID,
                     },
                 ), \
                 mock.patch.object(stress_tool, "set_fpga_control"), \
                 mock.patch.object(stress_tool, "set_fpga_frame_gap"), \
                 mock.patch.object(
                     stress_tool,
                     "read_fpga_snapshot",
                     side_effect=[idle, idle, running, running, quiescent],
                 ), \
                 mock.patch.object(
                     stress_tool.csi, "get_stress_status",
                     return_value=worker_status(state=0, active=0),
                 ), \
                 mock.patch.object(stress_tool.csi, "configure_device"), \
                 mock.patch.object(
                     stress_tool,
                     "wait_for_p4_armed",
                     return_value=(base_status(), worker_status()),
                 ), \
                 mock.patch.object(
                     stress_tool,
                     "query_p4_with_retries",
                     side_effect=[
                         (base_status(), worker_status(), 0),
                         (base_status(), worker_status(frames=final_frames), 0),
                     ],
                 ), \
                 mock.patch.object(
                     stress_tool,
                     "warmup_and_clear_startup_discard",
                     return_value=(
                         base_status(), worker_status(frames=32), 0, 32, 4
                     ),
                 ), \
                 mock.patch.object(stress_tool, "finish_current_fpga_frame"), \
                 mock.patch.object(stress_tool, "stop_p4_stress", return_value=stopped), \
                 mock.patch.object(stress_tool.fpga, "close_device"), \
                 mock.patch.object(
                     stress_tool.time, "monotonic", side_effect=lambda: clock["now"]
                 ), \
                 mock.patch.object(stress_tool.time, "sleep", side_effect=sleep):
                result = stress_tool.run(self._args(output_dir))

            self.assertEqual(result, 0)
            csv_path = next(output_dir.glob("*.csv"))
            with csv_path.open(newline="", encoding="utf-8") as stream:
                rows = list(csv.DictReader(stream))
            final = next(row for row in rows if row["event"] == "FINAL_QUIESCENT")
            summary = next(row for row in rows if row["event"] == "SUMMARY")
            expected_mbps = 2 * stress_tool.FRAME_BYTES * 8 / 0.01 / 1_000_000
            self.assertAlmostEqual(float(final["host_elapsed_s"]), 0.01, places=6)
            self.assertAlmostEqual(
                float(final["payload_mbps_total"]), expected_mbps, places=6
            )
            self.assertEqual(
                summary["payload_mbps_total"], final["payload_mbps_total"]
            )


if __name__ == "__main__":
    unittest.main()
