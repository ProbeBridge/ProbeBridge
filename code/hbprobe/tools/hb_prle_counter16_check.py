#!/usr/bin/env python3
"""Validate a counter16 source from an HBView HB PRLE disk capture."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import hb_prle_spi4_check as prle  # Reuse the PRLE frame/block decoder.


def iter_words(path: Path, max_samples: int):
    frames = []
    for frame in prle.iter_prle_frames(path):
        frames.append((prle.frame_sequence(frame), frame))

    total = 0
    sample_rate = None
    for _, frame in sorted(frames, key=lambda item: item[0]):
        frame_rate, samples, _ = prle.decode_frame_samples(frame)
        if sample_rate is None:
            sample_rate = frame_rate
        elif sample_rate != frame_rate:
            raise ValueError(f"sample-rate changed {sample_rate} -> {frame_rate}")
        for value in samples:
            if total >= max_samples:
                return
            total += 1
            yield value & 0xFFFF


def validate_counter16(path: Path, max_samples: int, discard_samples: int,
                       max_repeat: int, bit_mask: int, max_errors: int):
    words_iter = iter_words(path, max_samples)
    prev = None
    total = 0
    checked = 0
    duplicate_count = 0
    jump_count = 0
    bad_count = 0
    repeat_count = 1
    transition_mask = 0
    preview = []
    errors = []

    for word in words_iter:
        word &= bit_mask
        if len(preview) < 16:
            preview.append(word)
        if total < discard_samples:
            total += 1
            prev = None
            repeat_count = 1
            continue
        if prev is not None:
            step = (word - prev) & bit_mask
            transition_mask |= (word ^ prev) & bit_mask
            checked += 1
            bad = False
            if step == 0:
                duplicate_count += 1
                repeat_count += 1
                bad = repeat_count > max_repeat
            elif step == 1:
                repeat_count = 1
            else:
                jump_count += 1
                repeat_count = 1
                bad = True
            if bad:
                bad_count += 1
                if len(errors) < max_errors:
                    errors.append({
                        "sample_index": total,
                        "prev": f"0x{prev:04x}",
                        "word": f"0x{word:04x}",
                        "step": int(step),
                        "repeat_count": repeat_count,
                    })
        prev = word
        total += 1

    width = bit_mask.bit_length()
    required_mask = ((1 << width) - 1) & bit_mask if checked >= (1 << min(width, 16)) else transition_mask
    missing_mask = required_mask & ~transition_mask
    return {
        "path": str(path),
        "max_samples": max_samples,
        "discard_samples": discard_samples,
        "max_repeat": max_repeat,
        "bit_mask": f"0x{bit_mask:04x}",
        "total_samples": total,
        "checked_samples": checked,
        "duplicate_count": duplicate_count,
        "jump_count": jump_count,
        "bad_count": bad_count,
        "transition_mask": f"0x{transition_mask:04x}",
        "missing_required_transition_mask": f"0x{missing_mask:04x}",
        "preview_hex": [f"0x{x:04x}" for x in preview],
        "errors": errors,
        "ok": checked > 0 and bad_count == 0 and missing_mask == 0,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", nargs="?",
                        default="/Users/franklong/.local/share/HBPN Studio/capture/hbpn_last.prle")
    parser.add_argument("--max-samples", type=int, default=2_000_000)
    parser.add_argument("--discard-samples", type=int, default=64)
    parser.add_argument("--max-repeat", type=int, default=4,
                        help="Allowed repeats; 20MHz counter sampled at 40MS/s normally repeats.")
    parser.add_argument("--bit-mask", default="0xffff")
    parser.add_argument("--max-errors", type=int, default=16)
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()

    result = validate_counter16(
        Path(args.path), args.max_samples, args.discard_samples,
        max(1, args.max_repeat), int(args.bit_mask, 0) & 0xFFFF,
        args.max_errors)
    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        print(
            f"file={result['path']} samples={result['total_samples']} "
            f"checked={result['checked_samples']} bad={result['bad_count']} "
            f"jumps={result['jump_count']} duplicates={result['duplicate_count']} "
            f"transition={result['transition_mask']} "
            f"missing={result['missing_required_transition_mask']} "
            f"ok={int(result['ok'])}")
        if result["errors"]:
            print("first_errors:")
            for error in result["errors"]:
                print(error)
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
