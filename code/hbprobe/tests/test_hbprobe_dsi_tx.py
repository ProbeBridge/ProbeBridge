#!/usr/bin/env python3

import importlib.util
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest import mock


TOOL_PATH = Path(__file__).resolve().parents[1] / "tools" / "hbprobe_dsi_tx.py"
SPEC = importlib.util.spec_from_file_location("hbprobe_dsi_tx", TOOL_PATH)
dsi_tx = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(dsi_tx)


class DsiConfigValidationTest(unittest.TestCase):
    def validate(self, mode, width):
        return dsi_tx.validate_config(mode, 80, 4000, width, 16)

    def test_raw_width_must_be_a_multiple_of_128_pixels(self):
        for width in (128, 256, 1920):
            with self.subTest(width=width):
                self.assertIsNone(self.validate(dsi_tx.MODE_RAW, width))

        for width in (64, 192):
            with self.subTest(width=width):
                self.assertEqual(
                    self.validate(dsi_tx.MODE_RAW, width),
                    "raw width must be a multiple of 128 pixels",
                )

    def test_trace_and_prbs_modes_are_exempt_from_raw_width_alignment(self):
        self.assertEqual(dsi_tx.TRACE_PROFILE_WIDTH, 64)
        self.assertIsNone(
            self.validate(dsi_tx.MODE_RAW_TRACE, dsi_tx.TRACE_PROFILE_WIDTH)
        )
        for width in (64, 192):
            with self.subTest(mode="prbs31", width=width):
                self.assertIsNone(self.validate(dsi_tx.MODE_PRBS31, width))


class AutoPixelClockTest(unittest.TestCase):
    def test_uses_horizontal_period_compensation_above_divider_clock(self):
        pclk_khz = dsi_tx.auto_pclk_khz(
            dsi_tx.MODE_RAW, 580, 1920, 64, 1.0
        )

        self.assertEqual(pclk_khz, 72013)
        self.assertEqual(dsi_tx.actual_pclk_hz(pclk_khz), 80_000_000)
        self.assertIsNone(
            dsi_tx.validate_config(dsi_tx.MODE_RAW, 580, pclk_khz, 1920, 64)
        )

    def test_falls_back_when_next_divider_bucket_is_above_budget(self):
        self.assertEqual(
            dsi_tx.auto_pclk_khz(dsi_tx.MODE_RAW, 500, 1920, 64, 1.0),
            60000,
        )


class TraceCaptureCliTest(unittest.TestCase):
    def test_trace_capture_repeat_options(self):
        args = dsi_tx.build_parser().parse_args([
            "trace-capture",
            "--repeat", "30",
            "--interval-ms", "0",
            "--keep-going",
        ])

        self.assertEqual(args.repeat, 30)
        self.assertEqual(args.interval_ms, 0)
        self.assertTrue(args.keep_going)

    def test_numbered_output_paths(self):
        path = Path("capture") / "dsi.trace.bin"
        self.assertEqual(dsi_tx.numbered_output_path(path, 0, 3),
                         Path("capture") / "dsi.trace_001.bin")
        self.assertEqual(dsi_tx.numbered_output_path(path, 2, 3),
                         Path("capture") / "dsi.trace_003.bin")
        self.assertEqual(dsi_tx.numbered_output_path(path, 0, 1), path)
        self.assertIsNone(dsi_tx.numbered_output_path(None, 0, 3))

    def test_trace_loop_stops_at_first_failure_by_default(self):
        args = SimpleNamespace(repeat=4, interval_ms=0, keep_going=False)
        with mock.patch.object(
            dsi_tx, "run_trace_capture", side_effect=(0, 1, 0, 0)
        ) as capture, mock.patch("builtins.print"):
            self.assertEqual(dsi_tx.run_trace_capture_loop(object(), args), 1)
        self.assertEqual(capture.call_count, 2)

    def test_trace_loop_can_keep_going_after_exception(self):
        args = SimpleNamespace(repeat=3, interval_ms=0, keep_going=True)
        with mock.patch.object(
            dsi_tx, "run_trace_capture", side_effect=(RuntimeError("start"), 0, 0)
        ) as capture, mock.patch("builtins.print"):
            self.assertEqual(dsi_tx.run_trace_capture_loop(object(), args), 1)
        self.assertEqual(capture.call_count, 3)

    def test_start_failure_samples_status_before_stop(self):
        events = []

        class Probe:
            def configure(self, *_args):
                events.append("configure")

            def start(self):
                events.append("start")
                raise OSError("START pipe")

            def status(self):
                events.append("status")
                return {"state": 4}

            def stop(self):
                events.append("stop")

        args = SimpleNamespace(words_out=None, wire_out=None)
        with mock.patch.object(
            dsi_tx, "print_status",
            side_effect=lambda *_args, **_kwargs: events.append("print_status"),
        ), mock.patch("builtins.print"):
            with self.assertRaisesRegex(OSError, "START pipe"):
                dsi_tx.run_trace_capture(Probe(), args)

        self.assertEqual(
            events, ["configure", "start", "status", "print_status", "stop"]
        )

    def test_status_sample_failure_does_not_mask_start_error_or_stop(self):
        events = []

        class Probe:
            def configure(self, *_args):
                events.append("configure")

            def start(self):
                events.append("start")
                raise OSError("START pipe")

            def status(self):
                events.append("status")
                raise RuntimeError("STATUS pipe")

            def stop(self):
                events.append("stop")

        args = SimpleNamespace(words_out=None, wire_out=None)
        with mock.patch("builtins.print"):
            with self.assertRaisesRegex(OSError, "START pipe"):
                dsi_tx.run_trace_capture(Probe(), args)

        self.assertEqual(events, ["configure", "start", "status", "stop"])

    def test_start_error_attached_status_is_reused_before_stop(self):
        events = []
        failed_status = {"state": 4}

        class Probe:
            def configure(self, *_args):
                events.append("configure")

            def start(self):
                events.append("start")
                raise dsi_tx.DsiStartError("START pipe", failed_status)

            def status(self):
                events.append("unexpected_status")
                raise AssertionError("attached START status should be reused")

            def stop(self):
                events.append("stop")

        args = SimpleNamespace(words_out=None, wire_out=None)
        with mock.patch.object(
            dsi_tx, "print_status",
            side_effect=lambda status, **_kwargs: events.append(
                "print_attached" if status is failed_status else "print_other"
            ),
        ), mock.patch("builtins.print"):
            with self.assertRaisesRegex(dsi_tx.DsiStartError, "START pipe"):
                dsi_tx.run_trace_capture(Probe(), args)

        self.assertEqual(
            events, ["configure", "start", "print_attached", "stop"]
        )

    def test_trace_snapshot_releases_spi_after_success(self):
        class Probe:
            def __init__(self):
                self.release_count = 0
                self.regs = {
                    0x00: dsi_tx.TRACE_FPGA_ID,
                    0x01: dsi_tx.TRACE_FPGA_VERSION,
                    0x03: dsi_tx.TRACE_READY_VALUE,
                    0x16: dsi_tx.TRACE_WORD_COUNT & 0xFF,
                    0x17: dsi_tx.TRACE_WORD_COUNT >> 8,
                    0x22: dsi_tx.TRACE_FORMAT_VERSION,
                    0x28: dsi_tx.TRACE_TERM_RELEASE_HELD,
                }

            def status(self):
                return {"state": 0, "active": 0}

            def fpga_spi_config(self, **_kwargs):
                pass

            def fpga_spi_release(self):
                self.release_count += 1

            def fpga_reg_read8(self, address):
                return self.regs.get(address, 0)

        probe = Probe()
        analysis = {"packet": None}
        with mock.patch.object(
            dsi_tx, "read_trace_words",
            return_value=[0] * dsi_tx.TRACE_WORD_COUNT,
        ), mock.patch.object(
            dsi_tx, "analyze_trace", return_value=analysis,
        ):
            report = dsi_tx.capture_trace_snapshot(probe)

        self.assertIs(report, analysis)
        self.assertEqual(probe.release_count, 1)

    def test_trace_snapshot_releases_spi_after_read_error(self):
        probe = mock.Mock()
        probe.status.return_value = {"state": 0, "active": 0}
        probe.fpga_reg_read8.side_effect = RuntimeError("trace read failed")

        with self.assertRaisesRegex(RuntimeError, "trace read failed"):
            dsi_tx.capture_trace_snapshot(probe)

        probe.fpga_spi_release.assert_called_once_with()


class StartErrorReportingTest(unittest.TestCase):
    def make_probe(self, status=None, status_error=None):
        probe = object.__new__(dsi_tx.HBProbe)
        probe._out = mock.Mock(side_effect=RuntimeError("USB PIPE"))
        if status_error is not None:
            probe.status = mock.Mock(side_effect=status_error)
        else:
            probe.status = mock.Mock(return_value=status)
        return probe

    def test_start_stall_reports_device_last_error_and_fpga_safety(self):
        status = {
            "state": 4,
            "active": 0,
            "last_error": 0x103,
            "fpga_id": 0xD5,
            "fpga_version": 0x24,
            "fpga_status": 0x07,
            "fpga_term": 0x00,
        }
        probe = self.make_probe(status=status)

        with self.assertRaises(dsi_tx.DsiStartError) as raised:
            probe.start()

        message = str(raised.exception)
        self.assertIn("USB PIPE", message)
        self.assertIn("state=error", message)
        self.assertIn("last_error=259 (0x00000103)", message)
        self.assertIn("fpga=d5/24", message)
        self.assertIn("status=0x07", message)
        self.assertIn("term=0x00", message)
        self.assertIs(raised.exception.dsi_status, status)

    def test_status_failure_keeps_original_start_error_visible(self):
        probe = self.make_probe(status_error=RuntimeError("STATUS timeout"))

        with self.assertRaises(dsi_tx.DsiStartError) as raised:
            probe.start()

        self.assertIn("USB PIPE", str(raised.exception))
        self.assertIn("DSI STATUS unavailable: STATUS timeout",
                      str(raised.exception))
        self.assertIsNone(raised.exception.dsi_status)


def delay_dsi_status(**overrides):
    status = {
        "state": 0,
        "active": 0,
        "ldo_acquired": 0,
        "fpga_id": dsi_tx.DYNAMIC_DELAY_FPGA_ID,
        "fpga_version": dsi_tx.DYNAMIC_DELAY_FPGA_VERSION,
        "fpga_status": dsi_tx.DYNAMIC_DELAY_STATUS_ALIVE,
        "fpga_term": dsi_tx.DYNAMIC_DELAY_TERM_RELEASE_HELD,
    }
    status.update(overrides)
    return status


class DelayProbe:
    def __init__(self, dsi_status=None, supported=True,
                 config_error=None, release_error=None):
        self.dsi_status = dsi_status or delay_dsi_status()
        control = dsi_tx.DYNAMIC_DELAY_CONTROL_APPLY_ALLOWED
        if supported:
            control |= dsi_tx.DYNAMIC_DELAY_CONTROL_SUPPORTED
        self.regs = {
            dsi_tx.DYNAMIC_DELAY_REG_ID: dsi_tx.DYNAMIC_DELAY_FPGA_ID,
            dsi_tx.DYNAMIC_DELAY_REG_VERSION:
                self.dsi_status["fpga_version"],
            dsi_tx.DYNAMIC_DELAY_REG_STATUS:
                dsi_tx.DYNAMIC_DELAY_STATUS_ALIVE,
            dsi_tx.DYNAMIC_DELAY_REG_TERM:
                dsi_tx.DYNAMIC_DELAY_TERM_RELEASE_HELD,
            dsi_tx.DYNAMIC_DELAY_REG_TARGET0: 0,
            dsi_tx.DYNAMIC_DELAY_REG_TARGET1: 0,
            dsi_tx.DYNAMIC_DELAY_REG_CONTROL: control,
            dsi_tx.DYNAMIC_DELAY_REG_APPLIED0: 0,
            dsi_tx.DYNAMIC_DELAY_REG_APPLIED1: 0,
        }
        self.config_count = 0
        self.release_count = 0
        self.config_error = config_error
        self.release_error = release_error
        self.writes = []
        self.apply_poll = 0

    def status(self):
        return dict(self.dsi_status)

    def fpga_spi_config(self, **_kwargs):
        self.config_count += 1
        if self.config_error is not None:
            raise self.config_error

    def fpga_spi_release(self):
        self.release_count += 1
        if self.release_error is not None:
            raise self.release_error

    def fpga_reg_read8(self, address):
        if (address == dsi_tx.DYNAMIC_DELAY_REG_CONTROL and
                self.apply_poll):
            if self.apply_poll == 1:
                self.apply_poll = 2
                return self.regs[address]
            self.apply_poll = 0
            self.regs[address] &= ~dsi_tx.DYNAMIC_DELAY_CONTROL_BUSY
            self.regs[address] ^= dsi_tx.DYNAMIC_DELAY_CONTROL_ACK_TOGGLE
            self.regs[dsi_tx.DYNAMIC_DELAY_REG_APPLIED0] = self.regs[
                dsi_tx.DYNAMIC_DELAY_REG_TARGET0
            ]
            self.regs[dsi_tx.DYNAMIC_DELAY_REG_APPLIED1] = self.regs[
                dsi_tx.DYNAMIC_DELAY_REG_TARGET1
            ]
        return self.regs[address]

    def fpga_reg_write8(self, address, value):
        self.writes.append((address, value))
        if address in (
            dsi_tx.DYNAMIC_DELAY_REG_TARGET0,
            dsi_tx.DYNAMIC_DELAY_REG_TARGET1,
        ):
            self.regs[address] = value & 0x7F
            return
        if address != dsi_tx.DYNAMIC_DELAY_REG_COMMAND:
            return
        if value & dsi_tx.DYNAMIC_DELAY_COMMAND_CLEAR_REJECT:
            self.regs[dsi_tx.DYNAMIC_DELAY_REG_CONTROL] &= (
                ~dsi_tx.DYNAMIC_DELAY_CONTROL_REJECTED
            )
        if value & dsi_tx.DYNAMIC_DELAY_COMMAND_APPLY:
            self.regs[dsi_tx.DYNAMIC_DELAY_REG_CONTROL] ^= (
                dsi_tx.DYNAMIC_DELAY_CONTROL_APPLY_TOGGLE
            )
            self.regs[dsi_tx.DYNAMIC_DELAY_REG_CONTROL] |= (
                dsi_tx.DYNAMIC_DELAY_CONTROL_BUSY
            )
            self.apply_poll = 1


class DynamicDelayTest(unittest.TestCase):
    def test_delay_commands_parse_without_changing_existing_cli(self):
        args = dsi_tx.build_parser().parse_args([
            "delay-set", "--lane0", "0x18", "--lane1", "28",
        ])
        self.assertEqual((args.lane0, args.lane1), (24, 28))

        sweep = dsi_tx.build_parser().parse_args([
            "sweep", "--delay-lane0", "24", "--delay-lane1", "28",
        ])
        self.assertEqual((sweep.delay_lane0, sweep.delay_lane1), (24, 28))

    def test_sweep_requires_a_complete_delay_pair_without_writing(self):
        args = dsi_tx.build_parser().parse_args([
            "sweep", "--delay-lane0", "24",
        ])
        with mock.patch.object(dsi_tx, "apply_fpga_delay") as apply:
            with self.assertRaisesRegex(ValueError, "must be used together"):
                dsi_tx.run_sweep(object(), args)
        apply.assert_not_called()

    def test_sweep_applies_pair_and_records_it_in_each_result(self):
        args = dsi_tx.build_parser().parse_args([
            "sweep", "--lane-mbps", "80", "--pclk-khz", "4000",
            "--width", "128", "--height", "16",
            "--delay-lane0", "24", "--delay-lane1", "28",
        ])
        result = {
            "lane_mbps": 80,
            "pclk_khz": 4000,
            "actual_pclk_hz": 4_000_000,
            "fpga_version": 0x24,
            "checker_profile": "raw-fmax",
            "result": "PASS",
            "payload_mbps": 1.0,
            "good_mbps": 1.0,
            "effective_mbps": 1.0,
            "lane_utilization_pct": 1.0,
            "packets": 1,
            "bits_checked": 8,
            "ber": 0.0,
            "crc16_fail": 0,
            "crc32c_fail": 0,
            "bit_errors": 0,
            "seq_errors": 0,
            "protocol_errors": 0,
            "detail": "",
        }
        with mock.patch.object(
            dsi_tx, "apply_fpga_delay", return_value={
                "fpga_id": 0xD5,
                "fpga_version": 0x24,
                "fpga_status": 1,
                "term": 4,
                "supported": True,
                "safe": True,
                "busy": False,
                "rejected": False,
                "target0": 24,
                "target1": 28,
                "applied0": 24,
                "applied1": 28,
                "apply_toggle": 1,
                "ack_toggle": 1,
                "flag0": 0,
                "flag1": 0,
            },
        ) as apply, mock.patch.object(
            dsi_tx, "run_one_sweep", return_value=result,
        ), mock.patch("builtins.print"):
            self.assertEqual(dsi_tx.run_sweep(object(), args), 0)

        apply.assert_called_once_with(mock.ANY, 24, 28)
        self.assertEqual((result["delay_lane0"], result["delay_lane1"]),
                         (24, 28))

    def test_status_decodes_safe_dynamic_controller(self):
        probe = DelayProbe()

        status = dsi_tx.read_fpga_delay_status(probe)

        self.assertTrue(status["supported"])
        self.assertTrue(status["apply_allowed"])
        self.assertTrue(status["safe"])
        self.assertEqual((status["target0"], status["target1"]), (0, 0))
        self.assertEqual(probe.config_count, 1)
        self.assertEqual(probe.release_count, 1)

    def test_delay_status_releases_spi_after_direct_read_error(self):
        probe = DelayProbe()
        probe.fpga_reg_read8 = mock.Mock(side_effect=RuntimeError("read failed"))

        with self.assertRaisesRegex(RuntimeError, "read failed"):
            dsi_tx.read_fpga_delay_status(probe)

        self.assertEqual(probe.config_count, 1)
        self.assertEqual(probe.release_count, 1)

    def test_delay_status_releases_spi_after_config_pipe(self):
        probe = DelayProbe(config_error=RuntimeError("CONFIG pipe"))

        with self.assertRaisesRegex(RuntimeError, "CONFIG pipe"):
            dsi_tx.read_fpga_delay_status(probe)

        self.assertEqual(probe.config_count, 1)
        self.assertEqual(probe.release_count, 1)

    def test_release_error_does_not_mask_primary_error(self):
        probe = DelayProbe(release_error=RuntimeError("RELEASE pipe"))
        probe.fpga_reg_read8 = mock.Mock(side_effect=RuntimeError("read failed"))

        with self.assertRaisesRegex(RuntimeError, "read failed") as raised:
            dsi_tx.read_fpga_delay_status(probe)

        self.assertRegex(str(raised.exception.cleanup_error), "RELEASE pipe")
        self.assertEqual(probe.release_count, 1)

    def test_keyboard_interrupt_still_releases_spi(self):
        probe = DelayProbe()
        probe.fpga_reg_read8 = mock.Mock(side_effect=KeyboardInterrupt())

        with self.assertRaises(KeyboardInterrupt):
            dsi_tx.read_fpga_delay_status(probe)

        self.assertEqual(probe.release_count, 1)

    def test_apply_writes_targets_then_uses_request_ack_handshake(self):
        probe = DelayProbe()

        status = dsi_tx.apply_fpga_delay(
            probe, 24, 28, timeout_s=0.1, poll_interval_s=0,
        )

        self.assertEqual((status["applied0"], status["applied1"]), (24, 28))
        self.assertEqual(status["apply_toggle"], status["ack_toggle"])
        self.assertFalse(status["busy"])
        self.assertEqual(probe.writes, [
            (dsi_tx.DYNAMIC_DELAY_REG_TARGET0, 24),
            (dsi_tx.DYNAMIC_DELAY_REG_TARGET1, 28),
            (dsi_tx.DYNAMIC_DELAY_REG_COMMAND,
             dsi_tx.DYNAMIC_DELAY_COMMAND_CLEAR_REJECT),
            (dsi_tx.DYNAMIC_DELAY_REG_COMMAND,
             dsi_tx.DYNAMIC_DELAY_COMMAND_APPLY),
        ])
        self.assertEqual(probe.config_count, 2)
        self.assertEqual(probe.release_count, 1)

    def test_delay_apply_releases_spi_after_register_error(self):
        probe = DelayProbe()
        probe.fpga_reg_write8 = mock.Mock(
            side_effect=RuntimeError("write failed")
        )

        with self.assertRaisesRegex(RuntimeError, "write failed"):
            dsi_tx.apply_fpga_delay(probe, 24, 28)

        self.assertEqual(probe.config_count, 1)
        self.assertEqual(probe.release_count, 1)

    def test_crc16_fmax_d5_25_uses_same_safe_delay_handshake(self):
        probe = DelayProbe(dsi_status=delay_dsi_status(
            fpga_version=dsi_tx.CRC16_FMAX_FPGA_VERSION,
        ))

        status = dsi_tx.apply_fpga_delay(
            probe, 32, 36, timeout_s=0.1, poll_interval_s=0,
        )

        self.assertEqual(status["fpga_version"],
                         dsi_tx.CRC16_FMAX_FPGA_VERSION)
        self.assertEqual((status["applied0"], status["applied1"]), (32, 36))

    def test_active_dsi_is_rejected_before_spi_access(self):
        probe = DelayProbe(dsi_status=delay_dsi_status(
            state=2, active=1, ldo_acquired=1,
        ))

        with self.assertRaisesRegex(RuntimeError, "off or released-error"):
            dsi_tx.apply_fpga_delay(probe, 24, 24)

        self.assertEqual(probe.config_count, 0)
        self.assertEqual(probe.release_count, 0)
        self.assertEqual(probe.writes, [])

    def test_fully_released_error_state_allows_recovery_apply(self):
        probe = DelayProbe(dsi_status=delay_dsi_status(state=4))

        status = dsi_tx.apply_fpga_delay(
            probe, 24, 28, timeout_s=0.1, poll_interval_s=0,
        )

        self.assertEqual((status["applied0"], status["applied1"]), (24, 28))

    def test_wrong_cached_identity_is_rejected_without_fpga_access(self):
        probe = DelayProbe(dsi_status=delay_dsi_status(
            fpga_version=0x23,
        ))

        with self.assertRaisesRegex(RuntimeError, "d5/24 or d5/25"):
            dsi_tx.apply_fpga_delay(probe, 24, 24)

        self.assertEqual(probe.config_count, 0)
        self.assertEqual(probe.release_count, 0)
        self.assertEqual(probe.writes, [])

    def test_static_d5_24_image_is_readable_but_cannot_be_written(self):
        probe = DelayProbe(supported=False)

        status = dsi_tx.read_fpga_delay_status(probe)
        self.assertFalse(status["supported"])
        self.assertFalse(status["safe"])
        with self.assertRaisesRegex(RuntimeError, "does not support"):
            dsi_tx.apply_fpga_delay(probe, 24, 24)

        self.assertEqual(probe.writes, [])
        self.assertEqual(probe.release_count, 2)

    def test_tap_range_is_checked_before_device_access(self):
        probe = DelayProbe()

        with self.assertRaisesRegex(ValueError, "lane1.*0..127"):
            dsi_tx.apply_fpga_delay(probe, 24, 128)

        self.assertEqual(probe.config_count, 0)
        self.assertEqual(probe.release_count, 0)
        self.assertEqual(probe.writes, [])


def sweep_stats(**overrides):
    stats = {key: 0 for key in dsi_tx.COUNTER_KEYS}
    stats.update(overrides)
    return stats


class SweepProbe:
    def __init__(self, fpga_version, final_stats):
        self.fpga_version = fpga_version
        self.snapshots = [sweep_stats(), final_stats]
        self.stop_count = 0

    def configure(self, *_args):
        pass

    def start(self):
        pass

    def status(self):
        return {
            "actual_pclk_hz": 4_000_000,
            "fpga_version": self.fpga_version,
            "state": 2,
            "active": 1,
        }

    def clear(self):
        pass

    def stats(self):
        return self.snapshots.pop(0)

    def stop(self):
        self.stop_count += 1


class SweepCheckerProfileTest(unittest.TestCase):
    def run_point(self, fpga_version, **counter_overrides):
        final = sweep_stats(
            sys50_cycles=dsi_tx.FPGA_COUNTER_HZ,
            target_packets=10,
            dsi_payload_bytes=1000,
            good_user_bytes=800,
            bits_checked=6400,
        )
        final.update(counter_overrides)
        probe = SweepProbe(fpga_version, final)
        result = dsi_tx.run_one_sweep(
            probe, dsi_tx.MODE_RAW, 80, 4000, 128, 16, 0,
        )
        self.assertEqual(probe.stop_count, 1)
        return result

    def test_d5_25_is_crc16_only_with_coverage_but_no_ber(self):
        result = self.run_point(
            dsi_tx.CRC16_FMAX_FPGA_VERSION,
            good_user_bytes=777,
            crc32c_fail=11,
            bit_errors=13,
            seq_errors=17,
        )

        self.assertEqual(result["checker_profile"], "crc16-fmax")
        self.assertEqual(result["result"], "PASS")
        self.assertEqual(result["bits_checked"], 6400)
        self.assertIsNone(result["ber"])
        self.assertEqual(result["good_user_bytes"], 777)
        self.assertAlmostEqual(result["effective_mbps"], 777 * 8 / 1_000_000)
        self.assertEqual(dsi_tx.checker_error_count(result), 0)

        with mock.patch("builtins.print") as output:
            dsi_tx.print_sweep_result(result)
        self.assertIn("n/a", output.call_args_list[0].args[0])

    def test_d5_25_crc16_and_protocol_errors_each_fail(self):
        for counters in ({"crc16_fail": 1}, {"protocol_errors": 1}):
            with self.subTest(counters=counters):
                result = self.run_point(
                    dsi_tx.CRC16_FMAX_FPGA_VERSION, **counters
                )
                self.assertEqual(result["result"], "FAIL")
                self.assertEqual(dsi_tx.checker_error_count(result), 1)

    def test_d5_24_retains_bit_error_ber_and_failure_behavior(self):
        result = self.run_point(
            dsi_tx.RAW_FMAX_FPGA_VERSION, bit_errors=2,
        )

        self.assertEqual(result["checker_profile"], "raw-fmax")
        self.assertEqual(result["result"], "FAIL")
        self.assertAlmostEqual(result["ber"], 2 / 6400)
        self.assertEqual(dsi_tx.checker_error_count(result), 2)

    def test_stats_print_marks_crc16_coverage_and_ber_unavailable(self):
        stats = sweep_stats(
            fpga_version=dsi_tx.CRC16_FMAX_FPGA_VERSION,
            fpga_status=1,
            error=0,
            sys50_cycles=dsi_tx.FPGA_COUNTER_HZ,
            dsi_payload_bytes=1000,
            good_user_bytes=800,
            bit_errors=0,
            bits_checked=6400,
        )

        with mock.patch("builtins.print") as output:
            dsi_tx.print_stats(stats)
        text = "\n".join(call.args[0] for call in output.call_args_list)
        self.assertIn("checker=crc16-fmax", text)
        self.assertIn("BER=n/a", text)
        self.assertIn("bits_checked is CRC16 coverage", text)


class CyclicIncrementTest(unittest.TestCase):
    def test_detects_nonzero_phase_modulo_128(self):
        phase = 0x50
        payload = bytes((phase + index) % 128 for index in range(256))

        self.assertEqual(dsi_tx.cyclic_increment_info(payload), {
            "phase": phase,
            "modulus": 128,
            "rotation_bytes": phase,
            "rotation_pixels": phase // 2,
        })

    def test_detects_nonzero_phase_modulo_256(self):
        phase = 0xC8
        payload = bytes((phase + index) % 256 for index in range(512))

        self.assertEqual(dsi_tx.cyclic_increment_info(payload), {
            "phase": phase,
            "modulus": 256,
            "rotation_bytes": phase,
            "rotation_pixels": phase // 2,
        })

    def test_rejects_odd_phase_or_corruption(self):
        self.assertIsNone(dsi_tx.cyclic_increment_info(bytes(range(1, 65))))

        payload = bytearray((0x50 + index) % 128 for index in range(256))
        payload[100] ^= 1
        self.assertIsNone(dsi_tx.cyclic_increment_info(payload))


if __name__ == "__main__":
    unittest.main()
