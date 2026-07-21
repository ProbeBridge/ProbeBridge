#!/usr/bin/env python3
import argparse
import subprocess
import struct
import sys
import time
import zipfile
from pathlib import Path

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
REQ_FPGA_SPI_RELEASE = 0x96

AUTO_RELEASE_COMMANDS = frozenset({
    "config",
    "xfer",
    "read",
    "write",
    "qread",
    "qwrite",
    "qspi-smoke",
    "ila-capture",
    "gpio-pulse",
})

MAX_XFER_BYTES = 64
XFER_F_RAW = 0x00000000
XFER_F_QSPI_QUAD_WRITE = 0x00000001
XFER_F_QSPI_QUAD_READ = 0x00000002
XFER_F_SPI_WRITE = 0x00000003
XFER_F_SPI_READ = 0x00000004

ILA_DEPTH = 512
ILA_DEFAULT_SAMPLE_RATE_HZ = 21_000_000
ILA_SIGNAL_BITS = (
    ("last_addr[0]", 0),
    ("last_addr[1]", 1),
    ("last_addr[2]", 2),
    ("last_addr[3]", 3),
    ("last_addr[4]", 4),
    ("last_addr[5]", 5),
    ("last_addr[6]", 6),
    ("last_addr[7]", 7),
    ("last_wdata[0]", 8),
    ("last_wdata[1]", 9),
    ("last_wdata[2]", 10),
    ("last_wdata[3]", 11),
    ("last_wdata[4]", 12),
    ("last_wdata[5]", 13),
    ("last_wdata[6]", 14),
    ("last_wdata[7]", 15),
    ("bus_wr_en", 16),
    ("bus_rd_en", 17),
    ("ila_arm_pulse", 18),
    ("ila_force_trigger_pulse", 19),
    ("ila_armed", 20),
    ("ila_triggered", 21),
    ("ila_done", 22),
    ("sys_sample_counter[0]", 23),
    ("sys_sample_counter[1]", 24),
    ("sys_sample_counter[2]", 25),
    ("sys_sample_counter[3]", 26),
    ("sys_sample_counter[4]", 27),
    ("sys_sample_counter[5]", 28),
    ("sys_sample_counter[6]", 29),
    ("sys_sample_counter[7]", 30),
    ("tag0", 31),
)
ILA_VCD_BUSES = (
    ("last_addr", 7, 0),
    ("last_wdata", 15, 8),
    ("sys_sample_counter", 30, 23),
)
ILA_STAGE_A_SIGNAL_BITS = (
    ("raw_wr_en", 0),
    ("desc_wr_en", 1),
    ("desc_latched_valid", 2),
    ("desc_rd_valid", 3),
    ("capture_active_pclk", 4),
    ("desc_empty", 5),
    ("desc_full", 6),
    ("rel_full", 7),
    ("byte_valid_to_ring[0]", 8),
    ("byte_valid_to_ring[1]", 9),
    ("byte_valid_to_ring[2]", 10),
    ("byte_valid_to_ring[3]", 11),
    ("wrq_level[0]", 12),
    ("wrq_level[1]", 13),
    ("wrq_level[2]", 14),
    ("wrq_level[3]", 15),
    ("raw_wr_addr[0]", 16),
    ("raw_wr_addr[1]", 17),
    ("raw_wr_addr[2]", 18),
    ("raw_wr_addr[3]", 19),
    ("raw_wr_addr[4]", 20),
    ("raw_wr_addr[5]", 21),
    ("raw_wr_addr[6]", 22),
    ("raw_wr_addr[7]", 23),
    ("raw_wr_addr[8]", 24),
    ("osr_mode[0]", 25),
    ("osr_mode[1]", 26),
    ("desc_emit_count[0]", 27),
    ("desc_emit_count[1]", 28),
    ("desc_emit_count[2]", 29),
    ("stage_error", 30),
    ("synth_counter_lsb", 31),
)
ILA_STAGE_A_VCD_BUSES = (
    ("byte_valid_to_ring", 11, 8),
    ("wrq_level", 15, 12),
    ("raw_wr_addr", 24, 16),
    ("osr_mode", 26, 25),
    ("desc_emit_count", 29, 27),
)
ILA_PROFILES = {
    "spi-sys": (ILA_SIGNAL_BITS, ILA_VCD_BUSES),
    "stage-a": (ILA_STAGE_A_SIGNAL_BITS, ILA_STAGE_A_VCD_BUSES),
}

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


def parse_u32(value):
    parsed = int(value, 0)
    if parsed < 0 or parsed > 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("value must fit in u32")
    return parsed


def parse_depth9(value):
    parsed = int(value, 0)
    if parsed < 0 or parsed >= ILA_DEPTH:
        raise argparse.ArgumentTypeError(f"value must be 0..{ILA_DEPTH - 1}")
    return parsed


def parse_reg_write_pair(value):
    normalized = value.replace(":", "=")
    if "=" not in normalized:
        raise argparse.ArgumentTypeError("expected addr=value")
    addr_text, data_text = normalized.split("=", 1)
    addr = parse_int(addr_text)
    data = parse_byte(data_text)
    return addr & 0xFFFFFFFF, data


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


def ctrl_release(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_FPGA_SPI_RELEASE, 0, 0, None)


def command_requires_auto_release(command):
    return command in AUTO_RELEASE_COMMANDS


def close_device(dev):
    try:
        usb.util.release_interface(dev, INTERFACE_DAP)
    except usb.core.USBError:
        pass
    finally:
        usb.util.dispose_resources(dev)


def cleanup_after_command(dev, release_fpga, primary_error=None):
    errors = []
    if release_fpga:
        try:
            ctrl_release(dev)
        except BaseException as exc:
            errors.append(("FPGA SPI release", exc))

    try:
        close_device(dev)
    except BaseException as exc:
        errors.append(("USB cleanup", exc))

    if not errors:
        return

    message = "; ".join(
        f"{label} failed: {exc}" for label, exc in errors
    )
    if primary_error is not None:
        if hasattr(primary_error, "add_note"):
            primary_error.add_note(message)
        print(f"warning: {message}", file=sys.stderr)
        return

    first_error = errors[0][1]
    if len(errors) > 1 and hasattr(first_error, "add_note"):
        first_error.add_note(message)
    raise first_error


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


def spi_reg_read8_checked(dev, addr, label=None):
    result, value = spi_reg_read8(dev, addr)
    require_result_ok(result, label or f"read 0x{addr:02x}")
    return value


def spi_reg_write8_checked(dev, addr, value, label=None):
    result = spi_reg_write8(dev, addr, value)
    require_result_ok(result, label or f"write 0x{addr:02x}")
    return result


def spi_reg_write_u32_le(dev, base_addr, value):
    for byte_index in range(4):
        spi_reg_write8_checked(
            dev,
            base_addr + byte_index,
            (value >> (byte_index * 8)) & 0xFF,
            f"write u32 0x{base_addr + byte_index:02x}",
        )


def ila_read_addr(dev):
    return (
        spi_reg_read8_checked(dev, 0x36, "trigger addr lo")
        | ((spi_reg_read8_checked(dev, 0x37, "trigger addr hi") & 1) << 8)
    )


def ila_read_status_meta(dev):
    return {
        "status": spi_reg_read8_checked(dev, 0x21, "ila status"),
        "trigger_addr": (
            spi_reg_read8_checked(dev, 0x36, "trigger addr lo")
            | ((spi_reg_read8_checked(dev, 0x37, "trigger addr hi") & 1) << 8)
        ),
        "final_wr_addr": (
            spi_reg_read8_checked(dev, 0x38, "final addr lo")
            | ((spi_reg_read8_checked(dev, 0x39, "final addr hi") & 1) << 8)
        ),
        "wr_addr": (
            spi_reg_read8_checked(dev, 0x3A, "wr addr lo")
            | ((spi_reg_read8_checked(dev, 0x3B, "wr addr hi") & 1) << 8)
        ),
        "sample_count": (
            spi_reg_read8_checked(dev, 0x3C, "sample count lo")
            | ((spi_reg_read8_checked(dev, 0x3D, "sample count hi") & 1) << 8)
        ),
    }


def ila_set_read_addr(dev, addr):
    addr &= ILA_DEPTH - 1
    spi_reg_write8_checked(dev, 0x30, addr & 0xFF, "ila read addr lo")
    spi_reg_write8_checked(dev, 0x31, (addr >> 8) & 1, "ila read addr hi")


def ila_read_word(dev, addr):
    ila_set_read_addr(dev, addr)
    value = 0
    for byte_index in range(4):
        value |= spi_reg_read8_checked(
            dev, 0x32 + byte_index, f"ila data byte {byte_index}"
        ) << (byte_index * 8)
    return value & 0xFFFFFFFF


def ila_valid_addresses(meta, full_depth=False):
    if full_depth:
        count = ILA_DEPTH
    else:
        raw_count = meta["sample_count"]
        if raw_count >= ILA_DEPTH - 1:
            count = ILA_DEPTH
        else:
            count = max(0, min(ILA_DEPTH, raw_count))
    if count == 0:
        return []
    if count < ILA_DEPTH:
        start = 0
    else:
        start = (meta["final_wr_addr"] + 1) & (ILA_DEPTH - 1)
    return [(start + index) & (ILA_DEPTH - 1) for index in range(count)]


def ila_capture(
    dev,
    post_depth,
    trig_mask,
    trig_value,
    force_trigger,
    timeout_ms,
    full_depth,
    after_arm_writes=(),
):
    spi_reg_write8_checked(dev, 0x20, 0x06, "ila disarm/clear")
    spi_reg_write_u32_le(dev, 0x24, trig_mask)
    spi_reg_write_u32_le(dev, 0x28, trig_value)
    spi_reg_write8_checked(dev, 0x2C, post_depth & 0xFF, "post depth lo")
    spi_reg_write8_checked(dev, 0x2D, (post_depth >> 8) & 1, "post depth hi")
    spi_reg_write8_checked(dev, 0x20, 0x01, "ila arm")

    armed_status = spi_reg_read8_checked(dev, 0x21, "ila armed status")
    if (armed_status & 0x08) == 0:
        raise RuntimeError(f"ILA did not arm, status=0x{armed_status:02x}")

    for addr, value in after_arm_writes:
        spi_reg_write8_checked(
            dev,
            addr,
            value,
            f"after-arm write 0x{addr & 0xFFFFFFFF:08x}",
        )

    if force_trigger:
        spi_reg_write8_checked(dev, 0x20, 0x08, "ila force trigger")

    deadline = time.monotonic() + (timeout_ms / 1000.0)
    status = 0
    while time.monotonic() <= deadline:
        status = spi_reg_read8_checked(dev, 0x21, "ila done status")
        if status & 0x20:
            break
        time.sleep(0.001)
    if (status & 0x20) == 0:
        raise TimeoutError(f"ILA capture timeout, status=0x{status:02x}")

    meta = ila_read_status_meta(dev)
    addresses = ila_valid_addresses(meta, full_depth=full_depth)
    words = [ila_read_word(dev, addr) for addr in addresses]
    meta["ordered_addresses"] = addresses
    meta["trigger_index"] = (
        addresses.index(meta["trigger_addr"]) if meta["trigger_addr"] in addresses else -1
    )
    return meta, words


def sample_rate_text(sample_rate_hz):
    if sample_rate_hz % 1_000_000 == 0:
        return f"{sample_rate_hz // 1_000_000} MHz"
    if sample_rate_hz % 1_000 == 0:
        return f"{sample_rate_hz // 1_000} kHz"
    return f"{sample_rate_hz} Hz"


def default_ila_prefix():
    stamp = time.strftime("%Y%m%d_%H%M%S")
    return Path("capture") / f"fpga_ila_{stamp}"


def normalize_output_prefix(prefix_text):
    prefix = Path(prefix_text) if prefix_text else default_ila_prefix()
    if prefix.suffix:
        prefix = prefix.with_suffix("")
    prefix.parent.mkdir(parents=True, exist_ok=True)
    return prefix


def vcd_id(index):
    alphabet = [chr(ch) for ch in range(33, 127)]
    base = len(alphabet)
    if index < base:
        return alphabet[index]
    chars = []
    value = index
    while True:
        chars.append(alphabet[value % base])
        value = value // base
        if value == 0:
            break
    return "".join(chars)


def write_ila_vcd(path, words, sample_rate_hz, signal_bits=ILA_SIGNAL_BITS, vcd_buses=ILA_VCD_BUSES):
    scalar_ids = {name: vcd_id(index) for index, (name, _) in enumerate(signal_bits)}
    bus_offset = len(scalar_ids)
    bus_ids = {
        name: vcd_id(bus_offset + index)
        for index, (name, _, _) in enumerate(vcd_buses)
    }
    period_ps = max(1, int(round(1_000_000_000_000 / sample_rate_hz)))

    with path.open("w", encoding="ascii", newline="\n") as f:
        f.write("$timescale 1 ps $end\n")
        f.write("$scope module fpga_ila $end\n")
        for name, _ in signal_bits:
            f.write(f"$var wire 1 {scalar_ids[name]} {name} $end\n")
        for name, high, low in vcd_buses:
            f.write(f"$var wire {high - low + 1} {bus_ids[name]} {name} $end\n")
        f.write("$upscope $end\n")
        f.write("$enddefinitions $end\n")

        previous_scalars = {}
        previous_buses = {}
        for sample_index, word in enumerate(words):
            f.write(f"#{sample_index * period_ps}\n")
            for name, bit in signal_bits:
                value = (word >> bit) & 1
                if sample_index == 0 or previous_scalars.get(name) != value:
                    f.write(f"{value}{scalar_ids[name]}\n")
                    previous_scalars[name] = value
            for name, high, low in vcd_buses:
                value = (word >> low) & ((1 << (high - low + 1)) - 1)
                if sample_index == 0 or previous_buses.get(name) != value:
                    f.write(f"b{value:b} {bus_ids[name]}\n")
                    previous_buses[name] = value


def write_ila_sr(path, words, sample_rate_hz, signal_bits=ILA_SIGNAL_BITS):
    metadata = [
        "[global]",
        "sigrok version=0.5.2",
        "[device 1]",
        "capturefile=logic-1",
        f"total probes={len(signal_bits)}",
        f"samplerate={sample_rate_text(sample_rate_hz)}",
        "unitsize=4",
    ]
    metadata += [
        f"probe{index + 1}={name}"
        for index, (name, _) in enumerate(signal_bits)
    ]
    metadata.append("")
    payload = b"".join((word & 0xFFFFFFFF).to_bytes(4, "little") for word in words)
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as zf:
        zf.writestr("version", "2")
        zf.writestr("metadata", "\n".join(metadata))
        zf.writestr("logic-1-1", payload)


def default_dsl_converter():
    tool_path = Path(__file__).resolve()
    repo_root = tool_path.parents[3]
    return repo_root / "skill" / "sr_to_dsview_fast.py"


def write_ila_dsl(sr_path, dsl_path, converter_path):
    converter = Path(converter_path)
    if not converter.is_file():
        raise FileNotFoundError(f"DSView converter not found: {converter}")
    subprocess.run(
        [
            sys.executable,
            str(converter),
            str(sr_path),
            "-o",
            str(dsl_path),
            "--force",
            "--no-default-decoders",
        ],
        check=True,
    )


def write_ila_artifacts(
    prefix,
    words,
    sample_rate_hz,
    write_vcd,
    write_sr,
    write_dsl,
    dsl_converter,
    signal_bits=ILA_SIGNAL_BITS,
    vcd_buses=ILA_VCD_BUSES,
):
    outputs = {}
    if write_vcd:
        vcd_path = prefix.with_suffix(".vcd")
        write_ila_vcd(vcd_path, words, sample_rate_hz, signal_bits=signal_bits, vcd_buses=vcd_buses)
        outputs["vcd"] = vcd_path
    sr_path = prefix.with_suffix(".sr")
    if write_sr or write_dsl:
        write_ila_sr(sr_path, words, sample_rate_hz, signal_bits=signal_bits)
        if write_sr:
            outputs["sr"] = sr_path
    if write_dsl:
        dsl_path = prefix.with_suffix(".dsl")
        write_ila_dsl(sr_path, dsl_path, dsl_converter)
        outputs["dsl"] = dsl_path
    return outputs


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
    worker_stage_names = {
        0: "idle",
        1: "queued",
        2: "transfer",
        3: "done",
        4: "timeout",
        5: "busy-reject",
        6: "signal-failed",
        7: "recovering",
        8: "recovered",
        9: "recovery-failed",
    }
    worker_flags = status.get("reserved", 0)
    worker_busy = worker_flags & 0x1
    worker_task = (worker_flags >> 1) & 0x1
    worker_stage = (worker_flags >> 2) & 0x3FFF
    reserved2 = status.get("reserved2", 0)
    status_version = status.get("version", 1)
    if status_version >= 2:
        supported_flags = reserved2 & 0xFF
        worker_recoveries = str((reserved2 >> 8) & 0xFF)
        supported_flags_text = f"0x{supported_flags:02x}"
    else:
        supported_flags = reserved2 & 0xFFFF
        worker_recoveries = "n/a"
        supported_flags_text = f"0x{supported_flags:04x}"
    worker_timeouts = (reserved2 >> 16) & 0xFF
    worker_busy_rejects = (reserved2 >> 24) & 0xFF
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
        "worker: "
        f"task={worker_task} busy={worker_busy} "
        f"stage={worker_stage}({worker_stage_names.get(worker_stage, 'unknown')}) "
        f"timeouts={worker_timeouts} recoveries={worker_recoveries} "
        f"busy_rejects={worker_busy_rejects} flags={supported_flags_text}"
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


def parse_args(argv=None):
    parser = argparse.ArgumentParser(
        description="HBProbe FPGA transparent USB-to-SPI/QSPI bridge"
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_cfg = sub.add_parser("config")
    p_cfg.add_argument("--clock", type=parse_int, default=1_000_000)
    p_cfg.add_argument("--mode", type=parse_int, default=0)

    sub.add_parser("status")
    sub.add_parser("release", help="release FPGA SPI3 and return its pins to idle")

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

    p_ila = sub.add_parser("ila-capture")
    p_ila.add_argument("--clock", type=parse_int, default=1_000_000)
    p_ila.add_argument("--mode", type=parse_int, default=0)
    p_ila.add_argument("--post-depth", type=parse_depth9, default=8)
    p_ila.add_argument("--trigger-mask", type=parse_u32, default=0)
    p_ila.add_argument("--trigger-value", type=parse_u32, default=0)
    p_ila.add_argument("--force-trigger", dest="force_trigger", action="store_true")
    p_ila.add_argument("--no-force-trigger", dest="force_trigger", action="store_false")
    p_ila.set_defaults(force_trigger=True)
    p_ila.add_argument("--timeout-ms", type=parse_int, default=1000)
    p_ila.add_argument("--samplerate", type=parse_int, default=ILA_DEFAULT_SAMPLE_RATE_HZ)
    p_ila.add_argument("--out-prefix", default=None)
    p_ila.add_argument("--full-depth", action="store_true")
    p_ila.add_argument("--no-vcd", action="store_true")
    p_ila.add_argument("--no-sr", action="store_true")
    p_ila.add_argument("--no-dsl", action="store_true")
    p_ila.add_argument("--dsl-converter", default=str(default_dsl_converter()))
    p_ila.add_argument(
        "--profile",
        choices=sorted(ILA_PROFILES),
        default="spi-sys",
        help="signal-name profile for exported VCD/SR/DSL files",
    )
    p_ila.add_argument(
        "--after-arm-write",
        action="append",
        type=parse_reg_write_pair,
        default=[],
        metavar="ADDR=VALUE",
        help="write one 8-bit FPGA register immediately after arming ILA",
    )

    p_gpio = sub.add_parser("gpio-pulse")
    p_gpio.add_argument("--cycles", type=parse_int, default=64)
    p_gpio.add_argument("--delay-us", type=parse_int, default=10)

    p_gpio_set = sub.add_parser("gpio-set")
    p_gpio_set.add_argument("--cs", type=parse_int, choices=(0, 1), required=True)
    p_gpio_set.add_argument("--sck", type=parse_int, choices=(0, 1), default=0)
    p_gpio_set.add_argument("--mosi", type=parse_int, choices=(0, 1), default=0)
    p_gpio_set.add_argument("--dq2", type=parse_int, choices=(0, 1), default=0)
    p_gpio_set.add_argument("--dq3", type=parse_int, choices=(0, 1), default=0)

    return parser.parse_args(argv)


def run_command(dev, args):
    if args.cmd == "config":
        ctrl_config(dev, args.clock, args.mode)
        print_status(ctrl_status(dev))
    elif args.cmd == "status":
        print_status(ctrl_status(dev))
    elif args.cmd == "release":
        ctrl_release(dev)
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
    elif args.cmd == "ila-capture":
        ctrl_config(dev, args.clock, args.mode)
        prefix = normalize_output_prefix(args.out_prefix)
        signal_bits, vcd_buses = ILA_PROFILES[args.profile]
        meta, words = ila_capture(
            dev,
            post_depth=args.post_depth,
            trig_mask=args.trigger_mask,
            trig_value=args.trigger_value,
            force_trigger=args.force_trigger,
            timeout_ms=args.timeout_ms,
            full_depth=args.full_depth,
            after_arm_writes=args.after_arm_write,
        )
        outputs = write_ila_artifacts(
            prefix,
            words,
            sample_rate_hz=args.samplerate,
            write_vcd=not args.no_vcd,
            write_sr=not args.no_sr,
            write_dsl=not args.no_dsl,
            dsl_converter=args.dsl_converter,
            signal_bits=signal_bits,
            vcd_buses=vcd_buses,
        )
        print(
            "ILA capture: "
            f"profile={args.profile} "
            f"samples={len(words)} "
            f"status=0x{meta['status']:02x} "
            f"trigger_addr=0x{meta['trigger_addr']:03x} "
            f"trigger_index={meta['trigger_index']} "
            f"final_wr_addr=0x{meta['final_wr_addr']:03x} "
            f"wr_addr=0x{meta['wr_addr']:03x} "
            f"sample_count={meta['sample_count']}"
        )
        for kind, path in outputs.items():
            print(f"{kind}: {path}")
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
        print("FPGA SPI GPIO levels are held; run 'release' to return pins to idle")
    return 0


def main(argv=None):
    args = parse_args(argv)
    dev = find_device()
    primary_error = None
    try:
        return run_command(dev, args)
    except BaseException as exc:
        primary_error = exc
        raise
    finally:
        cleanup_after_command(
            dev,
            release_fpga=command_requires_auto_release(args.cmd),
            primary_error=primary_error,
        )


if __name__ == "__main__":
    raise SystemExit(main())
