#!/usr/bin/env python3
import argparse
import struct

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

REQ_FPGA_SPI_CONFIG = 0x90
REQ_FPGA_SPI_STATUS = 0x91
REQ_FPGA_SPI_XFER = 0x92
REQ_FPGA_SPI_RESULT = 0x93
REQ_FPGA_SPI_GPIO_TEST = 0x94
REQ_FPGA_SPI_GPIO_SET = 0x95

MAX_XFER_BYTES = 64

STATUS_BASE_FMT = "<IHHIi" + ("I" * 15)
STATUS_EXT_FMT = "<IHHIi" + ("I" * 23)
STATUS_MAGIC = 0x46535049
STATUS_BASE_KEYS = (
    "magic", "version", "reserved", "initialized", "last_error",
    "clock_hz", "mode", "transfer_count", "tx_bytes", "rx_bytes",
    "irq_level", "max_transfer_bytes", "last_tx_len", "last_rx_len",
    "host_id", "cs_gpio", "sck_gpio", "mosi_gpio", "miso_gpio",
    "irq_gpio",
)
STATUS_EXT_KEYS = STATUS_BASE_KEYS + (
    "bus_ready", "pin_levels", "last_pre_levels", "last_post_levels",
    "gpio_test_count", "gpio_test_cycles", "gpio_test_last_levels",
    "reserved2",
)

XFER_REQUEST_FMT = f"<HHI{MAX_XFER_BYTES}s"
RESULT_FMT = f"<IHHIIiII{MAX_XFER_BYTES}s"
RESULT_MAGIC = 0x46535052
RESULT_KEYS = (
    "magic", "version", "reserved", "tx_len", "rx_len", "error",
    "irq_level", "transfer_count", "data",
)


def parse_int(value):
    return int(value, 0)


def parse_byte(value):
    parsed = int(value, 0)
    if parsed < 0 or parsed > 0xFF:
        raise argparse.ArgumentTypeError("byte must be 0..255")
    return parsed


def parse_hex_bytes(items):
    if len(items) == 1:
        compact = items[0].replace("_", "").replace("-", "").replace(":", "")
        if compact.startswith("0x"):
            compact = compact[2:]
        if len(compact) > 2:
            if len(compact) % 2 != 0:
                raise argparse.ArgumentTypeError("hex byte string length must be even")
            return bytes.fromhex(compact)
    return bytes(parse_byte(item) for item in items)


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
    if len(raw) >= struct.calcsize(STATUS_EXT_FMT):
        values = struct.unpack(STATUS_EXT_FMT, raw[:struct.calcsize(STATUS_EXT_FMT)])
        status = dict(zip(STATUS_EXT_KEYS, values))
    else:
        values = struct.unpack(STATUS_BASE_FMT, raw[:struct.calcsize(STATUS_BASE_FMT)])
        status = dict(zip(STATUS_BASE_KEYS, values))
    if status["magic"] != STATUS_MAGIC:
        raise RuntimeError(f"bad status magic 0x{status['magic']:08x}")
    return status


def unpack_result(raw):
    values = struct.unpack(RESULT_FMT, bytes(raw))
    result = dict(zip(RESULT_KEYS, values))
    if result["magic"] != RESULT_MAGIC:
        raise RuntimeError(f"bad result magic 0x{result['magic']:08x}")
    result["data"] = result["data"][:result["rx_len"]]
    return result


def ctrl_status(dev):
    raw = dev.ctrl_transfer(
        CTRL_IN, REQ_FPGA_SPI_STATUS, 0, 0, struct.calcsize(STATUS_EXT_FMT)
    )
    return unpack_status(raw)


def ctrl_config(dev, clock_hz, mode):
    clock_khz = int(clock_hz) // 1000
    if clock_khz <= 0 or clock_khz > 0xFFFF:
        raise ValueError("clock must be 1 kHz..65.535 MHz")
    dev.ctrl_transfer(CTRL_OUT, REQ_FPGA_SPI_CONFIG, clock_khz, mode & 0x3, None)


def ctrl_gpio_test(dev, cycles, delay_us):
    if cycles < 0 or cycles > 0xFFFF:
        raise ValueError("cycles must fit in 0..65535")
    if delay_us < 0 or delay_us > 0xFFFF:
        raise ValueError("delay-us must fit in 0..65535")
    dev.ctrl_transfer(
        CTRL_OUT,
        REQ_FPGA_SPI_GPIO_TEST,
        cycles & 0xFFFF,
        delay_us & 0xFFFF,
        None,
    )


def ctrl_gpio_set(dev, levels):
    dev.ctrl_transfer(
        CTRL_OUT,
        REQ_FPGA_SPI_GPIO_SET,
        levels & 0x7,
        0,
        None,
    )


def ctrl_xfer(dev, tx, rx_len=None, flags=0):
    tx = bytes(tx)
    if rx_len is None:
        rx_len = len(tx)
    if len(tx) > MAX_XFER_BYTES or rx_len > MAX_XFER_BYTES:
        raise ValueError(f"transfer length must be <= {MAX_XFER_BYTES} bytes")
    payload = struct.pack(
        XFER_REQUEST_FMT,
        len(tx),
        rx_len,
        flags & 0xFFFFFFFF,
        tx + bytes(MAX_XFER_BYTES - len(tx)),
    )
    dev.ctrl_transfer(CTRL_OUT, REQ_FPGA_SPI_XFER, 0, 0, payload)
    raw = dev.ctrl_transfer(
        CTRL_IN, REQ_FPGA_SPI_RESULT, 0, 0, struct.calcsize(RESULT_FMT)
    )
    return unpack_result(raw)


def spi_reg_read8(dev, addr):
    tx = bytes((
        0x03,
        (addr >> 24) & 0xFF,
        (addr >> 16) & 0xFF,
        (addr >> 8) & 0xFF,
        addr & 0xFF,
        0x00,
    ))
    result = ctrl_xfer(dev, tx, rx_len=len(tx))
    value = result["data"][5] if len(result["data"]) >= 6 else 0
    return result, value


def spi_reg_write8(dev, addr, value):
    tx = bytes((
        0x02,
        (addr >> 24) & 0xFF,
        (addr >> 16) & 0xFF,
        (addr >> 8) & 0xFF,
        addr & 0xFF,
        value & 0xFF,
    ))
    return ctrl_xfer(dev, tx, rx_len=0)


def print_status(status):
    print(
        "fpga_spi: "
        f"initialized={status['initialized']} "
        f"last_error={status['last_error']} "
        f"clock_hz={status['clock_hz']} "
        f"mode={status['mode']} "
        f"irq={status['irq_level']} "
        f"xfer={status['transfer_count']} "
        f"tx_bytes={status['tx_bytes']} "
        f"rx_bytes={status['rx_bytes']} "
        f"last_tx={status['last_tx_len']} "
        f"last_rx={status['last_rx_len']} "
        f"max_xfer={status['max_transfer_bytes']}"
    )
    print(
        "p4 pins: "
        f"CS=IO{status['cs_gpio']} "
        f"SCK=IO{status['sck_gpio']} "
        f"MOSI=IO{status['mosi_gpio']} "
        f"MISO=IO{status['miso_gpio']} "
        f"IRQ=IO{status['irq_gpio']}"
    )
    print("DSLogic: CH4=IO44/IRQ CH5=IO45/MISO CH6=IO46/MOSI CH7=IO47/SCK CH8=IO48/CS")
    if "pin_levels" in status:
        def bits(value):
            return (
                f"cs={value & 1} sck={(value >> 1) & 1} "
                f"mosi={(value >> 2) & 1} miso={(value >> 3) & 1} "
                f"irq={(value >> 4) & 1}"
            )
        print(
            "debug: "
            f"bus_ready={status['bus_ready']} "
            f"pin_levels=0x{status['pin_levels']:02x}({bits(status['pin_levels'])}) "
            f"last_pre=0x{status['last_pre_levels']:02x}({bits(status['last_pre_levels'])}) "
            f"last_post=0x{status['last_post_levels']:02x}({bits(status['last_post_levels'])})"
        )
        print(
            "gpio-test: "
            f"count={status['gpio_test_count']} "
            f"cycles={status['gpio_test_cycles']} "
            f"last=0x{status['gpio_test_last_levels']:02x}({bits(status['gpio_test_last_levels'])})"
        )


def print_result(result):
    data_hex = result["data"].hex(" ")
    print(
        f"xfer tx_len={result['tx_len']} rx_len={result['rx_len']} "
        f"error={result['error']} irq={result['irq_level']} "
        f"count={result['transfer_count']} rx=[{data_hex}]"
    )


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="HBProbe FPGA transparent USB-to-SPI bridge"
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_cfg = sub.add_parser("config")
    p_cfg.add_argument("--clock", type=parse_int, default=1_000_000)
    p_cfg.add_argument("--mode", type=parse_int, default=0)

    sub.add_parser("status")

    p_xfer = sub.add_parser("xfer")
    p_xfer.add_argument("tx", nargs="+", help="bytes, e.g. '02 00 00 00 10 aa'")
    p_xfer.add_argument("--rx-len", type=parse_int)

    p_read = sub.add_parser("read")
    p_read.add_argument("addr", type=parse_int)
    p_read.add_argument("--repeat", type=parse_int, default=1)
    p_read.add_argument("--gap-ms", type=parse_int, default=0)

    p_write = sub.add_parser("write")
    p_write.add_argument("addr", type=parse_int)
    p_write.add_argument("value", type=parse_int)
    p_write.add_argument("--no-readback", action="store_true")

    p_gpio = sub.add_parser("gpio-pulse")
    p_gpio.add_argument("--cycles", type=parse_int, default=64)
    p_gpio.add_argument("--delay-us", type=parse_int, default=10)

    p_gpio_set = sub.add_parser("gpio-set")
    p_gpio_set.add_argument("--cs", type=parse_int, choices=(0, 1), required=True)
    p_gpio_set.add_argument("--sck", type=parse_int, choices=(0, 1), default=0)
    p_gpio_set.add_argument("--mosi", type=parse_int, choices=(0, 1), default=0)

    args = parser.parse_args(argv)
    dev = find_device()

    if args.cmd == "config":
        ctrl_config(dev, args.clock, args.mode)
        print_status(ctrl_status(dev))
    elif args.cmd == "status":
        print_status(ctrl_status(dev))
    elif args.cmd == "xfer":
        tx = parse_hex_bytes(args.tx)
        result = ctrl_xfer(dev, tx, args.rx_len)
        print_result(result)
        if result["error"] != 0:
            return 1
    elif args.cmd == "read":
        import time
        exit_code = 0
        for index in range(args.repeat):
            result, value = spi_reg_read8(dev, args.addr)
            prefix = f"[{index + 1}/{args.repeat}] " if args.repeat != 1 else ""
            print(prefix, end="")
            print_result(result)
            print(
                f"{prefix}read8 addr=0x{args.addr & 0xFFFFFFFF:08x} "
                f"value=0x{value:02x}"
            )
            if result["error"] != 0:
                exit_code = 1
            if index + 1 != args.repeat and args.gap_ms > 0:
                time.sleep(args.gap_ms / 1000.0)
        return exit_code
    elif args.cmd == "write":
        result = spi_reg_write8(dev, args.addr, args.value)
        print_result(result)
        print(
            f"write8 addr=0x{args.addr & 0xFFFFFFFF:08x} "
            f"value=0x{args.value & 0xFF:02x}"
        )
        if result["error"] != 0:
            return 1
        if not args.no_readback:
            read_result, readback = spi_reg_read8(dev, args.addr)
            print(
                f"readback addr=0x{args.addr & 0xFFFFFFFF:08x} "
                f"value=0x{readback:02x}"
            )
            if read_result["error"] != 0:
                return 1
    elif args.cmd == "gpio-pulse":
        ctrl_gpio_test(dev, args.cycles, args.delay_us)
        print_status(ctrl_status(dev))
    elif args.cmd == "gpio-set":
        levels = (args.cs & 1) | ((args.sck & 1) << 1) | ((args.mosi & 1) << 2)
        ctrl_gpio_set(dev, levels)
        print_status(ctrl_status(dev))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
