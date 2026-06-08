#!/usr/bin/env python3
import argparse
import os
import struct
import sys
import time

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None

try:
    import usb1
except ImportError:
    usb1 = None

VID = 0x0D28
PID = 0x0205
EP_OUT = 0x01
EP_IN = 0x81
EP_BRIDGE_OUT = 0x02
EP_BRIDGE_IN = 0x82
EP_BRIDGE_OUT1 = 0x07
EP_BRIDGE_IN1 = 0x87
EP_LA_OUT = 0x03
EP_LA_IN0 = 0x85
EP_LA_IN1 = 0x86
INTERFACE_DAP = 2
INTERFACE_BRIDGE = 3
INTERFACE_LA = 4

REQ_SET_MODE = 0x01
REQ_RESET = 0x02
REQ_GET_STATS = 0x03

MODE_IDLE = 0
MODE_SINK = 1
MODE_SOURCE = 2
MODE_ECHO = 3

CTRL_OUT = 0x40
CTRL_IN = 0xC0

STATS_FMT = "<IHHQQQQQII"
STATS_MAGIC = 0x48535034


def find_device(interface=INTERFACE_DAP):
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise SystemExit(f"device {VID:04x}:{PID:04x} not found")

    try:
        dev.set_configuration()
    except usb.core.USBError:
        pass

    if os.name != "nt":
        try:
            if dev.is_kernel_driver_active(interface):
                dev.detach_kernel_driver(interface)
        except (NotImplementedError, usb.core.USBError):
            pass

    usb.util.claim_interface(dev, interface)
    return dev


def ctrl_set_mode(dev, mode):
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_MODE, mode, 0, None)


def ctrl_reset(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_RESET, 0, 0, None)


def ctrl_stats(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_GET_STATS, 0, 0, struct.calcsize(STATS_FMT)))
    stats = struct.unpack(STATS_FMT, raw)
    if stats[0] != STATS_MAGIC:
        raise RuntimeError("bad stats magic")
    keys = (
        "magic",
        "version",
        "mode",
        "rx_bytes",
        "tx_bytes",
        "rx_packets",
        "tx_packets",
        "rx_dropped",
        "usb_speed",
        "reserved",
    )
    return dict(zip(keys, stats))


def rate_line(name, total, elapsed):
    mib = total / (1024 * 1024)
    mb_per_s = total / elapsed / 1_000_000
    return f"{name}: {mib:.2f} MiB in {elapsed:.3f}s, {mb_per_s:.2f} MB/s"


def test_out_ep(interface, ep_out, label, seconds, chunk_size, timeout_ms):
    dev = find_device(interface)
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_SINK)
    payload = bytes((i & 0xFF for i in range(chunk_size)))
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        total += dev.write(ep_out, payload, timeout=timeout_ms)
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line(label, total, elapsed))
    print("device:", ctrl_stats(dev))
    usb.util.release_interface(dev, interface)


def test_out(dev, seconds, chunk_size, timeout_ms):
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_SINK)
    payload = bytes((i & 0xFF for i in range(chunk_size)))
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        total += dev.write(EP_OUT, payload, timeout=timeout_ms)
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line("PC -> P4 DAP bulk OUT", total, elapsed))
    print("device:", ctrl_stats(dev))


def test_in(dev, seconds, chunk_size, timeout_ms):
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_SOURCE)
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        total += len(dev.read(EP_IN, chunk_size, timeout=timeout_ms))
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line("P4 -> PC bulk IN", total, elapsed))
    print("device:", ctrl_stats(dev))


def test_in_async(seconds, chunk_size, timeout_ms, async_depth):
    test_multi_in_async(seconds, chunk_size, timeout_ms, async_depth, [EP_IN], INTERFACE_DAP)


def interfaces_for_endpoints(endpoints):
    interfaces = []
    if EP_IN in endpoints:
        interfaces.append(INTERFACE_DAP)
    if EP_BRIDGE_IN in endpoints or EP_BRIDGE_IN1 in endpoints:
        interfaces.append(INTERFACE_BRIDGE)
    if EP_LA_IN0 in endpoints or EP_LA_IN1 in endpoints:
        interfaces.append(INTERFACE_LA)
    return interfaces


def test_multi_in_async(seconds, chunk_size, timeout_ms, async_depth, endpoints, interface=INTERFACE_LA):
    if usb1 is None:
        raise RuntimeError("async IN requires python-libusb1: python -m pip install libusb1")

    context = usb1.USBContext()
    handle = context.openByVendorIDAndProductID(VID, PID)
    if handle is None:
        raise RuntimeError(f"device {VID:04x}:{PID:04x} not found")

    interfaces = []
    try:
        try:
            handle.setConfiguration(1)
        except usb1.USBError:
            pass
        interfaces = interfaces_for_endpoints(endpoints) if interface is None else [interface]
        for claimed_interface in interfaces:
            handle.claimInterface(claimed_interface)

        def ctrl_out(request, value=0):
            handle.controlWrite(CTRL_OUT, request, value, 0, b"", timeout=timeout_ms)

        ctrl_out(REQ_RESET)
        ctrl_out(REQ_SET_MODE, MODE_SOURCE)

        total = 0
        completed = {ep: 0 for ep in endpoints}
        stop = False
        deadline = time.perf_counter() + seconds

        def on_complete(transfer):
            nonlocal total, completed, stop
            status = transfer.getStatus()
            endpoint = transfer.getEndpoint()
            if status == usb1.TRANSFER_COMPLETED:
                total += transfer.getActualLength()
                completed[endpoint] += 1
                if time.perf_counter() < deadline:
                    transfer.submit()
                else:
                    stop = True
            elif status in (usb1.TRANSFER_CANCELLED, usb1.TRANSFER_NO_DEVICE):
                stop = True
            else:
                raise RuntimeError(f"async IN transfer failed: status={status}")

        transfers = []
        for endpoint in endpoints:
            for _ in range(async_depth):
                transfer = handle.getTransfer()
                transfer.setBulk(endpoint, chunk_size, callback=on_complete, timeout=timeout_ms)
                transfer.submit()
                transfers.append(transfer)

        start = time.perf_counter()
        while not stop:
            context.handleEventsTimeout(0.05)
            if time.perf_counter() >= deadline:
                stop = True

        for transfer in transfers:
            if transfer.isSubmitted():
                try:
                    transfer.cancel()
                except usb1.USBError:
                    pass
        while any(transfer.isSubmitted() for transfer in transfers):
            context.handleEventsTimeout(0.05)

        elapsed = time.perf_counter() - start
        ctrl_out(REQ_SET_MODE, MODE_IDLE)
        ep_names = ",".join(f"0x{endpoint:02x}" for endpoint in endpoints)
        print(rate_line(f"P4 -> PC bulk IN async depth {async_depth} eps {ep_names}", total, elapsed))
        print(f"completed async transfers: {completed}")
    finally:
        try:
            for claimed_interface in reversed(interfaces):
                handle.releaseInterface(claimed_interface)
        finally:
            handle.close()
            context.close()


def test_multi_out_async(seconds, chunk_size, timeout_ms, async_depth, endpoints, interface=INTERFACE_BRIDGE):
    if usb1 is None:
        raise RuntimeError("async OUT requires python-libusb1: python -m pip install libusb1")

    context = usb1.USBContext()
    handle = context.openByVendorIDAndProductID(VID, PID)
    if handle is None:
        raise RuntimeError(f"device {VID:04x}:{PID:04x} not found")

    try:
        try:
            handle.setConfiguration(1)
        except usb1.USBError:
            pass
        handle.claimInterface(interface)

        def ctrl_out(request, value=0):
            handle.controlWrite(CTRL_OUT, request, value, 0, b"", timeout=timeout_ms)

        ctrl_out(REQ_RESET)
        ctrl_out(REQ_SET_MODE, MODE_SINK)

        total = 0
        completed = {ep: 0 for ep in endpoints}
        stop = False
        deadline = time.perf_counter() + seconds
        payload = bytes((i & 0xFF for i in range(chunk_size)))

        def on_complete(transfer):
            nonlocal total, completed, stop
            status = transfer.getStatus()
            endpoint = transfer.getEndpoint()
            if status == usb1.TRANSFER_COMPLETED:
                total += transfer.getActualLength()
                completed[endpoint] += 1
                if time.perf_counter() < deadline:
                    transfer.submit()
                else:
                    stop = True
            elif status in (usb1.TRANSFER_CANCELLED, usb1.TRANSFER_NO_DEVICE):
                stop = True
            else:
                raise RuntimeError(f"async OUT transfer failed: status={status}")

        transfers = []
        for endpoint in endpoints:
            for _ in range(async_depth):
                transfer = handle.getTransfer()
                transfer.setBulk(endpoint, payload, callback=on_complete, timeout=timeout_ms)
                transfer.submit()
                transfers.append(transfer)

        start = time.perf_counter()
        while not stop:
            context.handleEventsTimeout(0.05)
            if time.perf_counter() >= deadline:
                stop = True

        for transfer in transfers:
            if transfer.isSubmitted():
                try:
                    transfer.cancel()
                except usb1.USBError:
                    pass
        while any(transfer.isSubmitted() for transfer in transfers):
            context.handleEventsTimeout(0.05)

        elapsed = time.perf_counter() - start
        ctrl_out(REQ_SET_MODE, MODE_IDLE)
        ep_names = ",".join(f"0x{endpoint:02x}" for endpoint in endpoints)
        print(rate_line(f"PC -> P4 bulk OUT async depth {async_depth} eps {ep_names}", total, elapsed))
        print(f"completed async transfers: {completed}")
    finally:
        try:
            handle.releaseInterface(interface)
        finally:
            handle.close()
            context.close()


def test_echo(dev, seconds, chunk_size, timeout_ms):
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_ECHO)
    payload = bytes((0xA5 ^ i) & 0xFF for i in range(chunk_size))
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        written = dev.write(EP_OUT, payload, timeout=timeout_ms)
        got = bytes(dev.read(EP_IN, written, timeout=timeout_ms))
        if got != payload[:written]:
            raise RuntimeError("echo data mismatch")
        total += written
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line("echo round-trip payload", total, elapsed))
    print("device:", ctrl_stats(dev))


def main():
    parser = argparse.ArgumentParser(description="HBProbe ESP32-P4 USB HS bulk benchmark")
    parser.add_argument("direction", choices=(
        "out", "dapout", "bridgeout", "bridgeout1", "laout",
        "in", "dapin", "bridgein", "bridgein1", "lain", "multiin", "triplein", "allin", "echo", "stats"
    ))
    parser.add_argument("-t", "--seconds", type=float, default=10.0)
    parser.add_argument("-s", "--chunk-size", type=int, default=256 * 1024)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--async-depth", type=int, default=0,
                        help="use this many queued libusb async transfers for async endpoints")
    args = parser.parse_args()

    if args.direction in ("in", "dapin") and args.async_depth > 0:
        test_in_async(args.seconds, args.chunk_size, args.timeout_ms, args.async_depth)
        return
    if args.direction == "bridgein":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_BRIDGE_IN, EP_BRIDGE_IN1], INTERFACE_BRIDGE)
        return
    if args.direction == "bridgein1":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_BRIDGE_IN], INTERFACE_BRIDGE)
        return
    if args.direction in ("lain", "multiin", "triplein"):
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_LA_IN0, EP_LA_IN1], INTERFACE_LA)
        return
    if args.direction == "allin":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_IN, EP_BRIDGE_IN, EP_BRIDGE_IN1, EP_LA_IN0, EP_LA_IN1], None)
        return
    if args.direction in ("out", "dapout"):
        test_out_ep(INTERFACE_DAP, EP_OUT, "PC -> P4 DAP bulk OUT", args.seconds,
                    args.chunk_size, args.timeout_ms)
        return
    if args.direction == "bridgeout":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_out_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                             [EP_BRIDGE_OUT, EP_BRIDGE_OUT1], INTERFACE_BRIDGE)
        return
    if args.direction == "bridgeout1":
        test_out_ep(INTERFACE_BRIDGE, EP_BRIDGE_OUT, "PC -> P4 bridge bulk OUT",
                    args.seconds, args.chunk_size, args.timeout_ms)
        return
    if args.direction == "laout":
        test_out_ep(INTERFACE_LA, EP_LA_OUT, "PC -> P4 LA control bulk OUT",
                    args.seconds, args.chunk_size, args.timeout_ms)
        return
    dev = find_device()
    if args.direction == "in":
        test_in(dev, args.seconds, args.chunk_size, args.timeout_ms)
    elif args.direction == "echo":
        test_echo(dev, args.seconds, min(args.chunk_size, 65536), args.timeout_ms)
    else:
        print(ctrl_stats(dev))

    usb.util.release_interface(dev, INTERFACE_DAP)


if __name__ == "__main__":
    try:
        main()
    except usb.core.USBError as exc:
        print(f"USB error: {exc}", file=sys.stderr)
        print("On Windows, close any other process using the CMSIS-DAP v2 WinUSB interface.", file=sys.stderr)
        raise
