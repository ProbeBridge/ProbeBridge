#!/usr/bin/env python3
import argparse
import struct
import sys
import time

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None

VID = 0x0D28
PID = 0x0205
INTERFACE_DAP = 2

CTRL_OUT = 0x40
CTRL_IN = 0xC0

REQ_CSI_RX_SMOKE_CONFIG = 0xA0
REQ_CSI_RX_SMOKE_START = 0xA1
REQ_CSI_RX_SMOKE_STOP = 0xA2
REQ_CSI_RX_SMOKE_STATUS = 0xA3
REQ_CSI_RX_SMOKE_PHY_DEBUG = 0xA4
REQ_CSI_RX_EXT_CONFIG = 0xA5
REQ_CSI_RX_STRESS_START = 0xA6
REQ_CSI_RX_STRESS_STATUS = 0xA7
REQ_CSI_RX_STRESS_DISCARD_CLEAR = 0xAE

STATUS_BASE_FMT = "<IHHIIi" + ("I" * 27)
STATUS_BASE_KEYS = (
    "magic",
    "version",
    "state",
    "enabled",
    "active",
    "last_error",
    "ctlr_id",
    "lane_bit_rate_mbps",
    "data_lane_num",
    "h_res",
    "v_res",
    "frame_bytes",
    "timeout_ms",
    "queue_items",
    "start_count",
    "stop_count",
    "completed_count",
    "timeout_count",
    "error_count",
    "new_trans_count",
    "trans_done_count",
    "last_received_size",
    "checksum",
    "first_word",
    "elapsed_us",
    "ldo_acquired",
    "ldo_channel",
    "ldo_voltage_mv",
    "alloc_bytes",
    "psram_free_bytes",
    "psram_largest_free_block",
    "internal_free_bytes",
    "internal_largest_free_block",
)
STATUS_DIAG_FMT = "I" * 35
STATUS_DIAG_KEYS = (
    "csi_host_version",
    "csi_host_n_lanes",
    "csi_host_phy_rx",
    "csi_host_phy_stopstate",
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
    "csi_brg_csi_en",
    "csi_brg_frame_cfg",
    "csi_brg_int_raw",
    "csi_brg_int_st",
    "csi_brg_buf_flow_ctl",
    "csi_brg_dma_req_cfg",
    "csi_brg_dmablk_size",
    "csi_host_csi2_resetn",
    "csi_host_phy_shutdownz",
    "csi_host_dphy_rstz",
    "csi_host_phy_test_ctrl0",
    "csi_host_phy_test_ctrl1",
    "csi_host_phy_test44_dout",
    "csi_host_phy_test44_hsfreq",
    "csi_phy_hsfreq_trm",
    "csi_phy_hsfreq_override_valid",
    "csi_phy_hsfreq_override",
    "csi_phy_hsfreq_applied",
    "csi_brg_host_ctrl",
    "csi_brg_data_type_cfg",
    "csi_brg_endian_mode",
)
STATUS_FMT = STATUS_BASE_FMT + STATUS_DIAG_FMT
STATUS_KEYS = STATUS_BASE_KEYS + STATUS_DIAG_KEYS
STATUS_MAGIC = 0x43534952
EXT_CONFIG_MAGIC = 0x43534958
EXT_CONFIG_VERSION = 1
EXT_CONFIG_FMT = "<IHHIIIII"
STRESS_STATUS_MAGIC = 0x43534953
STRESS_STATUS_FMT = "<IHHIi" + ("I" * 6) + ("Q" * 7)
STRESS_STATUS_KEYS = (
    "magic",
    "version",
    "state",
    "active",
    "last_error",
    "ring_buffer_count",
    "ring_buffers_in_use",
    "ring_high_watermark",
    "last_received_size",
    "stop_requested",
    "startup_discard_clear_count",
    "completed_frames",
    "completed_bytes",
    "buffer_starvation_count",
    "dropped_frame_count",
    "elapsed_us",
    "throughput_bytes_per_sec",
    "alloc_bytes",
)
STATE_NAMES = {
    0: "idle",
    1: "running",
    2: "done",
    3: "error",
}

TRM_HSFREQ_RANGES = (
    (80, 89, 0x00), (90, 99, 0x10), (100, 109, 0x20),
    (110, 129, 0x01), (130, 139, 0x11), (140, 149, 0x21),
    (150, 169, 0x02), (170, 179, 0x12), (180, 199, 0x22),
    (200, 219, 0x03), (220, 239, 0x13), (240, 249, 0x23),
    (250, 269, 0x04), (270, 299, 0x14), (300, 329, 0x05),
    (330, 359, 0x15), (360, 399, 0x25), (400, 449, 0x06),
    (450, 499, 0x16), (500, 549, 0x07), (550, 599, 0x17),
    (600, 649, 0x08), (650, 699, 0x18), (700, 749, 0x09),
    (750, 799, 0x19), (800, 849, 0x29), (850, 899, 0x39),
    (900, 949, 0x0A), (950, 999, 0x1A), (1000, 1049, 0x2A),
    (1050, 1099, 0x3A), (1100, 1149, 0x0B), (1150, 1199, 0x1B),
    (1200, 1249, 0x2B), (1250, 1299, 0x3B), (1300, 1349, 0x0C),
    (1350, 1399, 0x1C), (1400, 1449, 0x2C), (1450, 1500, 0x3C),
)


def parse_int(value):
    return int(value, 0)


def trm_hsfreq_for_rate(rate_mbps):
    for start, end, hsfreq in TRM_HSFREQ_RANGES:
        if start <= rate_mbps <= end:
            return hsfreq
    raise ValueError(f"rate {rate_mbps} Mbps is outside TRM hsfreq table")


def parse_hsfreq(value, rate_mbps):
    if value is None or value == "none":
        return False, 0
    if value == "trm":
        return True, trm_hsfreq_for_rate(rate_mbps)
    return True, parse_int(value) & 0x3F


def usb_backend():
    if libusb_package is None:
        return None
    return libusb_package.get_libusb1_backend()


def find_device():
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=usb_backend())
    if dev is None:
        raise RuntimeError(f"HBProbe {VID:04x}:{PID:04x} not found")
    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass
    try:
        if dev.is_kernel_driver_active(INTERFACE_DAP):
            dev.detach_kernel_driver(INTERFACE_DAP)
    except (NotImplementedError, usb.core.USBError):
        pass
    try:
        usb.util.claim_interface(dev, INTERFACE_DAP)
    except usb.core.USBError:
        pass
    return dev


def unpack_status(raw):
    raw = bytes(raw)
    base_size = struct.calcsize(STATUS_BASE_FMT)
    full_size = struct.calcsize(STATUS_FMT)
    if len(raw) >= full_size:
        values = struct.unpack(STATUS_FMT, raw[:full_size])
        status = dict(zip(STATUS_KEYS, values))
    else:
        values = struct.unpack(STATUS_BASE_FMT, raw[:base_size])
        status = dict(zip(STATUS_BASE_KEYS, values))
    if status["magic"] != STATUS_MAGIC:
        raise RuntimeError(f"bad status magic 0x{status['magic']:08x}")
    return status


def get_status(dev):
    raw = dev.ctrl_transfer(CTRL_IN, REQ_CSI_RX_SMOKE_STATUS, 0, 0, struct.calcsize(STATUS_FMT))
    return unpack_status(raw)


def get_stress_status(dev):
    size = struct.calcsize(STRESS_STATUS_FMT)
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_CSI_RX_STRESS_STATUS, 0, 0, size))
    if len(raw) < size:
        raise RuntimeError(f"short stress status: got {len(raw)}, expected {size}")
    status = dict(zip(STRESS_STATUS_KEYS, struct.unpack(STRESS_STATUS_FMT, raw[:size])))
    if status["magic"] != STRESS_STATUS_MAGIC:
        raise RuntimeError(f"bad stress status magic 0x{status['magic']:08x}")
    return status


def bit(value, index):
    return (value >> index) & 1


def describe_phy_fatal(value):
    names = []
    if bit(value, 0):
        names.append("lane0_ERRSOTSYNCHS")
    if bit(value, 1):
        names.append("lane1_ERRSOTSYNCHS")
    return ",".join(names) if names else "none"


def describe_phy_status(value):
    names = []
    if bit(value, 0):
        names.append("lane0_ERRSOTHS")
    if bit(value, 1):
        names.append("lane1_ERRSOTHS")
    if bit(value, 16):
        names.append("lane0_ERRESC")
    if bit(value, 17):
        names.append("lane1_ERRESC")
    return ",".join(names) if names else "none"


def decode_frame_cfg(value):
    return {
        "vadr": value & 0x0FFF,
        "hadr": (value >> 12) & 0x0FFF,
        "has_hsync": bit(value, 24),
        "vadr_check": bit(value, 25),
    }


def print_status(status):
    state = STATE_NAMES.get(status["state"], f"unknown-{status['state']}")
    print(
        f"csi_rx: state={state} active={status['active']} enabled={status['enabled']} "
        f"last_error={status['last_error']} starts={status['start_count']} "
        f"done={status['completed_count']} timeouts={status['timeout_count']} "
        f"errors={status['error_count']}"
    )
    print(
        f"config: ctlr={status['ctlr_id']} lanes={status['data_lane_num']} "
        f"rate={status['lane_bit_rate_mbps']}Mbps res={status['h_res']}x{status['v_res']} "
        f"frame_bytes={status['frame_bytes']} timeout_ms={status['timeout_ms']}"
    )
    print(
        f"rx: new_trans={status['new_trans_count']} trans_done={status['trans_done_count']} "
        f"received={status['last_received_size']} checksum=0x{status['checksum']:08x} "
        f"first_word=0x{status['first_word']:08x} elapsed_us={status['elapsed_us']}"
    )
    print(
        f"ldo: acquired={status['ldo_acquired']} ch={status['ldo_channel']} "
        f"mv={status['ldo_voltage_mv']} alloc={status['alloc_bytes']}"
    )
    print(
        f"heap: internal_free={status['internal_free_bytes']} "
        f"internal_largest={status['internal_largest_free_block']} "
        f"psram_free={status['psram_free_bytes']} psram_largest={status['psram_largest_free_block']}"
    )
    if "csi_host_phy_stopstate" in status:
        stop = status["csi_host_phy_stopstate"]
        frame_cfg = decode_frame_cfg(status["csi_brg_frame_cfg"])
        print(
            f"phy: version=0x{status['csi_host_version']:08x} "
            f"n_lanes_reg=0x{status['csi_host_n_lanes']:08x} "
            f"rx=0x{status['csi_host_phy_rx']:08x} stop=0x{stop:08x} "
            f"stop_clk={bit(stop, 16)} stop_d1={bit(stop, 1)} stop_d0={bit(stop, 0)}"
        )
        if "csi_host_phy_test44_hsfreq" in status:
            applied = status["csi_phy_hsfreq_applied"]
            applied_s = "none" if applied == 0xFFFFFFFF else f"0x{applied:02x}"
            trm = status["csi_phy_hsfreq_trm"]
            trm_s = "n/a" if trm == 0xFFFFFFFF else f"0x{trm:02x}"
            print(
                f"phy_dbg: csi2_resetn=0x{status['csi_host_csi2_resetn']:08x} "
                f"shutdownz=0x{status['csi_host_phy_shutdownz']:08x} "
                f"dphy_rstz=0x{status['csi_host_dphy_rstz']:08x} "
                f"test44_dout=0x{status['csi_host_phy_test44_dout']:02x} "
                f"test44_hsfreq=0x{status['csi_host_phy_test44_hsfreq']:02x} "
                f"trm_hsfreq={trm_s} override={status['csi_phy_hsfreq_override_valid']} "
                f"override_value=0x{status['csi_phy_hsfreq_override']:02x} applied={applied_s} "
                f"test_ctrl0=0x{status['csi_host_phy_test_ctrl0']:08x} "
                f"test_ctrl1=0x{status['csi_host_phy_test_ctrl1']:08x}"
            )
        print(
            f"host_int: main=0x{status['csi_host_int_st_main']:08x} "
            f"phy_fatal=0x{status['csi_host_int_st_phy_fatal']:08x} "
            f"pkt_fatal=0x{status['csi_host_int_st_pkt_fatal']:08x} "
            f"phy=0x{status['csi_host_int_st_phy']:08x} "
            f"bndry=0x{status['csi_host_int_st_bndry_frame_fatal']:08x} "
            f"seq=0x{status['csi_host_int_st_seq_frame_fatal']:08x} "
            f"phy_fatal_dec={describe_phy_fatal(status['csi_host_int_st_phy_fatal'])} "
            f"phy_dec={describe_phy_status(status['csi_host_int_st_phy'])}"
        )
        print(
            f"host_crc: frame=0x{status['csi_host_int_st_crc_frame_fatal']:08x} "
            f"payload=0x{status['csi_host_int_st_pld_crc_fatal']:08x} "
            f"data_id=0x{status['csi_host_int_st_data_id']:08x} "
            f"ecc_corrected=0x{status['csi_host_int_st_ecc_corrected']:08x}"
        )
        print(
            f"bridge: csi_en=0x{status['csi_brg_csi_en']:08x} "
            f"frame_cfg=0x{status['csi_brg_frame_cfg']:08x} "
            f"(hadr={frame_cfg['hadr']} vadr={frame_cfg['vadr']} "
            f"has_hsync={frame_cfg['has_hsync']} vadr_check={frame_cfg['vadr_check']}) "
            f"int_raw=0x{status['csi_brg_int_raw']:08x} "
            f"int_st=0x{status['csi_brg_int_st']:08x} "
            f"flow=0x{status['csi_brg_buf_flow_ctl']:08x} "
            f"dma_req=0x{status['csi_brg_dma_req_cfg']:08x} "
            f"dmablk=0x{status['csi_brg_dmablk_size']:08x}"
            + (
                f" host_ctrl=0x{status['csi_brg_host_ctrl']:08x}"
                if "csi_brg_host_ctrl" in status else ""
            )
            + (
                f" data_type_cfg=0x{status['csi_brg_data_type_cfg']:08x}"
                f" endian_mode=0x{status['csi_brg_endian_mode']:08x}"
                if "csi_brg_data_type_cfg" in status else ""
            )
        )


def print_stress_status(status):
    state = STATE_NAMES.get(status["state"], f"unknown-{status['state']}")
    starvation = status["buffer_starvation_count"]
    dropped = status["dropped_frame_count"]
    health = "ok" if starvation == 0 and dropped == 0 else "drop"
    elapsed_s = status["elapsed_us"] / 1_000_000.0
    bytes_per_sec = status["throughput_bytes_per_sec"]
    print(
        f"stress: state={state} active={status['active']} last_error={status['last_error']} "
        f"stop_requested={status['stop_requested']} health={health}"
    )
    print(
        f"stress_ring: buffers={status['ring_buffer_count']} "
        f"in_use={status['ring_buffers_in_use']} high_watermark={status['ring_high_watermark']} "
        f"starvation={starvation} drops={dropped} alloc={status['alloc_bytes']}"
    )
    print(
        f"stress_rx: frames={status['completed_frames']} bytes={status['completed_bytes']} "
        f"last_received={status['last_received_size']} elapsed_s={elapsed_s:.6f} "
        f"MiB_s={bytes_per_sec / (1024 * 1024):.3f} "
        f"Mbps={bytes_per_sec * 8 / 1_000_000:.3f}"
    )


def pack_config_value(rate_mbps, lanes):
    if rate_mbps < 0 or rate_mbps > 0x0FFF:
        raise ValueError("rate must fit in 0..4095 Mbps")
    if lanes < 0 or lanes > 2:
        raise ValueError("lanes must be 0, 1, or 2")
    return (rate_mbps & 0x0FFF) | ((lanes & 0x3) << 12)


def require_cache_aligned_frame(h_res, v_res):
    if h_res > 0 and v_res > 0 and (h_res * v_res) % 64 != 0:
        raise ValueError("h-res * v-res must be a multiple of the 64-byte P4 cache line")


def pack_config_index(h_res, v_res):
    if h_res % 8 != 0:
        raise ValueError("h-res must be a multiple of 8")
    require_cache_aligned_frame(h_res, v_res)
    h_units = h_res // 8
    if h_units < 0 or h_units > 0xFF or v_res < 0 or v_res > 0xFF:
        raise ValueError("encoded h-res/8 and v-res must fit in one byte each")
    return (h_units & 0xFF) | ((v_res & 0xFF) << 8)


def pack_extended_config(rate_mbps, lanes, h_res, v_res, stress_buffers):
    if rate_mbps < 80 or rate_mbps > 1500:
        raise ValueError("rate must be in 80..1500 Mbps")
    if lanes not in (1, 2):
        raise ValueError("lanes must be 1 or 2")
    if h_res < 8 or h_res > 32760 or h_res % 8 != 0:
        raise ValueError("h-res must be an 8-byte multiple in 8..32760")
    if v_res < 1 or v_res > 4095:
        raise ValueError("v-res must be in 1..4095")
    require_cache_aligned_frame(h_res, v_res)
    if stress_buffers < 2 or stress_buffers > 8:
        raise ValueError("stress-buffers must be in 2..8")
    size = struct.calcsize(EXT_CONFIG_FMT)
    return struct.pack(
        EXT_CONFIG_FMT,
        EXT_CONFIG_MAGIC,
        EXT_CONFIG_VERSION,
        size,
        rate_mbps,
        lanes,
        h_res,
        v_res,
        stress_buffers,
    )


def configure_device(dev, rate_mbps, lanes, h_res, v_res, hsfreq, phy_clock_mhz,
                     stress_buffers=None, force_extended=False):
    use_extended = force_extended or stress_buffers is not None or h_res > 2040 or v_res > 255
    if use_extended:
        payload = pack_extended_config(
            rate_mbps,
            lanes,
            h_res,
            v_res,
            4 if stress_buffers is None else stress_buffers,
        )
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_EXT_CONFIG, 0, 0, payload)
    else:
        dev.ctrl_transfer(
            CTRL_OUT,
            REQ_CSI_RX_SMOKE_CONFIG,
            pack_config_value(rate_mbps, lanes),
            pack_config_index(h_res, v_res),
            None,
        )
    set_phy_debug(dev, hsfreq, rate_mbps, phy_clock_mhz)


def set_phy_debug(dev, hsfreq_arg, rate_mbps, phy_clock_mhz):
    valid, hsfreq = parse_hsfreq(hsfreq_arg, rate_mbps)
    value = ((1 if valid else 0) << 15) | (hsfreq & 0x3F)
    index = 1 if phy_clock_mhz == 25 else 0
    dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_SMOKE_PHY_DEBUG, value, index, None)


def add_stress_config_args(parser):
    parser.add_argument("--rate", type=parse_int, default=200, help="lane bit rate Mbps")
    parser.add_argument("--lanes", type=parse_int, default=2)
    parser.add_argument("--h-res", type=parse_int, default=64)
    parser.add_argument("--v-res", type=parse_int, default=16)
    parser.add_argument("--stress-buffers", type=parse_int, default=4)
    parser.add_argument("--hsfreq", default="none", help="'none', 'trm', or raw 0..0x3f override")
    parser.add_argument("--phy-clock", type=int, choices=(20, 25), default=20)


def stop_stress_and_wait(dev, poll_ms, timeout_s=3.0):
    stress = get_stress_status(dev)
    if stress["active"]:
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_SMOKE_STOP, 0, 0, None)
    deadline = time.monotonic() + timeout_s
    while stress["active"] and time.monotonic() < deadline:
        time.sleep(poll_ms / 1000.0)
        stress = get_stress_status(dev)
    return stress


def main():
    parser = argparse.ArgumentParser(description="HBProbe ESP32-P4 CSI RX smoke control")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_config = sub.add_parser("config")
    p_config.add_argument("--rate", type=parse_int, default=200, help="lane bit rate Mbps")
    p_config.add_argument("--lanes", type=parse_int, default=2)
    p_config.add_argument("--h-res", type=parse_int, default=64)
    p_config.add_argument("--v-res", type=parse_int, default=16)
    p_config.add_argument("--hsfreq", default="none", help="'none', 'trm', or raw 0..0x3f override")
    p_config.add_argument("--phy-clock", type=int, choices=(20, 25), default=20)

    p_start = sub.add_parser("start")
    p_start.add_argument("--timeout-ms", type=parse_int, default=1000)

    sub.add_parser("stop")
    sub.add_parser("status")

    p_phy = sub.add_parser("phy-debug")
    p_phy.add_argument("--rate", type=parse_int, default=200)
    p_phy.add_argument("--hsfreq", default="none", help="'none', 'trm', or raw 0..0x3f override")
    p_phy.add_argument("--phy-clock", type=int, choices=(20, 25), default=20)

    p_smoke = sub.add_parser("smoke")
    p_smoke.add_argument("--rate", type=parse_int, default=200)
    p_smoke.add_argument("--lanes", type=parse_int, default=2)
    p_smoke.add_argument("--h-res", type=parse_int, default=64)
    p_smoke.add_argument("--v-res", type=parse_int, default=16)
    p_smoke.add_argument("--timeout-ms", type=parse_int, default=1000)
    p_smoke.add_argument("--poll-ms", type=parse_int, default=100)
    p_smoke.add_argument("--hsfreq", default="none", help="'none', 'trm', or raw 0..0x3f override")
    p_smoke.add_argument("--phy-clock", type=int, choices=(20, 25), default=20)

    stress_scope = (
        "Buffers are recycled immediately; results measure CSI-to-PSRAM DMA capture, "
        "not downstream consumer backlog."
    )
    p_stress_start = sub.add_parser("stress-start", description=stress_scope)
    add_stress_config_args(p_stress_start)

    sub.add_parser("stress-status")

    p_stress = sub.add_parser("stress", description=stress_scope)
    add_stress_config_args(p_stress)
    p_stress.add_argument("--duration-s", type=float, default=10.0)
    p_stress.add_argument("--poll-ms", type=parse_int, default=250)

    args = parser.parse_args()
    dev = find_device()

    if args.cmd == "config":
        configure_device(dev, args.rate, args.lanes, args.h_res, args.v_res,
                         args.hsfreq, args.phy_clock)
        print_status(get_status(dev))
    elif args.cmd == "start":
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_SMOKE_START, args.timeout_ms & 0xFFFF, 0, None)
        print_status(get_status(dev))
    elif args.cmd == "stop":
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_SMOKE_STOP, 0, 0, None)
        print_status(get_status(dev))
    elif args.cmd == "status":
        print_status(get_status(dev))
    elif args.cmd == "phy-debug":
        set_phy_debug(dev, args.hsfreq, args.rate, args.phy_clock)
        print_status(get_status(dev))
    elif args.cmd == "smoke":
        configure_device(dev, args.rate, args.lanes, args.h_res, args.v_res,
                         args.hsfreq, args.phy_clock)
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_SMOKE_START, args.timeout_ms & 0xFFFF, 0, None)
        status = get_status(dev)
        deadline = time.monotonic() + max(1.0, args.timeout_ms / 1000.0 + 1.0)
        while status["active"] and time.monotonic() < deadline:
            time.sleep(args.poll_ms / 1000.0)
            status = get_status(dev)
        print_status(status)
    elif args.cmd == "stress-start":
        configure_device(dev, args.rate, args.lanes, args.h_res, args.v_res,
                         args.hsfreq, args.phy_clock,
                         stress_buffers=args.stress_buffers, force_extended=True)
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_STRESS_START, 0, 0, None)
        print_status(get_status(dev))
        print_stress_status(get_stress_status(dev))
    elif args.cmd == "stress-status":
        print_status(get_status(dev))
        print_stress_status(get_stress_status(dev))
    elif args.cmd == "stress":
        if args.duration_s <= 0:
            raise ValueError("duration-s must be positive")
        if args.poll_ms <= 0:
            raise ValueError("poll-ms must be positive")
        configure_device(dev, args.rate, args.lanes, args.h_res, args.v_res,
                         args.hsfreq, args.phy_clock,
                         stress_buffers=args.stress_buffers, force_extended=True)
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_STRESS_START, 0, 0, None)
        stress = get_stress_status(dev)
        deadline = time.monotonic() + args.duration_s
        try:
            while stress["active"] and time.monotonic() < deadline:
                remaining = deadline - time.monotonic()
                time.sleep(min(args.poll_ms / 1000.0, max(0.0, remaining)))
                stress = get_stress_status(dev)
        finally:
            stress = stop_stress_and_wait(dev, args.poll_ms)
        print_status(get_status(dev))
        print_stress_status(stress)
    else:
        parser.error(f"unknown command {args.cmd}")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
