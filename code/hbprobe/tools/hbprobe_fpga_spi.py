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
XFER_F_RAW = 0x00000000
XFER_F_QSPI_QUAD_WRITE = 0x00000001
XFER_F_QSPI_QUAD_READ = 0x00000002
XFER_F_SPI_WRITE = 0x00000003
XFER_F_SPI_READ = 0x00000004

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
        compact = (
            items[0]
            .replace("_", "")
            .replace("-", "")
            .replace(":", "")
            .replace(" ", "")
        )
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
        levels & 0x67,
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
    result = ctrl_xfer(
        dev,
        qspi_header(0x03, addr),
        rx_len=1,
        flags=XFER_F_SPI_READ,
    )
    value = result["data"][0] if len(result["data"]) >= 1 else 0
    return result, value


def spi_reg_write8(dev, addr, value):
    return ctrl_xfer(
        dev,
        qspi_header(0x02, addr) + bytes((value & 0xFF,)),
        rx_len=0,
        flags=XFER_F_SPI_WRITE,
    )


def qspi_header(opcode, addr):
    return bytes((
        opcode & 0xFF,
        (addr >> 24) & 0xFF,
        (addr >> 16) & 0xFF,
        (addr >> 8) & 0xFF,
        addr & 0xFF,
    ))


def qspi_quad_write(dev, addr, data, opcode=0x32):
    data = bytes(data)
    if len(data) > MAX_XFER_BYTES - 5:
        raise ValueError(f"quad write payload must be <= {MAX_XFER_BYTES - 5} bytes")
    return ctrl_xfer(
        dev,
        qspi_header(opcode, addr) + data,
        rx_len=0,
        flags=XFER_F_QSPI_QUAD_WRITE,
    )


def qspi_quad_read(dev, addr, length, opcode=0x6B):
    if length <= 0 or length > MAX_XFER_BYTES:
        raise ValueError(f"quad read length must be 1..{MAX_XFER_BYTES} bytes")
    return ctrl_xfer(
        dev,
        qspi_header(opcode, addr),
        rx_len=length,
        flags=XFER_F_QSPI_QUAD_READ,
    )


def require_result_ok(result, label):
    if result["error"] != 0:
        print_result(result)
        raise RuntimeError(f"{label} failed with device error {result['error']}")


def require_equal(actual, expected, label):
    if actual != expected:
        raise RuntimeError(f"{label}: expected 0x{expected:x}, got 0x{actual:x}")
    print(f"PASS {label}: 0x{actual:x}")


def run_qspi_smoke(dev, clock_hz, mode):
    ctrl_config(dev, clock_hz, mode)
    print_status(ctrl_status(dev))

    result, value = spi_reg_read8(dev, 0x00)
    require_result_ok(result, "legacy id read")
    require_equal(value, 0xA7, "legacy id")

    result, value = spi_reg_read8(dev, 0x01)
    require_result_ok(result, "legacy version read")
    require_equal(value, 0x20, "legacy version")

    result = spi_reg_write8(dev, 0x02, 0xC3)
    require_result_ok(result, "legacy scratch write")
    result, value = spi_reg_read8(dev, 0x02)
    require_result_ok(result, "legacy scratch readback")
    require_equal(value, 0xC3, "legacy scratch")

    pattern = bytes.fromhex("de ad be ef 01 23 45 67")
    result = qspi_quad_write(dev, 0x80, pattern)
    require_result_ok(result, "quad scratch write")
    result = qspi_quad_read(dev, 0x80, len(pattern))
    require_result_ok(result, "quad scratch read")
    if result["data"] != pattern:
        raise RuntimeError(
            f"quad scratch mismatch: expected {pattern.hex(' ')}, "
            f"got {result['data'].hex(' ')}"
        )
    print(f"PASS quad scratch: {result['data'].hex(' ')}")

    for addr, value in ((0x2C, 0x04), (0x2D, 0x00), (0x20, 0x01)):
        require_result_ok(spi_reg_write8(dev, addr, value), f"legacy write 0x{addr:02x}")
    result, value = spi_reg_read8(dev, 0x21)
    require_result_ok(result, "ila armed status read")
    require_equal(value, 0x08, "ila armed status")

    require_result_ok(spi_reg_write8(dev, 0x20, 0x08), "ila force trigger")
    result, value = spi_reg_read8(dev, 0x21)
    require_result_ok(result, "ila done status read")
    require_equal(value, 0x30, "ila done status")

    result, trig_lo = spi_reg_read8(dev, 0x36)
    require_result_ok(result, "trigger addr lo")
    result, trig_hi = spi_reg_read8(dev, 0x37)
    require_result_ok(result, "trigger addr hi")
    trigger_addr = ((trig_hi << 8) | trig_lo) & 0x1FF
    require_result_ok(spi_reg_write8(dev, 0x30, trigger_addr & 0xFF), "read addr lo")
    require_result_ok(spi_reg_write8(dev, 0x31, (trigger_addr >> 8) & 0x01), "read addr hi")
    result = qspi_quad_read(dev, 0x32, 4)
    require_result_ok(result, "quad ila word read")
    word = int.from_bytes(result["data"], "little")
    if (word & 0xFFFF) != 0x0820 or ((word >> 19) & 1) != 1:
        raise RuntimeError(f"ILA word mismatch: 0x{word:08x}")
    print(f"PASS quad ila word: 0x{word:08x} trigger_addr=0x{trigger_addr:03x}")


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
        f"DQ0=IO{status['mosi_gpio']} "
        f"DQ1=IO{status['miso_gpio']} "
        "DQ2=IO49 "
        "DQ3=IO50 "
        f"IRQ=IO{status['irq_gpio']}"
    )
    print("QSPI LA: DQ2=IO49/external CH15 DQ3=IO50/external CH14")
    if "pin_levels" in status:
        def bits(value):
            return (
                f"cs={value & 1} sck={(value >> 1) & 1} "
                f"dq0={(value >> 2) & 1} dq1={(value >> 3) & 1} "
                f"irq={(value >> 4) & 1} "
                f"dq2={(value >> 5) & 1} dq3={(value >> 6) & 1}"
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
        description="HBProbe FPGA transparent USB-to-SPI/QSPI bridge"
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

    p_qread = sub.add_parser("qread")
    p_qread.add_argument("addr", type=parse_int)
    p_qread.add_argument("length", type=parse_int)
    p_qread.add_argument("--opcode", type=parse_int, default=0x6B)

    p_qwrite = sub.add_parser("qwrite")
    p_qwrite.add_argument("addr", type=parse_int)
    p_qwrite.add_argument("data", nargs="+", help="bytes, e.g. 'de ad be ef'")
    p_qwrite.add_argument("--opcode", type=parse_int, default=0x32)

    p_smoke = sub.add_parser("qspi-smoke")
    p_smoke.add_argument("--clock", type=parse_int, default=1_000_000)
    p_smoke.add_argument("--mode", type=parse_int, default=0)

    p_gpio = sub.add_parser("gpio-pulse")
    p_gpio.add_argument("--cycles", type=parse_int, default=64)
    p_gpio.add_argument("--delay-us", type=parse_int, default=10)

    p_gpio_set = sub.add_parser("gpio-set")
    p_gpio_set.add_argument("--cs", type=parse_int, choices=(0, 1), required=True)
    p_gpio_set.add_argument("--sck", type=parse_int, choices=(0, 1), default=0)
    p_gpio_set.add_argument("--mosi", type=parse_int, choices=(0, 1), default=0)
    p_gpio_set.add_argument("--dq2", type=parse_int, choices=(0, 1), default=0)
    p_gpio_set.add_argument("--dq3", type=parse_int, choices=(0, 1), default=0)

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
    elif args.cmd == "qread":
        result = qspi_quad_read(dev, args.addr, args.length, args.opcode)
        print_result(result)
        print(
            f"qread addr=0x{args.addr & 0xFFFFFFFF:08x} "
            f"len={args.length} data={result['data'].hex(' ')}"
        )
        if result["error"] != 0:
            return 1
    elif args.cmd == "qwrite":
        data = parse_hex_bytes(args.data)
        result = qspi_quad_write(dev, args.addr, data, args.opcode)
        print_result(result)
        print(
            f"qwrite addr=0x{args.addr & 0xFFFFFFFF:08x} "
            f"len={len(data)} data={data.hex(' ')}"
        )
        if result["error"] != 0:
            return 1
    elif args.cmd == "qspi-smoke":
        run_qspi_smoke(dev, args.clock, args.mode)
    elif args.cmd == "gpio-pulse":
        ctrl_gpio_test(dev, args.cycles, args.delay_us)
        print_status(ctrl_status(dev))
    elif args.cmd == "gpio-set":
        levels = (
            (args.cs & 1)
            | ((args.sck & 1) << 1)
            | ((args.mosi & 1) << 2)
            | ((args.dq2 & 1) << 5)
            | ((args.dq3 & 1) << 6)
        )
        ctrl_gpio_set(dev, levels)
        print_status(ctrl_status(dev))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
