#!/usr/bin/env python3
import argparse
import math
import struct
from pathlib import Path

FLASH_BASE = 0x10000000
PAYLOAD_SIZE = 256
UF2_BLOCK_SIZE = 512
RP2350_ABS_BLOCK_LOC = 0x10FFFF00

MAGIC_START0 = 0x0A324655
MAGIC_START1 = 0x9E5D5157
MAGIC_END = 0x0AB16F30
FLAG_FAMILY_ID_PRESENT = 0x00002000
FLAG_EXTENSION_FLAGS_PRESENT = 0x00008000
EXTENSION_RP2_IGNORE_BLOCK = 0x9957E304

FAMILIES = {
    "rp2040": 0xE48BFF56,
    "absolute": 0xE48BFF57,
    "rp2350-arm-s": 0xE48BFF59,
    "rp2350-riscv": 0xE48BFF5A,
}


def write_block(output, *, flags, target_addr, payload, block_no, block_count, family_id):
    header = struct.pack(
        "<IIIIIIII",
        MAGIC_START0,
        MAGIC_START1,
        flags,
        target_addr,
        PAYLOAD_SIZE,
        block_no,
        block_count,
        family_id,
    )
    output.write(header)
    output.write(payload)
    output.write(b"\x00" * (UF2_BLOCK_SIZE - len(header) - len(payload) - 4))
    output.write(struct.pack("<I", MAGIC_END))


def write_rp2350_abs_block(output):
    payload = bytearray([0xEF] * PAYLOAD_SIZE)
    payload.extend(struct.pack("<I", EXTENSION_RP2_IGNORE_BLOCK))
    write_block(
        output,
        flags=FLAG_FAMILY_ID_PRESENT | FLAG_EXTENSION_FLAGS_PRESENT,
        target_addr=RP2350_ABS_BLOCK_LOC,
        payload=bytes(payload),
        block_no=0,
        block_count=2,
        family_id=FAMILIES["absolute"],
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--family", choices=sorted(FAMILIES), default="rp2040")
    parser.add_argument("input")
    parser.add_argument("output")
    args = parser.parse_args()

    input_path = Path(args.input)
    output_path = Path(args.output)
    family_id = FAMILIES[args.family]
    data = input_path.read_bytes()
    block_count = math.ceil(len(data) / PAYLOAD_SIZE)

    with output_path.open("wb") as output:
        if args.family.startswith("rp2350-"):
            write_rp2350_abs_block(output)

        for block_no in range(block_count):
            chunk = data[block_no * PAYLOAD_SIZE:(block_no + 1) * PAYLOAD_SIZE]
            write_block(
                output,
                flags=FLAG_FAMILY_ID_PRESENT,
                target_addr=FLASH_BASE + block_no * PAYLOAD_SIZE,
                payload=chunk.ljust(PAYLOAD_SIZE, b"\x00"),
                block_no=block_no,
                block_count=block_count,
                family_id=family_id,
            )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
