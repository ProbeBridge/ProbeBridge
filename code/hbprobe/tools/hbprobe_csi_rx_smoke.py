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
STATUS_DIAG_FMT = "I" * 33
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
)
STATUS_FMT = STATUS_BASE_FMT + STATUS_DIAG_FMT
STATUS_KEYS = STATUS_BASE_KEYS + STATUS_DIAG_KEYS
STATUS_MAGIC = 0x43534952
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
        )


def pack_config_value(rate_mbps, lanes):
    if rate_mbps < 0 or rate_mbps > 0x0FFF:
        raise ValueError("rate must fit in 0..4095 Mbps")
    if lanes < 0 or lanes > 2:
        raise ValueError("lanes must be 0, 1, or 2")
    return (rate_mbps & 0x0FFF) | ((lanes & 0x3) << 12)


def pack_config_index(h_res, v_res):
    if h_res % 8 != 0:
        raise ValueError("h-res must be a multiple of 8")
    h_units = h_res // 8
    if h_units < 0 or h_units > 0xFF or v_res < 0 or v_res > 0xFF:
        raise ValueError("encoded h-res/8 and v-res must fit in one byte each")
    return (h_units & 0xFF) | ((v_res & 0xFF) << 8)


def set_phy_debug(dev, hsfreq_arg, rate_mbps):
    valid, hsfreq = parse_hsfreq(hsfreq_arg, rate_mbps)
    value = ((1 if valid else 0) << 15) | (hsfreq & 0x3F)
    dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_SMOKE_PHY_DEBUG, value, 0, None)


def main():
    parser = argparse.ArgumentParser(description="HBProbe ESP32-P4 CSI RX smoke control")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_config = sub.add_parser("config")
    p_config.add_argument("--rate", type=parse_int, default=200, help="lane bit rate Mbps")
    p_config.add_argument("--lanes", type=parse_int, default=2)
    p_config.add_argument("--h-res", type=parse_int, default=64)
    p_config.add_argument("--v-res", type=parse_int, default=16)
    p_config.add_argument("--hsfreq", default="none", help="'none', 'trm', or raw 0..0x3f override")

    p_start = sub.add_parser("start")
    p_start.add_argument("--timeout-ms", type=parse_int, default=1000)

    sub.add_parser("stop")
    sub.add_parser("status")

    p_phy = sub.add_parser("phy-debug")
    p_phy.add_argument("--rate", type=parse_int, default=200)
    p_phy.add_argument("--hsfreq", default="none", help="'none', 'trm', or raw 0..0x3f override")

    p_smoke = sub.add_parser("smoke")
    p_smoke.add_argument("--rate", type=parse_int, default=200)
    p_smoke.add_argument("--lanes", type=parse_int, default=2)
    p_smoke.add_argument("--h-res", type=parse_int, default=64)
    p_smoke.add_argument("--v-res", type=parse_int, default=16)
    p_smoke.add_argument("--timeout-ms", type=parse_int, default=1000)
    p_smoke.add_argument("--poll-ms", type=parse_int, default=100)
    p_smoke.add_argument("--hsfreq", default="none", help="'none', 'trm', or raw 0..0x3f override")

    args = parser.parse_args()
    dev = find_device()

    if args.cmd == "config":
        dev.ctrl_transfer(
            CTRL_OUT,
            REQ_CSI_RX_SMOKE_CONFIG,
            pack_config_value(args.rate, args.lanes),
            pack_config_index(args.h_res, args.v_res),
            None,
        )
        set_phy_debug(dev, args.hsfreq, args.rate)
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
        set_phy_debug(dev, args.hsfreq, args.rate)
        print_status(get_status(dev))
    elif args.cmd == "smoke":
        dev.ctrl_transfer(
            CTRL_OUT,
            REQ_CSI_RX_SMOKE_CONFIG,
            pack_config_value(args.rate, args.lanes),
            pack_config_index(args.h_res, args.v_res),
            None,
        )
        set_phy_debug(dev, args.hsfreq, args.rate)
        dev.ctrl_transfer(CTRL_OUT, REQ_CSI_RX_SMOKE_START, args.timeout_ms & 0xFFFF, 0, None)
        status = get_status(dev)
        deadline = time.monotonic() + max(1.0, args.timeout_ms / 1000.0 + 1.0)
        while status["active"] and time.monotonic() < deadline:
            time.sleep(args.poll_ms / 1000.0)
            status = get_status(dev)
        print_status(status)
    else:
        parser.error(f"unknown command {args.cmd}")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
