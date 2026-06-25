#!/usr/bin/env python3
import argparse
import struct
import sys


def xorshift32_next(state: int) -> int:
    state &= 0xFFFFFFFF
    if state == 0:
        state = 1
    state ^= (state << 13) & 0xFFFFFFFF
    state ^= (state >> 17) & 0xFFFFFFFF
    state ^= (state << 5) & 0xFFFFFFFF
    return state & 0xFFFFFFFF


def generate(mode: str, count: int, seed: int, start: int):
    rng = seed & 0xFFFFFFFF
    counter = start & 0xFFFF
    for _ in range(count):
        if mode == "random":
            rng = xorshift32_next(rng)
            yield rng & 0xFFFF
        else:
            yield counter
            counter = (counter + 1) & 0xFFFF


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Generate expected RP2350 parallel TX words.")
    parser.add_argument("--mode", choices=("counter", "random"), default="random")
    parser.add_argument("--seed", type=lambda x: int(x, 0), default=1)
    parser.add_argument("--start", type=lambda x: int(x, 0), default=0)
    parser.add_argument("--count", type=int, required=True)
    parser.add_argument("--format", choices=("hex", "csv", "bin"), default="hex")
    parser.add_argument("--output", default="-")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    words = list(generate(args.mode, args.count, args.seed, args.start))

    if args.format == "bin":
        data = b"".join(struct.pack("<H", word) for word in words)
        if args.output == "-":
            sys.stdout.buffer.write(data)
        else:
            with open(args.output, "wb") as f:
                f.write(data)
        return 0

    if args.format == "csv":
        text = "\n".join(f"{i},{word}" for i, word in enumerate(words)) + "\n"
    else:
        text = "\n".join(f"0x{word:04x}" for word in words) + "\n"

    if args.output == "-":
        sys.stdout.write(text)
    else:
        with open(args.output, "w", encoding="utf-8") as f:
            f.write(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
