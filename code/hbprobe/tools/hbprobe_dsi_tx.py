#!/usr/bin/env python3
"""Control and sweep the HBProbe ESP32-P4 DSI-to-FPGA payload test."""

import argparse
import csv
import statistics
import struct
import sys
import time
from contextlib import contextmanager
from pathlib import Path

try:
    import usb.core as usb_core
    import usb.util as usb_util
except ImportError as exc:
    usb_core = None
    usb_util = None
    USB_IMPORT_ERROR = exc
else:
    USB_IMPORT_ERROR = None

try:
    import libusb_package
except ImportError:
    libusb_package = None


VID = 0x0D28
PID = 0x0205
INTERFACE_DAP = 2

CTRL_OUT = 0x40
CTRL_IN = 0xC0

REQ_DSI_TX_CONFIG = 0xB0
REQ_DSI_TX_START = 0xB1
REQ_DSI_TX_STOP = 0xB2
REQ_DSI_TX_STATUS = 0xB3
REQ_DSI_TX_STATS_CLEAR = 0xB4
REQ_DSI_TX_STATS_SNAPSHOT = 0xB5
REQ_DSI_TX_PHY_DEBUG = 0xB6
REQ_DSI_TX_LDO_DEBUG = 0xB7
REQ_FPGA_SPI_CONFIG = 0x90
REQ_FPGA_SPI_XFER = 0x92
REQ_FPGA_SPI_RESULT = 0x93
REQ_FPGA_SPI_RELEASE = 0x96

CONFIG_MAGIC = 0x44534943
CONFIG_VERSION = 1
STATUS_MAGIC = 0x44534954
STATUS_VERSION = 1
STATS_MAGIC = 0x44534953
STATS_VERSION = 1

MODE_RAW = 0
MODE_PRBS31 = 1
MODE_BER_VERTICAL = 2
MODE_RAW_TRACE = 3
MODE_BY_NAME = {
    "raw": MODE_RAW,
    "prbs31": MODE_PRBS31,
    "ber": MODE_BER_VERTICAL,
    "trace": MODE_RAW_TRACE,
}
MODE_NAMES = {value: name for name, value in MODE_BY_NAME.items()}
STATE_NAMES = {
    0: "off",
    1: "starting",
    2: "running",
    3: "stopping",
    4: "error",
}

CONFIG_STRUCT = struct.Struct("<IHHIIIII")
STATUS_STRUCT = struct.Struct("<IHHIIi" + "I" * 22)
STATS_STRUCT = struct.Struct("<IHHBBHi" + "Q" * 12)
FPGA_SPI_XFER_STRUCT = struct.Struct("<HHI64s")
FPGA_SPI_RESULT_STRUCT = struct.Struct("<IHHIIiII64s")
FPGA_SPI_RESULT_MAGIC = 0x46535052
FPGA_SPI_MAX_XFER = 64
FPGA_SPI_F_RAW = 0
FPGA_SPI_F_WRITE = 3
FPGA_SPI_F_READ = 4

CONFIG_KEYS = (
    "magic", "version", "size", "mode", "lane_mbps", "pclk_khz",
    "h_active", "v_active",
)
STATUS_KEYS = (
    "magic", "version", "state", "enabled", "active", "last_error",
    "mode", "lane_mbps", "pclk_khz", "actual_pclk_hz", "h_active",
    "v_active", "frame_bytes", "start_count", "stop_count",
    "ldo_acquired", "ldo_channel", "ldo_voltage_mv", "fpga_id",
    "fpga_version", "fpga_status", "fpga_lp", "fpga_term",
    "dsi_host_version", "dsi_host_int_st0", "dsi_host_int_st1",
    "dsi_bridge_int_raw", "dsi_bridge_int_st",
)
COUNTER_KEYS = (
    "sys50_cycles",
    "byteclk_edges",
    "sot",
    "target_packets",
    "dsi_payload_bytes",
    "good_user_bytes",
    "crc16_fail",
    "crc32c_fail",
    "bit_errors",
    "bits_checked",
    "seq_errors",
    "protocol_errors",
)
STATS_HEADER_KEYS = (
    "magic", "version", "counter_count", "fpga_version", "fpga_status",
    "reserved", "error",
)

DSI_DPI_SOURCE_HZ = 240_000_000
DSI_DPI_MAX_DIV = 256
DSI_LANE_MBPS_MAX = 1200
DSI_LANES = 2
DSI_BYTES_PER_PIXEL = 2
DSI_H_BLANK = 3
DSI_V_BLANK = 3
DSI_H_ACTIVE_MAX = 1920
DSI_TIMING_MAX = 4095
DSI_TRANSPORT_HEADER = 32
DSI_LINE_OVERHEAD_BYTES = 32
FPGA_COUNTER_HZ = 50_000_000
U64_MASK = (1 << 64) - 1

TRACE_FPGA_ID = 0xD5
TRACE_FPGA_VERSION = 0x22
TRACE_FORMAT_VERSION = 1
TRACE_WORD_COUNT = 512
TRACE_BURST_BYTES = 56
TRACE_READY_MASK = 0xB0
TRACE_READY_VALUE = 0xA0
TRACE_TERM_RELEASE_HELD = 0x04
TRACE_HASH_INIT = 0x6D5A56E9
TRACE_HASH_XOR = 0x9E3779B9
TRACE_PROFILE_LANE_MBPS = 80
TRACE_PROFILE_PCLK_KHZ = 4000
TRACE_PROFILE_WIDTH = 64
TRACE_PROFILE_HEIGHT = 16
TRACE_PAYLOAD_BYTES = TRACE_PROFILE_WIDTH * DSI_BYTES_PER_PIXEL
TRACE_DATA_TYPE = 0x0E

DYNAMIC_DELAY_FPGA_ID = 0xD5
RAW_FMAX_FPGA_VERSION = 0x24
CRC16_FMAX_FPGA_VERSION = 0x25
CLOCK_DELAY_FPGA_VERSION = 0x26
SESSION_RESET_FPGA_VERSION = 0x27
PHASE_CALIB_FPGA_VERSION = 0x28
CLOCK_DELAY_FPGA_VERSIONS = (
    CLOCK_DELAY_FPGA_VERSION,
    SESSION_RESET_FPGA_VERSION,
    PHASE_CALIB_FPGA_VERSION,
)
PHASE_CALIB_FPGA_VERSIONS = (PHASE_CALIB_FPGA_VERSION,)
CRC16_ONLY_FPGA_VERSIONS = (
    CRC16_FMAX_FPGA_VERSION,
    CLOCK_DELAY_FPGA_VERSION,
    SESSION_RESET_FPGA_VERSION,
    PHASE_CALIB_FPGA_VERSION,
)
DYNAMIC_DELAY_FPGA_VERSION = RAW_FMAX_FPGA_VERSION
DYNAMIC_DELAY_FPGA_VERSIONS = (
    RAW_FMAX_FPGA_VERSION,
    CRC16_FMAX_FPGA_VERSION,
    CLOCK_DELAY_FPGA_VERSION,
    SESSION_RESET_FPGA_VERSION,
    PHASE_CALIB_FPGA_VERSION,
)
DYNAMIC_DELAY_REG_ID = 0x00
DYNAMIC_DELAY_REG_VERSION = 0x01
DYNAMIC_DELAY_REG_STATUS = 0x03
DYNAMIC_DELAY_REG_TERM = 0x28
DYNAMIC_DELAY_REG_TARGET0 = 0x38
DYNAMIC_DELAY_REG_TARGET1 = 0x39
DYNAMIC_DELAY_REG_COMMAND = 0x3A
DYNAMIC_DELAY_REG_CONTROL = 0x3B
DYNAMIC_DELAY_REG_APPLIED0 = 0x3C
DYNAMIC_DELAY_REG_APPLIED1 = 0x3D
DYNAMIC_DELAY_REG_TARGET_CLOCK = 0x3E
DYNAMIC_DELAY_REG_APPLIED_CLOCK = 0x3F
DYNAMIC_DELAY_REG_CLOCK_STATE = 0x40
DYNAMIC_DELAY_REG_PHASE_TARGET = 0x41
DYNAMIC_DELAY_REG_PHASE_STATUS = 0x42
DYNAMIC_DELAY_COMMAND_APPLY = 0x01
DYNAMIC_DELAY_COMMAND_CLEAR_REJECT = 0x02
DYNAMIC_DELAY_CONTROL_SUPPORTED = 0x01
DYNAMIC_DELAY_CONTROL_APPLY_ALLOWED = 0x02
DYNAMIC_DELAY_CONTROL_BUSY = 0x04
DYNAMIC_DELAY_CONTROL_APPLY_TOGGLE = 0x08
DYNAMIC_DELAY_CONTROL_ACK_TOGGLE = 0x10
DYNAMIC_DELAY_CONTROL_REJECTED = 0x20
DYNAMIC_DELAY_CONTROL_FLAG0 = 0x40
DYNAMIC_DELAY_CONTROL_FLAG1 = 0x80
DYNAMIC_DELAY_STATUS_ALIVE = 0x01
DYNAMIC_DELAY_STATUS_HS_ACTIVE = 0x08
DYNAMIC_DELAY_TERM_RELEASE_HELD = 0x04
DYNAMIC_DELAY_CLOCK_DF = 0x01
DYNAMIC_DELAY_RX_RESET_HOLD = 0x02
DYNAMIC_DELAY_PHASE_APPLIED_MASK = 0x03
DYNAMIC_DELAY_PHASE_WRITE_ALLOWED = 0x04
DYNAMIC_DELAY_PHASE_READY = 0x08
DYNAMIC_DELAY_PHASE_BUSY = 0x10
DYNAMIC_DELAY_PHASE_CALIB_ACTIVE = 0x20
DYNAMIC_DELAY_PHASE_ALIGNER_HOLD = 0x40
DYNAMIC_DELAY_PHASE_SUPPORTED = 0x80
DYNAMIC_DELAY_MAX_TAP = 127
DYNAMIC_DELAY_MAX_PHASE = 3
DYNAMIC_DELAY_APPLY_TIMEOUT_S = 1.0
DYNAMIC_DELAY_POLL_INTERVAL_S = 0.005


def parse_int(value):
    return int(value, 0)


def parse_phase(value):
    parsed = parse_int(value)
    if not 0 <= parsed <= DYNAMIC_DELAY_MAX_PHASE:
        raise argparse.ArgumentTypeError(
            f"RX phase must be 0..{DYNAMIC_DELAY_MAX_PHASE}"
        )
    return parsed


def positive_float(value):
    parsed = float(value)
    if parsed <= 0.0:
        raise argparse.ArgumentTypeError("value must be greater than zero")
    return parsed


def describe_start_status(status):
    state = status.get("state", -1)
    last_error = int(status.get("last_error", 0))
    return (
        f"device state={STATE_NAMES.get(state, state)} "
        f"active={status.get('active', '?')} "
        f"last_error={last_error} (0x{last_error & 0xFFFFFFFF:08x}) "
        f"fpga={int(status.get('fpga_id', 0)):02x}/"
        f"{int(status.get('fpga_version', 0)):02x} "
        f"status=0x{int(status.get('fpga_status', 0)):02x} "
        f"term=0x{int(status.get('fpga_term', 0)):02x}"
    )


class DsiStartError(RuntimeError):
    def __init__(self, message, dsi_status=None):
        super().__init__(message)
        self.dsi_status = dsi_status


def annotate_cleanup_error(primary_error, cleanup_error, operation):
    message = f"{operation} cleanup also failed: {cleanup_error}"
    if hasattr(primary_error, "add_note"):
        primary_error.add_note(message)
    try:
        primary_error.cleanup_error = cleanup_error
    except (AttributeError, TypeError):
        pass


@contextmanager
def fpga_spi_session(probe, clock_hz=5_000_000, mode=0):
    primary_error = None
    try:
        probe.fpga_spi_config(clock_hz=clock_hz, mode=mode)
        yield
    except BaseException as exc:
        primary_error = exc
        raise
    finally:
        try:
            probe.fpga_spi_release()
        except BaseException as cleanup_error:
            if primary_error is None:
                raise
            annotate_cleanup_error(
                primary_error, cleanup_error, "FPGA SPI release"
            )


def usb_backend():
    if libusb_package is None:
        return None
    return libusb_package.get_libusb1_backend()


class HBProbe:
    def __init__(self, vid, pid, timeout_ms):
        if usb_core is None:
            raise RuntimeError(
                "PyUSB is required (pip install pyusb libusb-package)"
            ) from USB_IMPORT_ERROR
        self.timeout_ms = timeout_ms
        self.claimed = False
        self.dev = usb_core.find(
            idVendor=vid, idProduct=pid, backend=usb_backend()
        )
        if self.dev is None:
            raise RuntimeError(f"HBProbe {vid:04x}:{pid:04x} not found")
        try:
            self.dev.set_configuration()
        except usb_core.USBError:
            pass
        try:
            if self.dev.is_kernel_driver_active(INTERFACE_DAP):
                self.dev.detach_kernel_driver(INTERFACE_DAP)
        except (NotImplementedError, usb_core.USBError):
            pass
        try:
            usb_util.claim_interface(self.dev, INTERFACE_DAP)
            self.claimed = True
        except usb_core.USBError:
            pass

    def close(self):
        if self.dev is None:
            return
        if self.claimed:
            try:
                usb_util.release_interface(self.dev, INTERFACE_DAP)
            except usb_core.USBError:
                pass
        usb_util.dispose_resources(self.dev)
        self.dev = None

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        self.close()

    def _out(self, request, payload=None, value=0, index=0):
        try:
            self.dev.ctrl_transfer(
                CTRL_OUT, request, value, index, payload,
                timeout=self.timeout_ms,
            )
        except usb_core.USBError as exc:
            raise RuntimeError(
                f"USB OUT request 0x{request:02x} failed: {exc}"
            ) from exc

    def _in(self, request, size):
        try:
            return bytes(self.dev.ctrl_transfer(
                CTRL_IN, request, 0, 0, size, timeout=self.timeout_ms
            ))
        except usb_core.USBError as exc:
            raise RuntimeError(
                f"USB IN request 0x{request:02x} failed: {exc}"
            ) from exc

    def configure(self, mode, lane_mbps, pclk_khz, width, height):
        payload = CONFIG_STRUCT.pack(
            CONFIG_MAGIC,
            CONFIG_VERSION,
            CONFIG_STRUCT.size,
            mode,
            lane_mbps,
            pclk_khz,
            width,
            height,
        )
        self._out(REQ_DSI_TX_CONFIG, payload)

    def start(self):
        try:
            self._out(REQ_DSI_TX_START)
        except RuntimeError as exc:
            try:
                status = self.status()
            except Exception as status_exc:
                raise DsiStartError(
                    f"{exc}; DSI STATUS unavailable: {status_exc}"
                ) from exc
            raise DsiStartError(
                f"{exc}; {describe_start_status(status)}", status
            ) from exc

    def stop(self):
        self._out(REQ_DSI_TX_STOP)

    def clear(self):
        self._out(REQ_DSI_TX_STATS_CLEAR)

    def set_phy_hsfreq(self, hsfreq):
        if hsfreq is None:
            value = 0
        else:
            if not 0 <= hsfreq <= 0x3F:
                raise ValueError("HSFREQRANGE must be 0..0x3f")
            value = (1 << 15) | hsfreq
        self._out(REQ_DSI_TX_PHY_DEBUG, value=value)

    def set_phy_ldo_voltage(self, voltage_mv):
        if voltage_mv is None:
            value = 0
        else:
            if not 2250 <= voltage_mv <= 2750:
                raise ValueError("MIPI D-PHY LDO voltage must be 2250..2750 mV")
            value = voltage_mv
        self._out(REQ_DSI_TX_LDO_DEBUG, value=value)

    def status(self):
        raw = self._in(REQ_DSI_TX_STATUS, STATUS_STRUCT.size)
        if len(raw) != STATUS_STRUCT.size:
            raise RuntimeError(
                f"short DSI status: got {len(raw)}, expected {STATUS_STRUCT.size}"
            )
        status = dict(zip(STATUS_KEYS, STATUS_STRUCT.unpack(raw)))
        if status["magic"] != STATUS_MAGIC:
            raise RuntimeError(f"bad DSI status magic 0x{status['magic']:08x}")
        if status["version"] != STATUS_VERSION:
            raise RuntimeError(f"unsupported DSI status version {status['version']}")
        return status

    def stats(self):
        raw = self._in(REQ_DSI_TX_STATS_SNAPSHOT, STATS_STRUCT.size)
        if len(raw) != STATS_STRUCT.size:
            raise RuntimeError(
                f"short DSI stats: got {len(raw)}, expected {STATS_STRUCT.size}"
            )
        unpacked = STATS_STRUCT.unpack(raw)
        stats = dict(zip(STATS_HEADER_KEYS, unpacked[:7]))
        stats.update(zip(COUNTER_KEYS, unpacked[7:]))
        if stats["magic"] != STATS_MAGIC:
            raise RuntimeError(f"bad DSI stats magic 0x{stats['magic']:08x}")
        if stats["version"] != STATS_VERSION:
            raise RuntimeError(f"unsupported DSI stats version {stats['version']}")
        if stats["counter_count"] != len(COUNTER_KEYS):
            raise RuntimeError(
                f"counter ABI mismatch: device={stats['counter_count']}, "
                f"host={len(COUNTER_KEYS)}"
            )
        return stats

    def fpga_spi_config(self, clock_hz=5_000_000, mode=0):
        clock_khz = clock_hz // 1000
        if clock_khz <= 0 or clock_khz > 0xFFFF:
            raise ValueError("FPGA SPI clock must be 1 kHz..65.535 MHz")
        self._out(REQ_FPGA_SPI_CONFIG, value=clock_khz, index=mode & 3)

    def fpga_spi_release(self):
        self._out(REQ_FPGA_SPI_RELEASE)

    def fpga_spi_xfer(self, tx, rx_len=None, flags=FPGA_SPI_F_RAW):
        tx = bytes(tx)
        if rx_len is None:
            rx_len = len(tx)
        if len(tx) > FPGA_SPI_MAX_XFER or not 0 <= rx_len <= FPGA_SPI_MAX_XFER:
            raise ValueError("FPGA SPI transfer length must be at most 64 bytes")
        request = FPGA_SPI_XFER_STRUCT.pack(
            len(tx), rx_len, flags, tx + bytes(FPGA_SPI_MAX_XFER - len(tx))
        )
        self._out(REQ_FPGA_SPI_XFER, request)
        raw = self._in(REQ_FPGA_SPI_RESULT, FPGA_SPI_RESULT_STRUCT.size)
        if len(raw) != FPGA_SPI_RESULT_STRUCT.size:
            raise RuntimeError(
                f"short FPGA SPI result: got {len(raw)}, "
                f"expected {FPGA_SPI_RESULT_STRUCT.size}"
            )
        (magic, version, _reserved, actual_tx_len, actual_rx_len, error,
         _irq_level, _transfer_count, data) = FPGA_SPI_RESULT_STRUCT.unpack(raw)
        if magic != FPGA_SPI_RESULT_MAGIC or version != 1:
            raise RuntimeError(
                f"bad FPGA SPI result header magic=0x{magic:08x} "
                f"version={version}"
            )
        if actual_tx_len != len(tx) or actual_rx_len != rx_len:
            raise RuntimeError(
                f"FPGA SPI result length mismatch tx={actual_tx_len}/{len(tx)} "
                f"rx={actual_rx_len}/{rx_len}"
            )
        if error != 0:
            raise RuntimeError(f"FPGA SPI transfer failed with device error {error}")
        return data[:actual_rx_len]

    def fpga_reg_read8(self, address):
        header = bytes((0x03, 0, 0, 0, address & 0xFF))
        return self.fpga_spi_xfer(header, 1, FPGA_SPI_F_READ)[0]

    def fpga_reg_write8(self, address, value):
        request = bytes((0x02, 0, 0, 0, address & 0xFF, value & 0xFF))
        self.fpga_spi_xfer(request, 0, FPGA_SPI_F_WRITE)

    def fpga_trace_burst_read(self, length):
        if length <= 0 or length > TRACE_BURST_BYTES:
            raise ValueError(f"trace burst must be 1..{TRACE_BURST_BYTES} bytes")
        request = bytearray(length + 5)
        request[0] = 0x0B
        request[4] = length
        response = self.fpga_spi_xfer(request, len(request), FPGA_SPI_F_RAW)
        return response[5:]


def validate_config(mode, lane_mbps, pclk_khz, width, height):
    if mode in (MODE_BER_VERTICAL, MODE_RAW_TRACE):
        return None
    if mode not in (MODE_RAW, MODE_PRBS31):
        return "mode is not supported"
    if mode == MODE_RAW and width % 128:
        return "raw width must be a multiple of 128 pixels"
    if not 80 <= lane_mbps <= DSI_LANE_MBPS_MAX:
        return f"lane rate must be 80..{DSI_LANE_MBPS_MAX} Mbps"
    if not 938 <= pclk_khz <= 240_000:
        return "pixel clock must be 938..240000 kHz"
    if not DSI_TRANSPORT_HEADER // DSI_BYTES_PER_PIXEL <= width <= DSI_H_ACTIVE_MAX:
        return "width must be 16..1920 pixels"
    if width + DSI_H_BLANK > DSI_TIMING_MAX:
        return "horizontal timing exceeds 4095 pixels"
    if height <= 0 or height + DSI_V_BLANK > DSI_TIMING_MAX:
        return "vertical timing exceeds 4095 lines"
    frame_bytes = width * height * DSI_BYTES_PER_PIXEL
    if frame_bytes & 7:
        return "frame byte count must be divisible by 8"

    requested_hz = pclk_khz * 1000
    divider = (DSI_DPI_SOURCE_HZ + requested_hz // 2) // requested_hz
    if divider == 0 or divider > DSI_DPI_MAX_DIV:
        return "pixel-clock divider is outside 1..256"
    actual_hz = DSI_DPI_SOURCE_HZ // divider
    if actual_hz < requested_hz:
        return f"rounded actual pixel clock {actual_hz} Hz is below request"

    h_total = width + DSI_H_BLANK
    adjusted_h_total = (
        actual_hz * h_total + requested_hz // 2
    ) // requested_hz
    if adjusted_h_total > DSI_TIMING_MAX:
        return "adjusted horizontal timing exceeds 4095 pixels"

    word_count = width * DSI_BYTES_PER_PIXEL
    required_bits = (word_count + DSI_LINE_OVERHEAD_BYTES) * 8
    available = DSI_LANES * lane_mbps * 1_000_000 * h_total
    if required_bits * requested_hz > available:
        return "pixel clock exceeds the two-lane DSI line budget"
    return None


def actual_pclk_hz(pclk_khz):
    requested_hz = pclk_khz * 1000
    divider = (DSI_DPI_SOURCE_HZ + requested_hz // 2) // requested_hz
    return DSI_DPI_SOURCE_HZ // divider


def auto_pclk_khz(mode, lane_mbps, width, height, utilization):
    if mode in (MODE_BER_VERTICAL, MODE_RAW_TRACE):
        return 4000
    h_total = width + DSI_H_BLANK
    required_bits = (
        width * DSI_BYTES_PER_PIXEL + DSI_LINE_OVERHEAD_BYTES
    ) * 8
    line_budget_hz = (
        DSI_LANES * lane_mbps * 1_000_000 * h_total / required_bits
    )
    limit_hz = min(DSI_DPI_SOURCE_HZ, line_budget_hz * utilization)
    # The driver expands htotal when the integer-divider clock is above the
    # requested clock, so the request itself need not be a divider frequency.
    for candidate_khz in range(int(limit_hz // 1000), 937, -1):
        if validate_config(
            mode, lane_mbps, candidate_khz, width, height
        ) is None:
            return candidate_khz
    raise ValueError(
        f"no valid pixel clock for {lane_mbps} Mbps at {width}x{height}"
    )


def parse_number_spec(spec, minimum, maximum, label):
    values = []
    for item in spec.split(","):
        item = item.strip()
        if not item:
            continue
        if ":" not in item:
            values.append(parse_int(item))
            continue
        parts = item.split(":")
        if len(parts) not in (2, 3):
            raise ValueError(f"bad {label} range {item!r}")
        start = parse_int(parts[0])
        stop = parse_int(parts[1])
        step = parse_int(parts[2]) if len(parts) == 3 else (1 if stop >= start else -1)
        if step == 0 or (stop - start) * step < 0:
            raise ValueError(f"bad {label} range step in {item!r}")
        end = stop + (1 if step > 0 else -1)
        values.extend(range(start, end, step))
    values = list(dict.fromkeys(values))
    if not values:
        raise ValueError(f"empty {label} specification")
    bad = [value for value in values if not minimum <= value <= maximum]
    if bad:
        raise ValueError(
            f"{label} values must be {minimum}..{maximum}: {bad}"
        )
    return values


def make_tap_values(minimum, maximum, step, required=()):
    """Return ordered tap candidates, including range endpoints and anchors."""
    if not 0 <= minimum <= maximum <= DYNAMIC_DELAY_MAX_TAP:
        raise ValueError(
            f"tap range must satisfy 0 <= min <= max <= "
            f"{DYNAMIC_DELAY_MAX_TAP}"
        )
    if step <= 0:
        raise ValueError("tap step must be greater than zero")

    values = list(range(minimum, maximum + 1, step))
    values.append(maximum)
    for tap in required:
        if not minimum <= tap <= maximum:
            raise ValueError(f"required tap {tap} is outside {minimum}..{maximum}")
        values.append(tap)
    return sorted(set(values))


def longest_pass_window(samples):
    """Select the earliest longest run of passing, ascending tap samples."""
    samples = list(samples)
    if not samples:
        raise ValueError("at least one tap sample is required")

    previous = None
    current = []
    windows = []
    for tap, passed in samples:
        if previous is not None and tap <= previous:
            raise ValueError("tap samples must be strictly increasing")
        previous = tap
        if passed:
            current.append(tap)
        elif current:
            windows.append(current)
            current = []
    if current:
        windows.append(current)
    if not windows:
        return None

    # Candidate grids are normally uniform. Span is only a secondary tie-break
    # for a shortened final grid interval; an exact tie keeps the lower window.
    winner = max(windows, key=lambda window: (len(window), window[-1] - window[0]))
    center_index = (len(winner) - 1) // 2
    start_index = next(
        index for index, (tap, _passed) in enumerate(samples)
        if tap == winner[0]
    )
    return {
        "start_tap": winner[0],
        "end_tap": winner[-1],
        "center_tap": winner[center_index],
        "sample_count": len(winner),
        "start_index": start_index,
        "end_index": start_index + len(winner) - 1,
    }


def refinement_taps(coarse_taps, coarse_window, fine_step):
    """Cover a coarse selection plus one measured neighbor on each side."""
    if not coarse_taps:
        raise ValueError("at least one coarse tap is required")
    if coarse_window is None:
        raise ValueError("a coarse selection window is required")
    if fine_step <= 0:
        raise ValueError("fine tap step must be greater than zero")

    start_index = coarse_window["start_index"]
    end_index = coarse_window["end_index"]
    if not (0 <= start_index <= end_index < len(coarse_taps)):
        raise ValueError("coarse window indices are outside the tap grid")
    minimum = coarse_taps[max(0, start_index - 1)]
    maximum = coarse_taps[min(len(coarse_taps) - 1, end_index + 1)]
    return make_tap_values(
        minimum,
        maximum,
        fine_step,
        required=(coarse_window["center_tap"],),
    )


def counter_delta(before, after):
    return {
        key: (after[key] - before[key]) & U64_MASK
        for key in COUNTER_KEYS
    }


def crc16_csi2(payload):
    crc = 0xFFFF
    for value in payload:
        for bit in range(8):
            if (crc ^ (value >> bit)) & 1:
                crc = ((crc >> 1) ^ 0x8408) & 0xFFFF
            else:
                crc = (crc >> 1) & 0xFFFF
    return crc


def csi2_ecc24(data_id, data0, data1):
    value = data_id | (data0 << 8) | (data1 << 16)
    masks = (
        (0, 1, 2, 4, 5, 7, 10, 11, 13, 16, 20, 21, 22, 23),
        (0, 1, 3, 4, 6, 8, 10, 12, 14, 17, 20, 21, 22, 23),
        (0, 2, 3, 5, 6, 9, 11, 12, 15, 18, 20, 21, 22),
        (1, 2, 3, 7, 8, 9, 13, 14, 15, 19, 20, 21, 23),
        (4, 5, 6, 7, 8, 9, 16, 17, 18, 19, 20, 22, 23),
        (10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 21, 22, 23),
    )
    ecc = 0
    for index, mask in enumerate(masks):
        parity = 0
        for bit in mask:
            parity ^= (value >> bit) & 1
        ecc |= parity << index
    return ecc


def trace_hash(words):
    value = TRACE_HASH_INIT
    for word in words:
        value = ((value << 5) & 0xFFFFFFFF) | (value >> 27)
        value ^= word ^ TRACE_HASH_XOR
    return value & 0xFFFFFFFF


def find_first_raw_packet(wire_bytes):
    for offset in range(max(0, len(wire_bytes) - 5)):
        if wire_bytes[offset] & 0x3F != TRACE_DATA_TYPE:
            continue
        word_count = wire_bytes[offset + 1] | (wire_bytes[offset + 2] << 8)
        if word_count != TRACE_PAYLOAD_BYTES:
            continue
        packet_end = offset + 4 + word_count + 2
        if packet_end > len(wire_bytes):
            continue
        header = wire_bytes[offset:offset + 4]
        payload = wire_bytes[offset + 4:offset + 4 + word_count]
        crc_bytes = wire_bytes[offset + 4 + word_count:packet_end]
        return {
            "offset": offset,
            "header": header,
            "payload": payload,
            "wire_crc": crc_bytes[0] | (crc_bytes[1] << 8),
            "calculated_crc": crc16_csi2(payload),
            "expected_ecc": csi2_ecc24(header[0], header[1], header[2]),
        }
    return None


def cyclic_increment_info(payload):
    if not payload or payload[0] & 1:
        return None
    phase = payload[0]
    for modulus in (128, 256):
        if all(
            value == (phase + index) % modulus
            for index, value in enumerate(payload)
        ):
            return {
                "phase": phase,
                "modulus": modulus,
                "rotation_bytes": phase,
                "rotation_pixels": phase // 2,
            }
    return None


def analyze_trace(words, frozen_hash, frozen_last_word):
    if len(words) != TRACE_WORD_COUNT:
        raise ValueError(
            f"trace must contain {TRACE_WORD_COUNT} words, got {len(words)}"
        )
    tag_errors = [
        index for index, word in enumerate(words)
        if ((word >> 28) & 0xF) != (index & 0xF)
    ]
    hs_copy_errors = [
        index for index, word in enumerate(words)
        if ((word >> 27) & 1) != ((word >> 26) & 1)
    ]
    hs_inactive = [
        index for index, word in enumerate(words)
        if ((word >> 26) & 0x3) != 0x3
    ]
    wire_bytes = bytes(
        byte
        for word in words
        for byte in (word & 0xFF, (word >> 8) & 0xFF)
    )
    calculated_hash = trace_hash(words)
    packet = find_first_raw_packet(wire_bytes)
    payload_increment = (
        cyclic_increment_info(packet["payload"]) if packet is not None else None
    )
    return {
        "words": words,
        "wire_bytes": wire_bytes,
        "tag_errors": tag_errors,
        "hs_copy_errors": hs_copy_errors,
        "hs_inactive": hs_inactive,
        "frozen_hash": frozen_hash,
        "calculated_hash": calculated_hash,
        "hash_match": calculated_hash == frozen_hash,
        "frozen_last_word": frozen_last_word,
        "last_word_match": words[-1] == frozen_last_word,
        "packet": packet,
        "payload_increment": payload_increment,
        "payload_match": payload_increment is not None,
        "ecc_match": packet is not None and packet["header"][3] == packet["expected_ecc"],
        "crc_match": packet is not None and packet["wire_crc"] == packet["calculated_crc"],
    }


def read_le_register(probe, address, byte_count):
    value = 0
    for index in range(byte_count):
        value |= probe.fpga_reg_read8(address + index) << (index * 8)
    return value


def require_delay_dsi_release(status):
    # A failed synchronous START leaves the lifecycle in ERROR even after its
    # cleanup path has released HS, LDO3, and FPGA termination.  That released
    # ERROR state is the one in which changing the sampling point is most
    # useful, so judge safety from both lifecycle and physical-owner state.
    if status["state"] not in (0, 4) or status["active"]:
        raise RuntimeError(
            "IODELAY access requires DSI off or released-error state with "
            "active=0; run stop first"
        )
    if status["ldo_acquired"]:
        raise RuntimeError("IODELAY access requires the DSI LDO owner released")
    if (status["fpga_id"] != DYNAMIC_DELAY_FPGA_ID or
            status["fpga_version"] not in DYNAMIC_DELAY_FPGA_VERSIONS):
        raise RuntimeError(
            "dynamic IODELAY requires FPGA d5/24 through d5/28, got "
            f"{status['fpga_id']:02x}/{status['fpga_version']:02x}"
        )
    if not status["fpga_status"] & DYNAMIC_DELAY_STATUS_ALIVE:
        raise RuntimeError(
            f"dynamic IODELAY FPGA is not alive: status=0x{status['fpga_status']:02x}"
        )
    if (status["fpga_status"] & DYNAMIC_DELAY_STATUS_HS_ACTIVE or
            status["fpga_term"] != DYNAMIC_DELAY_TERM_RELEASE_HELD):
        raise RuntimeError(
            "IODELAY access requires FPGA HS inactive and release-hold: "
            f"status=0x{status['fpga_status']:02x} "
            f"term=0x{status['fpga_term']:02x}"
        )


def decode_delay_control(value):
    return {
        "supported": bool(value & DYNAMIC_DELAY_CONTROL_SUPPORTED),
        "apply_allowed": bool(value & DYNAMIC_DELAY_CONTROL_APPLY_ALLOWED),
        "busy": bool(value & DYNAMIC_DELAY_CONTROL_BUSY),
        "apply_toggle": 1 if value & DYNAMIC_DELAY_CONTROL_APPLY_TOGGLE else 0,
        "ack_toggle": 1 if value & DYNAMIC_DELAY_CONTROL_ACK_TOGGLE else 0,
        "rejected": bool(value & DYNAMIC_DELAY_CONTROL_REJECTED),
        "flag0": 1 if value & DYNAMIC_DELAY_CONTROL_FLAG0 else 0,
        "flag1": 1 if value & DYNAMIC_DELAY_CONTROL_FLAG1 else 0,
        "control": value,
    }


def decode_phase_status(value):
    return {
        "applied_phase": value & DYNAMIC_DELAY_PHASE_APPLIED_MASK,
        "phase_write_allowed": bool(
            value & DYNAMIC_DELAY_PHASE_WRITE_ALLOWED
        ),
        "phase_ready": bool(value & DYNAMIC_DELAY_PHASE_READY),
        "phase_busy": bool(value & DYNAMIC_DELAY_PHASE_BUSY),
        "phase_calib_active": bool(
            value & DYNAMIC_DELAY_PHASE_CALIB_ACTIVE
        ),
        "phase_aligner_hold": bool(
            value & DYNAMIC_DELAY_PHASE_ALIGNER_HOLD
        ),
        "phase_supported": bool(value & DYNAMIC_DELAY_PHASE_SUPPORTED),
        "phase_status": value,
    }


def read_fpga_delay_status_configured(probe, dsi_status):
    fpga_id = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_ID)
    fpga_version = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_VERSION)
    if (fpga_id != DYNAMIC_DELAY_FPGA_ID or
            fpga_version not in DYNAMIC_DELAY_FPGA_VERSIONS):
        raise RuntimeError(
            "dynamic IODELAY identity changed during direct read: "
            f"{fpga_id:02x}/{fpga_version:02x}"
        )
    if fpga_version != dsi_status["fpga_version"]:
        raise RuntimeError(
            "dynamic IODELAY version changed between DSI status and direct "
            f"read: {dsi_status['fpga_version']:02x}/{fpga_version:02x}"
        )

    fpga_status = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_STATUS)
    term = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_TERM)
    control = decode_delay_control(
        probe.fpga_reg_read8(DYNAMIC_DELAY_REG_CONTROL)
    )
    result = {
        "dsi_status": dsi_status,
        "fpga_id": fpga_id,
        "fpga_version": fpga_version,
        "fpga_status": fpga_status,
        "term": term,
        "target0": probe.fpga_reg_read8(DYNAMIC_DELAY_REG_TARGET0) & 0x7F,
        "target1": probe.fpga_reg_read8(DYNAMIC_DELAY_REG_TARGET1) & 0x7F,
        "applied0": probe.fpga_reg_read8(DYNAMIC_DELAY_REG_APPLIED0) & 0x7F,
        "applied1": probe.fpga_reg_read8(DYNAMIC_DELAY_REG_APPLIED1) & 0x7F,
        "clock_supported": fpga_version in CLOCK_DELAY_FPGA_VERSIONS,
        "target_clock": None,
        "applied_clock": None,
        "clock_df": None,
        "rx_reset_hold": None,
        "phase_capable": fpga_version in PHASE_CALIB_FPGA_VERSIONS,
        "target_phase": None,
        "applied_phase": None,
        "phase_write_allowed": False,
        "phase_ready": False,
        "phase_busy": False,
        "phase_calib_active": False,
        "phase_aligner_hold": False,
        "phase_supported": False,
        "phase_status": None,
    }
    if result["clock_supported"]:
        clock_state = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_CLOCK_STATE)
        result.update({
            "target_clock": (
                probe.fpga_reg_read8(DYNAMIC_DELAY_REG_TARGET_CLOCK) & 0x7F
            ),
            "applied_clock": (
                probe.fpga_reg_read8(DYNAMIC_DELAY_REG_APPLIED_CLOCK) & 0x7F
            ),
            "clock_df": 1 if clock_state & DYNAMIC_DELAY_CLOCK_DF else 0,
            "rx_reset_hold": (
                1 if clock_state & DYNAMIC_DELAY_RX_RESET_HOLD else 0
            ),
        })
    if result["phase_capable"]:
        result["target_phase"] = (
            probe.fpga_reg_read8(DYNAMIC_DELAY_REG_PHASE_TARGET) &
            DYNAMIC_DELAY_PHASE_APPLIED_MASK
        )
        result.update(decode_phase_status(
            probe.fpga_reg_read8(DYNAMIC_DELAY_REG_PHASE_STATUS)
        ))
    result.update(control)
    result["safe"] = bool(
        fpga_status & DYNAMIC_DELAY_STATUS_ALIVE and
        not fpga_status & DYNAMIC_DELAY_STATUS_HS_ACTIVE and
        term == DYNAMIC_DELAY_TERM_RELEASE_HELD and
        result["supported"] and result["apply_allowed"] and
        not result["busy"]
    )
    return result


def read_fpga_delay_status(probe):
    dsi_status = probe.status()
    require_delay_dsi_release(dsi_status)
    with fpga_spi_session(probe):
        return read_fpga_delay_status_configured(probe, dsi_status)


def require_delay_apply_safe(status):
    if not status["supported"]:
        raise RuntimeError(
            "FPGA d5/24 through d5/28 image does not support dynamic IODELAY"
        )
    if not status["apply_allowed"]:
        raise RuntimeError(
            "FPGA rejected the safe IODELAY window: release-hold is not active"
        )
    if status["busy"]:
        raise RuntimeError("FPGA IODELAY controller is busy")
    if status["apply_toggle"] != status["ack_toggle"]:
        raise RuntimeError(
            "FPGA IODELAY request/ack toggles are not idle: "
            f"request={status['apply_toggle']} ack={status['ack_toggle']}"
        )
    if not status["safe"]:
        raise RuntimeError(
            "FPGA is not in the HS-inactive release-hold IODELAY apply state"
        )


def require_phase_write_safe(status):
    if not status.get("phase_capable"):
        raise RuntimeError(
            "RX phase control requires FPGA d5/28, got "
            f"d5/{status['fpga_version']:02x}"
        )
    if not status["phase_supported"]:
        raise RuntimeError("FPGA d5/28 does not advertise RX phase control")
    if not status["phase_write_allowed"]:
        raise RuntimeError(
            "FPGA rejected the safe RX phase window: release-hold is not active"
        )
    if status["phase_busy"] or status["phase_calib_active"]:
        raise RuntimeError("FPGA RX phase controller is busy")
    if (not status["fpga_status"] & DYNAMIC_DELAY_STATUS_ALIVE or
            status["fpga_status"] & DYNAMIC_DELAY_STATUS_HS_ACTIVE or
            status["term"] != DYNAMIC_DELAY_TERM_RELEASE_HELD):
        raise RuntimeError(
            "FPGA is not in the HS-inactive release-hold phase update state"
        )


def set_fpga_phase_target(probe, phase):
    if not 0 <= phase <= DYNAMIC_DELAY_MAX_PHASE:
        raise ValueError(
            f"RX phase must be 0..{DYNAMIC_DELAY_MAX_PHASE}"
        )

    dsi_status = probe.status()
    require_delay_dsi_release(dsi_status)
    with fpga_spi_session(probe):
        result = read_fpga_delay_status_configured(probe, dsi_status)
        require_phase_write_safe(result)

        probe.fpga_reg_write8(DYNAMIC_DELAY_REG_PHASE_TARGET, phase)
        target_phase = (
            probe.fpga_reg_read8(DYNAMIC_DELAY_REG_PHASE_TARGET) &
            DYNAMIC_DELAY_PHASE_APPLIED_MASK
        )
        if target_phase != phase:
            raise RuntimeError(
                f"RX phase target readback mismatch: {target_phase}, "
                f"expected {phase}"
            )

        # The target is replayed by the FPGA at each subsequent session start;
        # there is deliberately no phase commit register while DSI is stopped.
        result["target_phase"] = target_phase
        result.update(decode_phase_status(
            probe.fpga_reg_read8(DYNAMIC_DELAY_REG_PHASE_STATUS)
        ))
        require_delay_dsi_release(probe.status())
        return result


def apply_fpga_delay(probe, lane0, lane1,
                     timeout_s=DYNAMIC_DELAY_APPLY_TIMEOUT_S,
                     poll_interval_s=DYNAMIC_DELAY_POLL_INTERVAL_S,
                     clock=None):
    for lane, value in enumerate((lane0, lane1)):
        if not 0 <= value <= DYNAMIC_DELAY_MAX_TAP:
            raise ValueError(
                f"lane{lane} IODELAY tap must be 0..{DYNAMIC_DELAY_MAX_TAP}"
            )
    if clock is not None and not 0 <= clock <= DYNAMIC_DELAY_MAX_TAP:
        raise ValueError(
            f"clock IODELAY tap must be 0..{DYNAMIC_DELAY_MAX_TAP}"
        )
    if timeout_s <= 0:
        raise ValueError("IODELAY apply timeout must be greater than zero")
    if poll_interval_s < 0:
        raise ValueError("IODELAY poll interval must be nonnegative")

    dsi_status = probe.status()
    require_delay_dsi_release(dsi_status)
    with fpga_spi_session(probe):
        initial = read_fpga_delay_status_configured(probe, dsi_status)
        require_delay_apply_safe(initial)
        if clock is not None and not initial["clock_supported"]:
            raise RuntimeError(
                "clock IODELAY requires FPGA d5/26 through d5/28; "
                f"got d5/{initial['fpga_version']:02x}"
            )
        target_clock = (
            initial["applied_clock"] if initial["clock_supported"] and
            clock is None else clock
        )

        probe.fpga_reg_write8(DYNAMIC_DELAY_REG_TARGET0, lane0)
        probe.fpga_reg_write8(DYNAMIC_DELAY_REG_TARGET1, lane1)
        if initial["clock_supported"]:
            probe.fpga_reg_write8(
                DYNAMIC_DELAY_REG_TARGET_CLOCK, target_clock
            )
        target0 = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_TARGET0) & 0x7F
        target1 = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_TARGET1) & 0x7F
        target_readback = (target0, target1)
        target_expected = (lane0, lane1)
        if initial["clock_supported"]:
            target_clock_readback = (
                probe.fpga_reg_read8(DYNAMIC_DELAY_REG_TARGET_CLOCK) & 0x7F
            )
            target_readback += (target_clock_readback,)
            target_expected += (target_clock,)
        if target_readback != target_expected:
            raise RuntimeError(
                "IODELAY target readback mismatch: "
                f"{'/'.join(str(value) for value in target_readback)}, "
                f"expected {'/'.join(str(value) for value in target_expected)}"
            )

        probe.fpga_reg_write8(
            DYNAMIC_DELAY_REG_COMMAND, DYNAMIC_DELAY_COMMAND_CLEAR_REJECT
        )
        before = decode_delay_control(
            probe.fpga_reg_read8(DYNAMIC_DELAY_REG_CONTROL)
        )
        if before["rejected"]:
            raise RuntimeError("FPGA IODELAY reject flag did not clear")
        initial.update(before)
        initial["safe"] = bool(
            initial["fpga_status"] & DYNAMIC_DELAY_STATUS_ALIVE and
            not initial["fpga_status"] & DYNAMIC_DELAY_STATUS_HS_ACTIVE and
            initial["term"] == DYNAMIC_DELAY_TERM_RELEASE_HELD and
            before["supported"] and before["apply_allowed"] and
            not before["busy"]
        )
        require_delay_apply_safe(initial)

        # STATUS owns and closes a temporary SPI session, so reopen before APPLY.
        require_delay_dsi_release(probe.status())
        probe.fpga_spi_config()
        probe.fpga_reg_write8(
            DYNAMIC_DELAY_REG_COMMAND, DYNAMIC_DELAY_COMMAND_APPLY
        )

        deadline = time.monotonic() + timeout_s
        final_control = None
        while time.monotonic() < deadline:
            final_control = decode_delay_control(
                probe.fpga_reg_read8(DYNAMIC_DELAY_REG_CONTROL)
            )
            if final_control["rejected"]:
                raise RuntimeError(
                    "FPGA rejected IODELAY apply because the safe window closed"
                )
            request_changed = (
                final_control["apply_toggle"] != before["apply_toggle"]
            )
            acknowledged = (
                final_control["ack_toggle"] != before["ack_toggle"]
            )
            if request_changed and acknowledged and not final_control["busy"]:
                break
            if poll_interval_s:
                time.sleep(poll_interval_s)
        else:
            control_value = (
                0 if final_control is None else final_control["control"]
            )
            raise TimeoutError(
                f"FPGA IODELAY apply timed out, control=0x{control_value:02x}"
            )

        applied0 = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_APPLIED0) & 0x7F
        applied1 = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_APPLIED1) & 0x7F
        applied_readback = (applied0, applied1)
        applied_expected = (lane0, lane1)
        applied_clock = None
        clock_state = None
        if initial["clock_supported"]:
            applied_clock = (
                probe.fpga_reg_read8(DYNAMIC_DELAY_REG_APPLIED_CLOCK) & 0x7F
            )
            clock_state = probe.fpga_reg_read8(DYNAMIC_DELAY_REG_CLOCK_STATE)
            applied_readback += (applied_clock,)
            applied_expected += (target_clock,)
        if applied_readback != applied_expected:
            raise RuntimeError(
                "IODELAY applied readback mismatch: "
                f"{'/'.join(str(value) for value in applied_readback)}, "
                f"expected {'/'.join(str(value) for value in applied_expected)}"
            )
        require_delay_dsi_release(probe.status())

        result = dict(initial)
        result.update(final_control)
        result.update({
            "target0": target0,
            "target1": target1,
            "applied0": applied0,
            "applied1": applied1,
            "target_clock": target_clock,
            "applied_clock": applied_clock,
            "clock_df": (
                1 if clock_state is not None and
                clock_state & DYNAMIC_DELAY_CLOCK_DF else 0
            ) if initial["clock_supported"] else None,
            "rx_reset_hold": (
                1 if clock_state is not None and
                clock_state & DYNAMIC_DELAY_RX_RESET_HOLD else 0
            ) if initial["clock_supported"] else None,
            "safe": bool(
                final_control["supported"] and
                final_control["apply_allowed"] and
                not final_control["busy"]
            ),
        })
        return result


def print_delay_status(status):
    print(
        f"fpga={status['fpga_id']:02x}/{status['fpga_version']:02x} "
        f"status=0x{status['fpga_status']:02x} term=0x{status['term']:02x} "
        f"supported={int(status['supported'])} safe={int(status['safe'])} "
        f"busy={int(status['busy'])} rejected={int(status['rejected'])}"
    )
    target_clock = (
        str(status["target_clock"])
        if status.get("clock_supported") else "n/a"
    )
    applied_clock = (
        str(status["applied_clock"])
        if status.get("clock_supported") else "n/a"
    )
    print(
        f"delay target={status['target0']}/{status['target1']} "
        f"clock={target_clock} "
        f"applied={status['applied0']}/{status['applied1']} "
        f"clock={applied_clock} "
        f"request={status['apply_toggle']} ack={status['ack_toggle']} "
        f"flags={status['flag0']}/{status['flag1']}"
    )
    if status.get("clock_supported"):
        print(
            f"clock_df={status['clock_df']} "
            f"rx_reset_hold={status['rx_reset_hold']}"
        )
    if status.get("phase_capable"):
        print(
            f"phase target={status['target_phase']} "
            f"applied={status['applied_phase']} "
            f"write_allowed={int(status['phase_write_allowed'])} "
            f"ready={int(status['phase_ready'])} "
            f"busy={int(status['phase_busy'])} "
            f"calib={int(status['phase_calib_active'])} "
            f"aligner_hold={int(status['phase_aligner_hold'])} "
            f"supported={int(status['phase_supported'])}"
        )


def read_trace_words(probe):
    last_error = None
    for attempt in range(2):
        probe.fpga_reg_write8(0x20, 0)
        probe.fpga_reg_write8(0x21, 0)
        data = bytearray()
        try:
            while len(data) < TRACE_WORD_COUNT * 4:
                length = min(
                    TRACE_BURST_BYTES, TRACE_WORD_COUNT * 4 - len(data)
                )
                data.extend(probe.fpga_trace_burst_read(length))
        except RuntimeError as exc:
            last_error = exc
            if attempt == 0:
                print(f"warning: trace burst failed; restarting from word 0: {exc}")
                continue
            raise
        return list(struct.unpack("<" + "I" * TRACE_WORD_COUNT, data))
    raise last_error


def capture_trace_snapshot(probe):
    dsi_status = probe.status()
    if dsi_status["state"] != 0 or dsi_status["active"]:
        raise RuntimeError(
            "trace SPI read requires DSI state=off and active=0 after STOP"
        )

    with fpga_spi_session(probe):
        fpga_id = probe.fpga_reg_read8(0x00)
        fpga_version = probe.fpga_reg_read8(0x01)
        fpga_status = probe.fpga_reg_read8(0x03)
        capture_count = read_le_register(probe, 0x16, 2)
        frozen_hash = read_le_register(probe, 0x18, 4)
        frozen_last_word = read_le_register(probe, 0x1C, 4)
        trace_format = probe.fpga_reg_read8(0x22)
        term = probe.fpga_reg_read8(0x28)

        if fpga_id != TRACE_FPGA_ID or fpga_version != TRACE_FPGA_VERSION:
            raise RuntimeError(
                f"trace requires FPGA d5/22, got {fpga_id:02x}/{fpga_version:02x}"
            )
        if fpga_status & TRACE_READY_MASK != TRACE_READY_VALUE:
            raise RuntimeError(
                f"trace is not read-safe: status=0x{fpga_status:02x}, "
                f"expected (status & 0x{TRACE_READY_MASK:02x}) == "
                f"0x{TRACE_READY_VALUE:02x}"
            )
        if term != TRACE_TERM_RELEASE_HELD or fpga_status & 0x08:
            raise RuntimeError(
                f"unsafe stopped FPGA state: status=0x{fpga_status:02x} "
                f"term=0x{term:02x}, expected HS=0 term=04"
            )
        if capture_count != TRACE_WORD_COUNT:
            raise RuntimeError(
                f"trace capture count is {capture_count}, "
                f"expected {TRACE_WORD_COUNT}"
            )
        if trace_format != TRACE_FORMAT_VERSION:
            raise RuntimeError(
                f"trace format is {trace_format}, expected {TRACE_FORMAT_VERSION}"
            )

        words = read_trace_words(probe)
        report = analyze_trace(words, frozen_hash, frozen_last_word)
        report.update({
            "dsi_status": dsi_status,
            "fpga_id": fpga_id,
            "fpga_version": fpga_version,
            "fpga_status": fpga_status,
            "capture_count": capture_count,
            "trace_format": trace_format,
            "term": term,
        })
        return report


def check_text(value):
    return "PASS" if value else "FAIL"


def print_trace_report(report):
    print(
        f"trace FPGA={report['fpga_id']:02x}/{report['fpga_version']:02x} "
        f"status=0x{report['fpga_status']:02x} term=0x{report['term']:02x} "
        f"format={report['trace_format']} words={report['capture_count']}"
    )
    print(
        f"sample_tags={check_text(not report['tag_errors'])} "
        f"errors={len(report['tag_errors'])} "
        f"HS_copies={check_text(not report['hs_copy_errors'])} "
        f"HS_active={check_text(not report['hs_inactive'])}"
    )
    print(
        f"trace_hash={check_text(report['hash_match'])} "
        f"calculated=0x{report['calculated_hash']:08x} "
        f"frozen=0x{report['frozen_hash']:08x} "
        f"last_word={check_text(report['last_word_match'])}"
    )
    packet = report["packet"]
    if packet is None:
        print("first DT=0x0e WC=128 long packet: NOT FOUND")
        return
    print(
        f"first DT=0x0e long packet: offset={packet['offset']} "
        f"header={packet['header'].hex(' ')} "
        f"ECC={check_text(report['ecc_match'])}"
    )
    print("payload[0:64]:")
    first64 = packet["payload"][:64]
    for offset in range(0, len(first64), 16):
        print(f"  {offset:04x}: {first64[offset:offset + 16].hex(' ')}")
    increment = report["payload_increment"]
    if increment is None:
        phase = packet["payload"][0]
        print(
            f"payload_cyclic_increment=FAIL phase=0x{phase:02x} "
            "rotation=n/a"
        )
    else:
        print(
            "payload_cyclic_increment=PASS "
            f"phase=0x{increment['phase']:02x} "
            f"modulo={increment['modulus']} "
            f"rotation={increment['rotation_bytes']} bytes/"
            f"{increment['rotation_pixels']} pixels"
        )
    print(
        f"CRC16={check_text(report['crc_match'])} "
        f"wire=0x{packet['wire_crc']:04x} "
        f"calculated=0x{packet['calculated_crc']:04x}"
    )


def trace_report_passed(report):
    return (
        not report["tag_errors"] and
        not report["hs_copy_errors"] and
        not report["hs_inactive"] and
        report["hash_match"] and
        report["last_word_match"] and
        report["packet"] is not None and
        report["ecc_match"] and
        report["payload_match"] and
        report["crc_match"]
    )


def write_trace_outputs(report, words_out=None, wire_out=None):
    if words_out is not None:
        words_out.parent.mkdir(parents=True, exist_ok=True)
        words_out.write_bytes(struct.pack(
            "<" + "I" * len(report["words"]), *report["words"]
        ))
        print(f"wrote {words_out}")
    if wire_out is not None:
        wire_out.parent.mkdir(parents=True, exist_ok=True)
        wire_out.write_bytes(report["wire_bytes"])
        print(f"wrote {wire_out}")


def require_trace_profile_status(status, running):
    expected_state = 2 if running else 0
    expected_active = 1 if running else 0
    if status["state"] != expected_state or status["active"] != expected_active:
        raise RuntimeError(
            f"DSI trace state mismatch: state={status['state']} "
            f"active={status['active']}, expected {expected_state}/{expected_active}"
        )
    expected = {
        "mode": MODE_RAW_TRACE,
        "lane_mbps": TRACE_PROFILE_LANE_MBPS,
        "pclk_khz": TRACE_PROFILE_PCLK_KHZ,
        "actual_pclk_hz": TRACE_PROFILE_PCLK_KHZ * 1000,
        "h_active": TRACE_PROFILE_WIDTH,
        "v_active": TRACE_PROFILE_HEIGHT,
        "frame_bytes": TRACE_PROFILE_WIDTH * TRACE_PROFILE_HEIGHT * 2,
        "fpga_id": TRACE_FPGA_ID,
        "fpga_version": TRACE_FPGA_VERSION,
    }
    mismatches = [
        f"{key}={status[key]} expected={value}"
        for key, value in expected.items() if status[key] != value
    ]
    if mismatches:
        raise RuntimeError("trace profile/status mismatch: " + ", ".join(mismatches))
    if status["fpga_status"] & TRACE_READY_MASK != TRACE_READY_VALUE:
        raise RuntimeError(
            f"trace is not complete/read-safe: status=0x{status['fpga_status']:02x}"
        )
    expected_term = 0x03 if running else TRACE_TERM_RELEASE_HELD
    if status["fpga_term"] != expected_term:
        raise RuntimeError(
            f"FPGA termination is 0x{status['fpga_term']:02x}, "
            f"expected 0x{expected_term:02x}"
        )
    if not running and (status["ldo_acquired"] or status["fpga_status"] & 0x08):
        raise RuntimeError("STOP did not release LDO or clear FPGA HS-active")


def numbered_output_path(path, iteration, total):
    if path is None or total == 1:
        return path
    return path.with_name(f"{path.stem}_{iteration + 1:03d}{path.suffix}")


def run_trace_read(probe, args, iteration=0, total=1):
    report = capture_trace_snapshot(probe)
    print_trace_report(report)
    write_trace_outputs(
        report,
        numbered_output_path(args.words_out, iteration, total),
        numbered_output_path(args.wire_out, iteration, total),
    )
    return 0 if trace_report_passed(report) else 1


def run_trace_capture(probe, args, iteration=0, total=1):
    probe.configure(
        MODE_RAW_TRACE,
        TRACE_PROFILE_LANE_MBPS,
        TRACE_PROFILE_PCLK_KHZ,
        TRACE_PROFILE_WIDTH,
        TRACE_PROFILE_HEIGHT,
    )
    start_attempted = False
    primary_error = None
    running_status = None
    try:
        start_attempted = True
        probe.start()
        running_status = probe.status()
        require_trace_profile_status(running_status, running=True)
    except BaseException as exc:
        primary_error = exc
        failed_status = getattr(exc, "dsi_status", None)
        if failed_status is None:
            try:
                failed_status = probe.status()
            except Exception as status_exc:
                print(
                    f"START failed; pre-STOP STATUS unavailable: {status_exc}",
                    file=sys.stderr,
                )
        if failed_status is not None:
            print("START failed; STATUS sampled before STOP:", file=sys.stderr)
            print_status(failed_status, file=sys.stderr)

    stop_error = None
    if start_attempted:
        try:
            probe.stop()
        except Exception as exc:
            stop_error = exc
    if primary_error is not None:
        if stop_error is not None:
            raise RuntimeError(
                f"trace start/capture failed: {primary_error}; STOP failed: {stop_error}"
            ) from primary_error
        raise primary_error
    if stop_error is not None:
        raise stop_error

    print("running capture completed before guarded STOP:")
    print_status(running_status)
    stopped_status = probe.status()
    require_trace_profile_status(stopped_status, running=False)
    print("guarded STOP completed; reading retained FPGA trace")
    return run_trace_read(probe, args, iteration, total)


def run_trace_capture_loop(probe, args):
    if args.repeat <= 0:
        raise ValueError("--repeat must be greater than zero")
    if args.interval_ms < 0:
        raise ValueError("--interval-ms must be nonnegative")

    failures = 0
    attempted = 0
    started = time.perf_counter()
    for iteration in range(args.repeat):
        attempted = iteration + 1
        print(f"trace iteration {iteration + 1}/{args.repeat}")
        try:
            result = run_trace_capture(probe, args, iteration, args.repeat)
        except Exception as exc:
            failures += 1
            print(
                f"trace iteration {iteration + 1} ERROR: {exc}",
                file=sys.stderr,
            )
            if not args.keep_going:
                break
        else:
            if result != 0:
                failures += 1
                if not args.keep_going:
                    break
        if iteration + 1 < args.repeat and args.interval_ms:
            time.sleep(args.interval_ms / 1000.0)

    elapsed = time.perf_counter() - started
    print(
        f"trace loop: attempted={attempted}/{args.repeat} failures={failures} "
        f"interval_ms={args.interval_ms} elapsed={elapsed:.3f}s"
    )
    return 0 if failures == 0 else 1


def print_status(status, file=None):
    print(
        f"state={STATE_NAMES.get(status['state'], status['state'])} "
        f"enabled={status['enabled']} active={status['active']} "
        f"last_error={status['last_error']}",
        file=file,
    )
    print(
        f"mode={MODE_NAMES.get(status['mode'], status['mode'])} "
        f"lanes=2 lane_rate={status['lane_mbps']} Mbps "
        f"pclk_request={status['pclk_khz']} kHz "
        f"pclk_actual={status['actual_pclk_hz']} Hz",
        file=file,
    )
    print(
        f"geometry={status['h_active']}x{status['v_active']} "
        f"frame_bytes={status['frame_bytes']} starts={status['start_count']} "
        f"stops={status['stop_count']}",
        file=file,
    )
    print(
        f"ldo=channel{status['ldo_channel']} {status['ldo_voltage_mv']} mV "
        f"acquired={status['ldo_acquired']}",
        file=file,
    )
    print(
        f"fpga=id:0x{status['fpga_id']:02x} version:{status['fpga_version']} "
        f"status:0x{status['fpga_status']:02x} lp:0x{status['fpga_lp']:02x} "
        f"term:0x{status['fpga_term']:02x}",
        file=file,
    )
    print(
        f"dsi_host=0x{status['dsi_host_version']:08x} "
        f"int0=0x{status['dsi_host_int_st0']:08x} "
        f"int1=0x{status['dsi_host_int_st1']:08x} "
        f"bridge_raw=0x{status['dsi_bridge_int_raw']:08x} "
        f"bridge_st=0x{status['dsi_bridge_int_st']:08x}",
        file=file,
    )


def checker_profile_for_version(fpga_version):
    if fpga_version == RAW_FMAX_FPGA_VERSION:
        return "raw-fmax"
    if fpga_version in CRC16_ONLY_FPGA_VERSIONS:
        return "crc16-fmax"
    return "payload"


def checker_error_count(values):
    if values["checker_profile"] == "crc16-fmax":
        keys = ("crc16_fail", "protocol_errors")
    else:
        keys = (
            "crc16_fail", "crc32c_fail", "bit_errors", "seq_errors",
            "protocol_errors",
        )
    return sum(values[key] for key in keys)


def print_stats(stats):
    checker_profile = checker_profile_for_version(stats["fpga_version"])
    print(
        f"fpga_version=0x{stats['fpga_version']:02x} "
        f"checker={checker_profile} "
        f"fpga_status=0x{stats['fpga_status']:02x} error={stats['error']}"
    )
    for key in COUNTER_KEYS:
        print(f"{key:20s} {stats[key]}")
    if stats["sys50_cycles"]:
        seconds = stats["sys50_cycles"] / FPGA_COUNTER_HZ
        payload_mbps = stats["dsi_payload_bytes"] * 8 / seconds / 1_000_000
        good_mbps = stats["good_user_bytes"] * 8 / seconds / 1_000_000
        ber = None
        if checker_profile != "crc16-fmax" and stats["bits_checked"]:
            ber = stats["bit_errors"] / stats["bits_checked"]
        ber_text = f"{ber:.9e}" if ber is not None else "n/a"
        print(
            f"counter_time={seconds:.6f}s payload={payload_mbps:.3f} Mbps "
            f"good_user={good_mbps:.3f} Mbps BER={ber_text}"
        )
    if checker_profile == "raw-fmax":
        print("d5/24: crc32c_fail and seq_errors are not implemented (expected 0)")
    elif checker_profile == "crc16-fmax":
        print(
            "d5/25..d5/28: bits_checked is CRC16 coverage, not a bit-error "
            "denominator; BER is unavailable"
        )


def run_one_sweep(probe, mode, lane_mbps, pclk_khz, width, height, soak):
    result = {
        "mode": MODE_NAMES[mode],
        "fpga_version": 0,
        "checker_profile": "unknown",
        "lane_mbps": lane_mbps,
        "pclk_khz": pclk_khz,
        "actual_pclk_hz": actual_pclk_hz(pclk_khz),
        "width": width,
        "height": height,
        "soak_s": soak,
        "counter_s": 0.0,
        "packets": 0,
        "payload_bytes": 0,
        "good_user_bytes": 0,
        "payload_mbps": 0.0,
        "good_mbps": 0.0,
        "effective_mbps": 0.0,
        "lane_utilization_pct": 0.0,
        "crc16_fail": 0,
        "crc32c_fail": 0,
        "bit_errors": 0,
        "bits_checked": 0,
        "ber": None,
        "seq_errors": 0,
        "protocol_errors": 0,
        "result": "ERROR",
        "detail": "",
    }
    start_attempted = False
    try:
        probe.configure(mode, lane_mbps, pclk_khz, width, height)
        start_attempted = True
        probe.start()
        status = probe.status()
        result["actual_pclk_hz"] = status["actual_pclk_hz"]
        result["fpga_version"] = status["fpga_version"]
        result["checker_profile"] = checker_profile_for_version(
            status["fpga_version"]
        )
        if status["state"] != 2 or not status["active"]:
            raise RuntimeError(
                f"start returned state={status['state']} active={status['active']}"
            )
        probe.clear()
        baseline = probe.stats()
        host_start = time.perf_counter()
        time.sleep(soak)
        final = probe.stats()
        host_seconds = time.perf_counter() - host_start
        delta = counter_delta(baseline, final)
        counter_seconds = delta["sys50_cycles"] / FPGA_COUNTER_HZ
        seconds = counter_seconds if counter_seconds > 0.0 else host_seconds

        result.update({
            "counter_s": counter_seconds,
            "packets": delta["target_packets"],
            "payload_bytes": delta["dsi_payload_bytes"],
            "good_user_bytes": delta["good_user_bytes"],
            "crc16_fail": delta["crc16_fail"],
            "crc32c_fail": delta["crc32c_fail"],
            "bit_errors": delta["bit_errors"],
            "bits_checked": delta["bits_checked"],
            "seq_errors": delta["seq_errors"],
            "protocol_errors": delta["protocol_errors"],
        })
        if seconds > 0.0:
            result["payload_mbps"] = (
                delta["dsi_payload_bytes"] * 8 / seconds / 1_000_000
            )
            result["good_mbps"] = (
                delta["good_user_bytes"] * 8 / seconds / 1_000_000
            )
        result["effective_mbps"] = result["good_mbps"]
        if (result["checker_profile"] != "crc16-fmax" and
                result["bits_checked"]):
            result["ber"] = result["bit_errors"] / result["bits_checked"]
        result["lane_utilization_pct"] = (
            result["effective_mbps"] / (DSI_LANES * lane_mbps) * 100.0
        )
        errors = checker_error_count(result)
        has_data = result["packets"] > 0 and result["payload_bytes"] > 0
        has_integrity = result["bits_checked"] > 0
        result["result"] = (
            "PASS" if has_data and has_integrity and errors == 0 else "FAIL"
        )
        if not has_data:
            result["detail"] = "no matching payload packets"
        elif not has_integrity:
            result["detail"] = "no payload bits checked"
        elif errors:
            result["detail"] = f"integrity_error_count={errors}"
    except Exception as exc:
        result["detail"] = str(exc)
    finally:
        if start_attempted:
            try:
                probe.stop()
            except Exception as exc:
                result["result"] = "ERROR"
                suffix = f"stop failed: {exc}"
                result["detail"] = (
                    f"{result['detail']}; {suffix}" if result["detail"] else suffix
                )
    return result


def print_sweep_header():
    print(
        "rate  pclk_req pclk_actual fpga result payload_Mbps good_Mbps "
        "effective util% packets bits_checked BER errors"
    )


def print_sweep_result(result):
    error_count = checker_error_count(result)
    ber_text = f"{result['ber']:.3e}" if result["ber"] is not None else "n/a"
    fpga_text = (
        f"{result['fpga_version']:02x}" if result["fpga_version"] else "--"
    )
    print(
        f"{result['lane_mbps']:4d} {result['pclk_khz']:9d} "
        f"{result['actual_pclk_hz'] / 1_000_000:10.3f} "
        f"{fpga_text:>4s} {result['result']:6s} "
        f"{result['payload_mbps']:12.3f} "
        f"{result['good_mbps']:9.3f} {result['effective_mbps']:9.3f} "
        f"{result['lane_utilization_pct']:5.1f} "
        f"{result['packets']:7d} {result['bits_checked']:12d} "
        f"{ber_text:>9s} {error_count:6d}"
    )
    if result["detail"]:
        print(f"     {result['detail']}")


def validate_delay_train_args(args):
    if args.repeat <= 0:
        raise ValueError("--repeat must be greater than zero")
    if args.soak <= 0.0:
        raise ValueError("--soak must be greater than zero")
    if args.error_retries < 0:
        raise ValueError("--error-retries must be nonnegative")
    if args.verify_soak <= 0.0:
        raise ValueError("--verify-soak must be greater than zero")
    if args.verify_repeat <= 0:
        raise ValueError("--verify-repeat must be greater than zero")
    if not 0.0 < args.pclk_utilization <= 1.0:
        raise ValueError("--pclk-utilization must be greater than 0 and at most 1")
    if not 0 <= args.tap_min <= args.tap_max <= DYNAMIC_DELAY_MAX_TAP:
        raise ValueError(
            f"tap range must satisfy 0 <= min <= max <= "
            f"{DYNAMIC_DELAY_MAX_TAP}"
        )
    if args.coarse_step <= 0:
        raise ValueError("--coarse-step must be greater than zero")
    if args.fine_step <= 0:
        raise ValueError("--fine-step must be greater than zero")
    if args.fine_step > args.coarse_step:
        raise ValueError("--fine-step must not exceed --coarse-step")
    if not (0 <= args.clock_tap_min <= args.clock_tap_max <=
            DYNAMIC_DELAY_MAX_TAP):
        raise ValueError(
            f"clock tap range must satisfy 0 <= min <= max <= "
            f"{DYNAMIC_DELAY_MAX_TAP}"
        )
    if args.clock_coarse_step <= 0:
        raise ValueError("--clock-coarse-step must be greater than zero")
    if args.clock_fine_step <= 0:
        raise ValueError("--clock-fine-step must be greater than zero")
    if args.clock_fine_step > args.clock_coarse_step:
        raise ValueError(
            "--clock-fine-step must not exceed --clock-coarse-step"
        )

    mode = MODE_BY_NAME[args.mode]
    if str(args.pclk_khz).lower() == "auto":
        pclk_khz = auto_pclk_khz(
            mode,
            args.lane_mbps,
            args.width,
            args.height,
            args.pclk_utilization,
        )
    else:
        pclk_khz = parse_int(str(args.pclk_khz))
    reason = validate_config(
        mode, args.lane_mbps, pclk_khz, args.width, args.height
    )
    if reason is not None:
        raise ValueError(reason)
    return mode, pclk_khz


def summarize_delay_train_point(rows, required_measurements):
    usable = [row for row in rows if row["result"] != "ERROR"]
    valid = [
        row for row in usable
        if row["packets"] > 0 and row["bits_checked"] > 0
    ]
    errors = sum(checker_error_count(row) for row in valid)
    packets = sum(row["packets"] for row in valid)
    bits_checked = sum(row["bits_checked"] for row in valid)
    pass_count = sum(row["result"] == "PASS" for row in usable)
    error_rates = sorted(
        checker_error_count(row) / row["packets"] for row in valid
    )
    p90_index = max(0, (9 * len(error_rates) + 9) // 10 - 1)
    effective_rates = [row.get("effective_mbps", 0.0) for row in valid]
    return {
        "passed": (
            len(usable) == required_measurements and
            all(row["result"] == "PASS" for row in usable)
        ),
        "required_count": required_measurements,
        "attempt_count": len(rows),
        "error_start_count": len(rows) - len(usable),
        "usable_count": len(usable),
        "valid_count": len(valid),
        "pass_count": pass_count,
        "pass_ratio": pass_count / required_measurements,
        "errors": errors,
        "packets": packets,
        "bits_checked": bits_checked,
        "error_rate": errors / packets if packets else None,
        "error_rate_median": (
            statistics.median(error_rates) if error_rates else None
        ),
        "error_rate_p90": error_rates[p90_index] if error_rates else None,
        "error_rate_max": error_rates[-1] if error_rates else None,
        "effective_mbps_median": (
            statistics.median(effective_rates) if effective_rates else 0.0
        ),
    }


def annotate_measurement_summary(rows, summary, prefix):
    fields = {
        "attempt_count": summary["attempt_count"],
        "error_start_count": summary["error_start_count"],
        "usable_start_count": summary["usable_count"],
        "valid_start_count": summary["valid_count"],
        "pass_start_count": summary["pass_count"],
        "pass_ratio": summary["pass_ratio"],
        "errors_per_packet_pooled": summary["error_rate"],
        "errors_per_packet_median": summary["error_rate_median"],
        "errors_per_packet_p90": summary["error_rate_p90"],
        "errors_per_packet_max": summary["error_rate_max"],
        "effective_mbps_median": summary["effective_mbps_median"],
        "stable_pass": int(summary["passed"]),
    }
    for row in rows:
        row.update({f"{prefix}_{key}": value for key, value in fields.items()})


def format_error_rate(value):
    return "n/a" if value is None else f"{value:.6g}"


def best_effort_training_point(points, preferred_tap):
    if not points:
        raise ValueError("at least one training point is required")
    valid = [point for point in points if point["valid_count"] > 0]
    candidates = valid or points

    def score(point):
        p90 = point["error_rate_p90"]
        median = point["error_rate_median"]
        maximum = point["error_rate_max"]
        return (
            max(0, point["required_count"] - point["valid_count"]),
            float("inf") if p90 is None else p90,
            float("inf") if median is None else median,
            float("inf") if maximum is None else maximum,
            point["required_count"] - point["pass_count"],
            -point["packets"],
            -point["bits_checked"],
            point["errors"],
            abs(point["tap"] - preferred_tap),
            point["tap"],
        )

    return min(candidates, key=score)


def run_delay_train_point(probe, stage, point_index, lane0, lane1,
                          mode, lane_mbps, pclk_khz, width, height,
                          soak, repeat, error_retries, clock=None):
    apply_kwargs = {"clock": clock} if clock is not None else {}
    apply_fpga_delay(probe, lane0, lane1, **apply_kwargs)
    rows = []
    usable_count = 0
    error_count = 0
    attempt = 0
    while usable_count < repeat:
        attempt += 1
        result = run_one_sweep(
            probe, mode, lane_mbps, pclk_khz, width, height, soak
        )
        row = {
            "train_stage": stage,
            "train_point": point_index + 1,
            "train_attempt": attempt,
            "train_measurement": usable_count + 1,
            "train_selected": "",
            "delay_lane0": lane0,
            "delay_lane1": lane1,
            "delay_clock": clock,
        }
        row.update(result)
        rows.append(row)
        if result["result"] == "ERROR":
            error_count += 1
            if error_count > error_retries:
                break
        else:
            usable_count += 1

    summary = summarize_delay_train_point(rows, repeat)
    annotate_measurement_summary(rows, summary, "train_point")
    results = "/".join(row["result"] for row in rows)
    tap_text = f"{lane0:3d}/{lane1:3d}"
    if clock is not None:
        tap_text += f"/{clock:3d}"
    print(
        f"{stage:12s} taps={tap_text} "
        f"result={results} pass={summary['pass_count']}/{repeat} "
        f"errors/packet median="
        f"{format_error_rate(summary['error_rate_median'])} "
        f"p90={format_error_rate(summary['error_rate_p90'])}"
    )
    return rows, summary


def write_delay_train_csv(path, rows):
    if path is None or not rows:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    fieldnames = []
    for row in rows:
        for key in row:
            if key not in fieldnames:
                fieldnames.append(key)
    with path.open("w", newline="", encoding="utf-8") as output:
        writer = csv.DictWriter(output, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(rows)
    print(f"wrote {path}")


def print_pass_window(stage, window):
    print(
        f"{stage} PASS window={window['start_tap']}..{window['end_tap']} "
        f"samples={window['sample_count']} center={window['center_tap']}"
    )


def mark_delay_train_selection(rows, stage, lane0, lane1, selection,
                               clock=None):
    for row in rows:
        if (row["train_stage"] == stage and
                row["delay_lane0"] == lane0 and
                row["delay_lane1"] == lane1 and
                row.get("delay_clock") == clock):
            row["train_selected"] = selection


def run_delay_train(probe, args):
    mode, pclk_khz = validate_delay_train_args(args)
    coarse_taps = make_tap_values(
        args.tap_min, args.tap_max, args.coarse_step
    )
    clock_coarse_taps = make_tap_values(
        args.clock_tap_min, args.clock_tap_max, args.clock_coarse_step
    )
    initial = read_fpga_delay_status(probe)
    initial_pair = (initial["applied0"], initial["applied1"])
    clock_supported = initial.get("clock_supported", False)
    initial_clock = initial.get("applied_clock") if clock_supported else None
    rows = []

    def apply_values(lane0, lane1, clock):
        kwargs = {"clock": clock} if clock is not None else {}
        return apply_fpga_delay(probe, lane0, lane1, **kwargs)

    def scan(stage, pairs, preferred_tap):
        samples = []
        points = []
        for point_index, (selection_tap, lane0, lane1, clock) in enumerate(pairs):
            point_rows, summary = run_delay_train_point(
                probe,
                stage,
                point_index,
                lane0,
                lane1,
                mode,
                args.lane_mbps,
                pclk_khz,
                args.width,
                args.height,
                args.soak,
                args.repeat,
                args.error_retries,
                clock,
            )
            rows.extend(point_rows)
            summary.update({
                "tap": selection_tap,
                "lane0": lane0,
                "lane1": lane1,
                "clock": clock,
            })
            points.append(summary)
            samples.append((selection_tap, summary["passed"]))

        window = longest_pass_window(samples)
        if window is not None:
            selected_tap = window["center_tap"]
            selected = next(point for point in points
                            if point["tap"] == selected_tap)
            selection = "pass-center"
            print_pass_window(stage, window)
        else:
            selected = best_effort_training_point(points, preferred_tap)
            selected_tap = selected["tap"]
            sample_index = next(
                index for index, (tap, _passed) in enumerate(samples)
                if tap == selected_tap
            )
            window = {
                "start_tap": selected_tap,
                "end_tap": selected_tap,
                "center_tap": selected_tap,
                "sample_count": 0,
                "start_index": sample_index,
                "end_index": sample_index,
            }
            print(
                f"{stage} has no PASS window; best-effort tap={selected_tap} "
                "errors/packet "
                f"median={format_error_rate(selected['error_rate_median'])} "
                f"p90={format_error_rate(selected['error_rate_p90'])} "
                f"passes={selected['pass_count']}/"
                f"{selected['required_count']} packets={selected['packets']}"
            )
            selection = "best-effort"

        mark_delay_train_selection(
            rows, stage, selected["lane0"], selected["lane1"], selection,
            selected["clock"],
        )
        return window, selected

    initial_text = f"{initial_pair[0]}/{initial_pair[1]}"
    if clock_supported:
        initial_text += f"/{initial_clock}"
    print(
        f"training IODELAY taps at {args.lane_mbps} Mbps/lane, "
        f"pclk={pclk_khz} kHz, initial={initial_text}"
    )
    try:
        selected_clock = initial_clock
        if clock_supported:
            clock_coarse_window, _clock_coarse_point = scan(
                "clock-coarse",
                (
                    (tap, initial_pair[0], initial_pair[1], tap)
                    for tap in clock_coarse_taps
                ),
                initial_clock,
            )
            clock_fine_taps = refinement_taps(
                clock_coarse_taps,
                clock_coarse_window,
                args.clock_fine_step,
            )
            clock_coarse_center = clock_coarse_window["center_tap"]
            clock_fine_window, _clock_fine_point = scan(
                "clock-fine",
                (
                    (tap, initial_pair[0], initial_pair[1], tap)
                    for tap in clock_fine_taps
                ),
                clock_coarse_center,
            )
            selected_clock = clock_fine_window["center_tap"]
        else:
            print("clock training skipped: FPGA d5/24 or d5/25")

        coarse_window, _coarse_point = scan(
            "coarse",
            ((tap, tap, tap, selected_clock) for tap in coarse_taps),
            (initial_pair[0] + initial_pair[1]) / 2,
        )

        fine_taps = refinement_taps(
            coarse_taps, coarse_window, args.fine_step
        )
        coarse_center = coarse_window["center_tap"]
        lane0_window, _lane0_point = scan(
            "lane0",
            (
                (tap, tap, coarse_center, selected_clock)
                for tap in fine_taps
            ),
            coarse_center,
        )

        lane0_center = lane0_window["center_tap"]
        lane1_window, _lane1_point = scan(
            "lane1",
            (
                (tap, lane0_center, tap, selected_clock)
                for tap in fine_taps
            ),
            coarse_center,
        )

        recommended = (
            lane0_center, lane1_window["center_tap"], selected_clock
        )
        verify_rows, verify = run_delay_train_point(
            probe,
            "verify",
            0,
            recommended[0],
            recommended[1],
            mode,
            args.lane_mbps,
            pclk_khz,
            args.width,
            args.height,
            args.verify_soak,
            args.verify_repeat,
            args.error_retries,
            recommended[2],
        )
        rows.extend(verify_rows)
        mark_delay_train_selection(
            rows, "verify", recommended[0], recommended[1],
            "verified" if verify["passed"] else "rejected",
            recommended[2],
        )
        if not verify["passed"]:
            apply_values(initial_pair[0], initial_pair[1], initial_clock)
            clock_text = (
                f"/{recommended[2]}" if recommended[2] is not None else ""
            )
            initial_clock_text = (
                f"/{initial_clock}" if initial_clock is not None else ""
            )
            print(
                f"best-effort data taps="
                f"{recommended[0]}/{recommended[1]}{clock_text} "
                f"failed verification; restored initial="
                f"{initial_pair[0]}/{initial_pair[1]}{initial_clock_text}"
            )
            return 1

        final = read_fpga_delay_status(probe)
        final_values = (final["applied0"], final["applied1"])
        expected_values = recommended[:2]
        if clock_supported:
            final_values += (final.get("applied_clock"),)
            expected_values += (recommended[2],)
        if final_values != expected_values:
            raise RuntimeError(
                "verified IODELAY readback changed: "
                f"{'/'.join(str(value) for value in final_values)}, expected "
                f"{'/'.join(str(value) for value in expected_values)}"
            )
        clock_text = (
            f"/{recommended[2]}" if recommended[2] is not None else ""
        )
        print(
            f"recommended data taps="
            f"{recommended[0]}/{recommended[1]}{clock_text} "
            "(verified and applied)"
        )
        print_delay_status(final)
        return 0
    except BaseException as exc:
        try:
            apply_values(initial_pair[0], initial_pair[1], initial_clock)
        except BaseException as cleanup_error:
            annotate_cleanup_error(exc, cleanup_error, "initial IODELAY restore")
        raise
    finally:
        write_delay_train_csv(args.csv, rows)


def add_config_arguments(parser, sweep=False):
    parser.add_argument(
        "--mode",
        choices=("raw", "prbs31") if sweep else tuple(MODE_BY_NAME),
        default="raw",
        help="FPGA checker/trace mode (default: raw)",
    )
    if sweep:
        parser.add_argument(
            "--lane-mbps", default="80:1000:20",
            help="comma/range rate spec, inclusive (default: 80:1000:20)",
        )
        parser.add_argument(
            "--pclk-khz", default="auto",
            help="auto or comma/range pixel-clock spec (default: auto)",
        )
    else:
        parser.add_argument("--lane-mbps", type=parse_int, default=80)
        parser.add_argument("--pclk-khz", type=parse_int, default=6300)
    parser.add_argument("--width", type=parse_int, default=1024)
    parser.add_argument("--height", type=parse_int, default=64)


def add_trace_output_arguments(parser):
    parser.add_argument(
        "--words-out", type=Path,
        help="write all 512 little-endian 32-bit trace words",
    )
    parser.add_argument(
        "--wire-out", type=Path,
        help="write 1024 reconstructed DSI bytes (lane0, lane1 per word)",
    )


def build_parser():
    parser = argparse.ArgumentParser(
        description="HBProbe DSI TX to FPGA payload integrity/bandwidth control",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""examples:
  %(prog)s status
  %(prog)s config --mode raw --lane-mbps 1000 --pclk-khz 120000 --width 1920
  %(prog)s start
  %(prog)s stats
  %(prog)s stop
  %(prog)s trace-capture --words-out capture/dsi_trace.bin --wire-out capture/dsi_wire.bin
  %(prog)s trace-capture --repeat 30 --interval-ms 0 --keep-going
  %(prog)s trace-read
  %(prog)s delay-status
  %(prog)s delay-set --lane0 24 --lane1 28
  %(prog)s delay-set --lane0 24 --lane1 28 --clock 32 --phase 2
  %(prog)s phy-hsfreq 0x1b
  %(prog)s phy-hsfreq none
  %(prog)s phy-ldo 2600
  %(prog)s phy-ldo default
  %(prog)s delay-train --lane-mbps 720 --pclk-khz auto --csv dsi_taps.csv
  %(prog)s sweep --lane-mbps 80:1000:20 --pclk-khz auto --soak 5
  %(prog)s sweep --delay-lane0 24 --delay-lane1 28 --lane-mbps 680:760:20
  %(prog)s sweep --mode prbs31 --lane-mbps 800,900,1000 --pclk-khz 80000,120000 --csv dsi.csv
""",
    )
    parser.add_argument("--vid", type=parse_int, default=VID)
    parser.add_argument("--pid", type=parse_int, default=PID)
    parser.add_argument(
        "--timeout-ms", type=parse_int, default=5000,
        help="USB control-transfer timeout (default: 5000)",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    config = sub.add_parser("config", help="set the inactive DSI TX configuration")
    add_config_arguments(config)
    sub.add_parser("start", help="start DSI TX with the current configuration")
    sub.add_parser("stop", help="stop DSI TX and release the MIPI/LDO owner")
    sub.add_parser("status", help="read DSI TX, FPGA safety, and host status")
    sub.add_parser("clear", help="clear FPGA payload checker counters")
    sub.add_parser("stats", help="take an atomic FPGA counter snapshot")
    phy_hsfreq = sub.add_parser(
        "phy-hsfreq",
        help="set stopped TX PHY HSFREQRANGE override, or disable it",
    )
    phy_hsfreq.add_argument(
        "value",
        help="'none' to use the ESP-IDF table, or raw 0..0x3f",
    )
    phy_ldo = sub.add_parser(
        "phy-ldo",
        help="set stopped MIPI D-PHY LDO voltage, or restore 2500 mV",
    )
    phy_ldo.add_argument(
        "value",
        help="'default' for 2500 mV, or 2250..2750 mV",
    )

    sub.add_parser(
        "delay-status",
        help="read stopped/released d5/24..d5/28 RX timing state",
    )
    delay_set = sub.add_parser(
        "delay-set",
        help="safely apply stopped/released d5/24..d5/28 RX timing",
    )
    delay_set.add_argument("--lane0", type=parse_int, required=True)
    delay_set.add_argument("--lane1", type=parse_int, required=True)
    delay_set.add_argument(
        "--clock", type=parse_int,
        help="d5/26..d5/28 clock tap; omitted preserves its applied value",
    )
    delay_set.add_argument(
        "--phase", type=parse_phase,
        help="d5/28 RX gearbox phase 0..3; replayed at each next session",
    )

    delay_train = sub.add_parser(
        "delay-train",
        help="hierarchically train d5/26..d5/28 clock and data IODELAY taps",
    )
    delay_train.add_argument(
        "--mode", choices=("raw", "prbs31"), default="raw",
        help="FPGA checker mode (default: raw)",
    )
    delay_train.add_argument("--lane-mbps", type=parse_int, default=80)
    delay_train.add_argument(
        "--pclk-khz", default="auto",
        help="pixel clock in kHz, or auto (default: auto)",
    )
    delay_train.add_argument("--width", type=parse_int, default=1024)
    delay_train.add_argument("--height", type=parse_int, default=64)
    delay_train.add_argument(
        "--soak", type=positive_float, default=2.0,
        help="seconds measured for each tap attempt (default: 2.0)",
    )
    delay_train.add_argument(
        "--repeat", type=parse_int, default=3,
        help="independent starts required to PASS at each tap (default: 3)",
    )
    delay_train.add_argument(
        "--error-retries", type=parse_int, default=2,
        help="extra attempts after transient ERROR results (default: 2)",
    )
    delay_train.add_argument(
        "--verify-soak", type=positive_float, default=10.0,
        help="seconds for each final verification attempt (default: 10.0)",
    )
    delay_train.add_argument(
        "--verify-repeat", type=parse_int, default=3,
        help="independent PASS starts required at final taps (default: 3)",
    )
    delay_train.add_argument(
        "--pclk-utilization", type=float, default=1.0,
        help="line-budget fraction used by auto pclk (default: 1.0)",
    )
    delay_train.add_argument("--tap-min", type=parse_int, default=0)
    delay_train.add_argument(
        "--tap-max", type=parse_int, default=DYNAMIC_DELAY_MAX_TAP
    )
    delay_train.add_argument(
        "--coarse-step", type=parse_int, default=8,
        help="diagonal lane0=lane1 scan step (default: 8)",
    )
    delay_train.add_argument(
        "--fine-step", type=parse_int, default=1,
        help="independent lane refinement step (default: 1)",
    )
    delay_train.add_argument("--clock-tap-min", type=parse_int, default=0)
    delay_train.add_argument(
        "--clock-tap-max", type=parse_int, default=DYNAMIC_DELAY_MAX_TAP
    )
    delay_train.add_argument(
        "--clock-coarse-step", type=parse_int, default=8,
        help="d5/26..d5/28 clock coarse scan step (default: 8)",
    )
    delay_train.add_argument(
        "--clock-fine-step", type=parse_int, default=1,
        help="d5/26..d5/28 clock refinement step (default: 1)",
    )
    delay_train.add_argument(
        "--csv", type=Path,
        help="write every measured attempt and tap pair",
    )

    trace_capture = sub.add_parser(
        "trace-capture",
        help="run the fixed d5/22 raw framebuffer capture, stop, and read trace",
    )
    add_trace_output_arguments(trace_capture)
    trace_capture.add_argument(
        "--repeat", type=parse_int, default=1,
        help="number of complete start/stop/read iterations (default: 1)",
    )
    trace_capture.add_argument(
        "--interval-ms", type=parse_int, default=0,
        help="delay between iterations; 0 stresses immediate restart",
    )
    trace_capture.add_argument(
        "--keep-going", action="store_true",
        help="continue after a failed iteration and report the failure count",
    )
    trace_read = sub.add_parser(
        "trace-read", help="read and check an already stopped d5/22 trace"
    )
    add_trace_output_arguments(trace_read)

    sweep = sub.add_parser(
        "sweep", help="sweep DSI lane rate/pixel clock with integrity checking"
    )
    add_config_arguments(sweep, sweep=True)
    sweep.add_argument(
        "--soak", type=positive_float, default=2.0,
        help="seconds measured at each point (default: 2.0)",
    )
    sweep.add_argument(
        "--repeat", type=parse_int, default=3,
        help="independent starts per rate/clock point (default: 3)",
    )
    sweep.add_argument(
        "--pclk-utilization", type=float, default=1.0,
        help="line-budget fraction used by auto pclk (default: 1.0)",
    )
    sweep.add_argument(
        "--stop-on-fail", action="store_true",
        help="stop the sweep at the first FAIL or ERROR",
    )
    sweep.add_argument(
        "--csv", type=Path,
        help="write one result row per measured point",
    )
    sweep.add_argument(
        "--delay-lane0", type=parse_int,
        help="apply this d5/24..d5/28 lane0 IODELAY tap before the sweep",
    )
    sweep.add_argument(
        "--delay-lane1", type=parse_int,
        help="apply this d5/24..d5/28 lane1 IODELAY tap before the sweep",
    )
    sweep.add_argument(
        "--phase", type=parse_phase,
        help="set one d5/28 RX gearbox phase 0..3 for every sweep start",
    )
    return parser


def run_sweep(probe, args):
    if args.repeat <= 0:
        raise ValueError("--repeat must be greater than zero")
    if not 0.0 < args.pclk_utilization <= 1.0:
        raise ValueError("--pclk-utilization must be greater than 0 and at most 1")
    delay_lane0 = getattr(args, "delay_lane0", None)
    delay_lane1 = getattr(args, "delay_lane1", None)
    if (delay_lane0 is None) != (delay_lane1 is None):
        raise ValueError("--delay-lane0 and --delay-lane1 must be used together")
    rates = parse_number_spec(
        args.lane_mbps, 80, DSI_LANE_MBPS_MAX, "lane rate"
    )
    mode = MODE_BY_NAME[args.mode]
    fixed_pclks = None
    if args.pclk_khz.lower() != "auto":
        fixed_pclks = parse_number_spec(
            args.pclk_khz, 938, 240_000, "pixel clock"
        )
    phase = getattr(args, "phase", None)
    delay_status = None
    if phase is not None:
        delay_status = set_fpga_phase_target(probe, phase)
    if delay_lane0 is not None:
        delay_status = apply_fpga_delay(probe, delay_lane0, delay_lane1)
    if delay_status is not None:
        print_delay_status(delay_status)

    results = []
    stable_points = []
    print_sweep_header()
    stop_requested = False
    for rate in rates:
        pclks = fixed_pclks
        if pclks is None:
            pclks = [auto_pclk_khz(
                mode, rate, args.width, args.height, args.pclk_utilization
            )]
        for pclk in pclks:
            reason = validate_config(
                mode, rate, pclk, args.width, args.height
            )
            if reason is not None:
                print(f"{rate:4d} {pclk:9d} SKIP   {reason}")
                continue
            point_results = []
            for start_index in range(args.repeat):
                measured = run_one_sweep(
                    probe, mode, rate, pclk, args.width, args.height, args.soak
                )
                if delay_lane0 is not None:
                    measured["delay_lane0"] = delay_lane0
                    measured["delay_lane1"] = delay_lane1
                if phase is not None:
                    measured["phase"] = phase
                result = dict(measured)
                result["sweep_start"] = start_index + 1
                results.append(result)
                point_results.append(result)
                print_sweep_result(result)
            summary = summarize_delay_train_point(
                point_results, args.repeat
            )
            annotate_measurement_summary(
                point_results, summary, "sweep_group"
            )
            print(
                f"     starts PASS={summary['pass_count']}/{args.repeat} "
                f"stable={int(summary['passed'])} errors/packet "
                f"median={format_error_rate(summary['error_rate_median'])} "
                f"p90={format_error_rate(summary['error_rate_p90'])} "
                f"max={format_error_rate(summary['error_rate_max'])}"
            )
            if summary["passed"]:
                stable_points.append({
                    "lane_mbps": rate,
                    "pclk_khz": pclk,
                    "effective_mbps": summary["effective_mbps_median"],
                    "lane_utilization_pct": (
                        summary["effective_mbps_median"] /
                        (DSI_LANES * rate) * 100.0
                    ),
                })
            if args.stop_on_fail and not summary["passed"]:
                stop_requested = True
            if stop_requested:
                break
        if stop_requested:
            break

    if args.csv and results:
        args.csv.parent.mkdir(parents=True, exist_ok=True)
        with args.csv.open("w", newline="", encoding="utf-8") as output:
            writer = csv.DictWriter(output, fieldnames=results[0].keys())
            writer.writeheader()
            writer.writerows(results)
        print(f"wrote {args.csv}")

    passing = [item for item in results if item["result"] == "PASS"]
    if stable_points:
        best = max(stable_points, key=lambda item: item["effective_mbps"])
        print(
            f"best stable PASS: {best['effective_mbps']:.3f} Mbps effective at "
            f"{best['lane_mbps']} Mbps/lane, pclk={best['pclk_khz']} kHz "
            f"({best['lane_utilization_pct']:.1f}% of aggregate lane rate)"
        )
    else:
        print("no stable passing sweep point")
    return 0 if results and len(passing) == len(results) else 1


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.timeout_ms < 3000:
        parser.error("--timeout-ms must be at least 3000 for synchronous DSI control")

    try:
        with HBProbe(args.vid, args.pid, args.timeout_ms) as probe:
            if args.command == "config":
                mode = MODE_BY_NAME[args.mode]
                if mode == MODE_RAW_TRACE:
                    lane_mbps = TRACE_PROFILE_LANE_MBPS
                    pclk_khz = TRACE_PROFILE_PCLK_KHZ
                    width = TRACE_PROFILE_WIDTH
                    height = TRACE_PROFILE_HEIGHT
                else:
                    lane_mbps = args.lane_mbps
                    pclk_khz = args.pclk_khz
                    width = args.width
                    height = args.height
                reason = validate_config(
                    mode, lane_mbps, pclk_khz, width, height,
                )
                if reason is not None:
                    raise ValueError(reason)
                probe.configure(
                    mode, lane_mbps, pclk_khz, width, height,
                )
                print_status(probe.status())
                return 0
            if args.command == "start":
                probe.start()
                print_status(probe.status())
                return 0
            if args.command == "stop":
                probe.stop()
                print_status(probe.status())
                return 0
            if args.command == "status":
                print_status(probe.status())
                return 0
            if args.command == "clear":
                probe.clear()
                print("DSI FPGA counters cleared")
                return 0
            if args.command == "stats":
                print_stats(probe.stats())
                return 0
            if args.command == "phy-hsfreq":
                if args.value.lower() in ("none", "off", "auto"):
                    hsfreq = None
                else:
                    hsfreq = parse_int(args.value)
                probe.set_phy_hsfreq(hsfreq)
                if hsfreq is None:
                    print("TX PHY HSFREQRANGE override disabled")
                else:
                    print(
                        f"TX PHY HSFREQRANGE override set to 0x{hsfreq:02x}"
                    )
                return 0
            if args.command == "phy-ldo":
                if args.value.lower() in ("default", "none", "auto"):
                    voltage_mv = None
                else:
                    voltage_mv = parse_int(args.value)
                probe.set_phy_ldo_voltage(voltage_mv)
                if voltage_mv is None:
                    print("TX MIPI D-PHY LDO restored to 2500 mV")
                else:
                    print(
                        f"TX MIPI D-PHY LDO set to {voltage_mv} mV"
                    )
                return 0
            if args.command == "delay-status":
                print_delay_status(read_fpga_delay_status(probe))
                return 0
            if args.command == "delay-set":
                if args.phase is not None:
                    set_fpga_phase_target(probe, args.phase)
                print_delay_status(
                    apply_fpga_delay(
                        probe, args.lane0, args.lane1, clock=args.clock
                    )
                )
                return 0
            if args.command == "delay-train":
                return run_delay_train(probe, args)
            if args.command == "trace-capture":
                return run_trace_capture_loop(probe, args)
            if args.command == "trace-read":
                return run_trace_read(probe, args)
            if args.command == "sweep":
                return run_sweep(probe, args)
    except (OSError, RuntimeError, ValueError, struct.error) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
