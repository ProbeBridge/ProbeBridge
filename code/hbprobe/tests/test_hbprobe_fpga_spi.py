#!/usr/bin/env python3

import importlib.util
from pathlib import Path
import unittest
from unittest import mock


TOOL_PATH = Path(__file__).resolve().parents[1] / "tools" / "hbprobe_fpga_spi.py"
SPEC = importlib.util.spec_from_file_location("hbprobe_fpga_spi", TOOL_PATH)
fpga_spi = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fpga_spi)


def printed_lines(print_mock):
    return [
        " ".join(str(value) for value in call.args)
        for call in print_mock.call_args_list
    ]


class FpgaSpiReleasePrimitiveTest(unittest.TestCase):
    def test_ctrl_release_uses_dedicated_vendor_request(self):
        dev = mock.Mock()

        fpga_spi.ctrl_release(dev)

        self.assertEqual(fpga_spi.REQ_FPGA_SPI_RELEASE, 0x96)
        dev.ctrl_transfer.assert_called_once_with(
            fpga_spi.CTRL_OUT,
            fpga_spi.REQ_FPGA_SPI_RELEASE,
            0,
            0,
            None,
        )

    def test_auto_release_command_classification(self):
        for command in (
            "config",
            "xfer",
            "read",
            "write",
            "qread",
            "qwrite",
            "qspi-smoke",
            "ila-capture",
            "gpio-pulse",
        ):
            with self.subTest(command=command):
                self.assertTrue(fpga_spi.command_requires_auto_release(command))

        for command in ("status", "gpio-set", "release"):
            with self.subTest(command=command):
                self.assertFalse(fpga_spi.command_requires_auto_release(command))


class FpgaSpiMainCleanupTest(unittest.TestCase):
    def setUp(self):
        self.dev = object()

    def test_success_auto_releases_before_closing_usb(self):
        events = []
        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_config",
                 side_effect=lambda *_args: events.append("work"),
             ), \
             mock.patch.object(fpga_spi, "ctrl_status", return_value={}), \
             mock.patch.object(fpga_spi, "print_status"), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_release",
                 side_effect=lambda _dev: events.append("release"),
             ) as release, \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ) as close:
            result = fpga_spi.main(["config"])

        self.assertEqual(result, 0)
        self.assertEqual(events, ["work", "release", "close"])
        release.assert_called_once_with(self.dev)
        close.assert_called_once_with(self.dev)

    def test_early_return_still_auto_releases(self):
        events = []
        failed_result = {"error": -1}
        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_xfer",
                 side_effect=lambda *_args: events.append("work") or failed_result,
             ), \
             mock.patch.object(fpga_spi, "print_result"), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_release",
                 side_effect=lambda _dev: events.append("release"),
             ), \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ):
            result = fpga_spi.main(["xfer", "0xaa"])

        self.assertEqual(result, 1)
        self.assertEqual(events, ["work", "release", "close"])

    def test_runtime_error_still_auto_releases_and_is_preserved(self):
        events = []

        def fail_work(*_args):
            events.append("work")
            raise RuntimeError("primary failure")

        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(fpga_spi, "ctrl_config", side_effect=fail_work), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_release",
                 side_effect=lambda _dev: events.append("release"),
             ), \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ):
            with self.assertRaisesRegex(RuntimeError, "primary failure"):
                fpga_spi.main(["config"])

        self.assertEqual(events, ["work", "release", "close"])

    def test_keyboard_interrupt_still_auto_releases_and_is_preserved(self):
        events = []

        def interrupt_work(*_args):
            events.append("work")
            raise KeyboardInterrupt()

        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(fpga_spi, "ctrl_config", side_effect=interrupt_work), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_release",
                 side_effect=lambda _dev: events.append("release"),
             ), \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ):
            with self.assertRaises(KeyboardInterrupt):
                fpga_spi.main(["config"])

        self.assertEqual(events, ["work", "release", "close"])

    def test_status_is_read_only_and_does_not_release_fpga_spi(self):
        events = []
        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_status",
                 side_effect=lambda _dev: events.append("status") or {},
             ), \
             mock.patch.object(fpga_spi, "print_status"), \
             mock.patch.object(fpga_spi, "ctrl_release") as release, \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ):
            result = fpga_spi.main(["status"])

        self.assertEqual(result, 0)
        self.assertEqual(events, ["status", "close"])
        release.assert_not_called()

    def test_gpio_set_keeps_hold_and_prints_release_warning(self):
        events = []
        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_gpio_set",
                 side_effect=lambda *_args: events.append("gpio-set"),
             ), \
             mock.patch.object(fpga_spi, "ctrl_status", return_value={}), \
             mock.patch.object(fpga_spi, "print_status"), \
             mock.patch.object(fpga_spi, "ctrl_release") as release, \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ), \
             mock.patch("builtins.print") as output:
            result = fpga_spi.main(["gpio-set", "--cs", "1"])

        self.assertEqual(result, 0)
        self.assertEqual(events, ["gpio-set", "close"])
        release.assert_not_called()
        self.assertTrue(
            any(
                "held" in line.lower() and "release" in line.lower()
                for line in printed_lines(output)
            ),
            "gpio-set must explain that GPIO levels remain held until release",
        )

    def test_explicit_release_runs_once_without_auto_release(self):
        events = []
        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_release",
                 side_effect=lambda _dev: events.append("release"),
             ) as release, \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_status",
                 side_effect=lambda _dev: events.append("status") or {},
             ), \
             mock.patch.object(fpga_spi, "print_status"), \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ):
            result = fpga_spi.main(["release"])

        self.assertEqual(result, 0)
        self.assertEqual(events, ["release", "status", "close"])
        release.assert_called_once_with(self.dev)

    def test_release_failure_does_not_mask_primary_error(self):
        events = []

        def fail_work(*_args):
            events.append("work")
            raise RuntimeError("primary failure")

        def fail_release(_dev):
            events.append("release")
            raise OSError("release failure")

        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(fpga_spi, "ctrl_config", side_effect=fail_work), \
             mock.patch.object(fpga_spi, "ctrl_release", side_effect=fail_release), \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ), \
             mock.patch("builtins.print") as output:
            with self.assertRaisesRegex(RuntimeError, "primary failure"):
                fpga_spi.main(["config"])

        self.assertEqual(events, ["work", "release", "close"])
        self.assertTrue(
            any(
                "release" in line.lower() and "failure" in line.lower()
                for line in printed_lines(output)
            ),
            "secondary RELEASE failure must be reported",
        )

    def test_release_failure_without_primary_error_is_propagated_after_close(self):
        events = []

        def fail_release(_dev):
            events.append("release")
            raise OSError("release failure")

        with mock.patch.object(fpga_spi, "find_device", return_value=self.dev), \
             mock.patch.object(
                 fpga_spi,
                 "ctrl_config",
                 side_effect=lambda *_args: events.append("work"),
             ), \
             mock.patch.object(fpga_spi, "ctrl_status", return_value={}), \
             mock.patch.object(fpga_spi, "print_status"), \
             mock.patch.object(fpga_spi, "ctrl_release", side_effect=fail_release), \
             mock.patch.object(
                 fpga_spi,
                 "close_device",
                 side_effect=lambda _dev: events.append("close"),
             ):
            with self.assertRaisesRegex(OSError, "release failure"):
                fpga_spi.main(["config"])

        self.assertEqual(events, ["work", "release", "close"])


class UsbDeviceCleanupTest(unittest.TestCase):
    def test_close_device_releases_interface_and_disposes_resources(self):
        dev = object()
        with mock.patch.object(fpga_spi.usb.util, "release_interface") as release, \
             mock.patch.object(fpga_spi.usb.util, "dispose_resources") as dispose:
            fpga_spi.close_device(dev)

        release.assert_called_once_with(dev, fpga_spi.INTERFACE_DAP)
        dispose.assert_called_once_with(dev)

    def test_dispose_resources_runs_when_release_interface_fails(self):
        dev = object()
        release_error = fpga_spi.usb.core.USBError("release interface failure")
        with mock.patch.object(
            fpga_spi.usb.util,
            "release_interface",
            side_effect=release_error,
        ) as release, mock.patch.object(
            fpga_spi.usb.util,
            "dispose_resources",
        ) as dispose:
            fpga_spi.close_device(dev)

        release.assert_called_once_with(dev, fpga_spi.INTERFACE_DAP)
        dispose.assert_called_once_with(dev)


if __name__ == "__main__":
    unittest.main()
