#!/usr/bin/env python3
"""Run an HB LA product capture and ask HBView to open the result summary.

This is intentionally a control-plane wrapper. It passes file paths and small
JSON status to HBView; it does not stream waveform samples through JSON/RPC.
"""

import argparse
import json
import subprocess
import sys
from datetime import datetime
from pathlib import Path


REPO = Path(__file__).resolve().parents[1]
DEFAULT_HBVIEW_ROOT = Path("/Users/franklong/esp/HBView")


def run(cmd, *, check=True):
    print("+", " ".join(str(item) for item in cmd))
    result = subprocess.run(cmd, cwd=REPO)
    if check and result.returncode != 0:
        raise SystemExit(result.returncode)
    return result


def load_product_summary(path):
    data = json.loads(path.read_text(encoding="utf-8"))
    if isinstance(data, dict) and data.get("schema") == "hb_la_product_summary":
        return data
    nested = data.get("product_summary") if isinstance(data, dict) else None
    if isinstance(nested, dict):
        return nested
    return data


def artifact_from_summary(summary):
    artifacts = summary.get("artifacts") or {}
    for key in (
        "trigger_dsl_output",
        "dsl_output",
        "trigger_sr_output",
        "sr_output",
        "prle_output",
    ):
        value = artifacts.get(key)
        if value:
            return key, value
    outputs = ((summary.get("capture_config") or {}).get("outputs") or {})
    for key in ("trigger_dsl_output", "dsl_output", "trigger_sr_output", "sr_output", "prle_output"):
        value = outputs.get(key)
        if value:
            return key, value
    return None, None


def default_summary_path(sample_rate_hz, output_dir):
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    return output_dir / f"hb_agent_la_{int(sample_rate_hz) // 1000}k_{stamp}.json"


def build_capture_command(args, summary_path):
    bulk = Path(args.hbprobe_bulk)
    if not bulk.is_absolute():
        bulk = REPO / bulk

    cmd = [
        sys.executable,
        str(bulk),
        "la-product-capture",
        "--sample-rate",
        str(args.sample_rate_hz),
        "--seconds",
        str(args.seconds),
        "--active-channels",
        str(args.active_channels),
        "--product-storage-bytes",
        str(args.product_storage_bytes),
        "--summary-json",
        str(summary_path),
        "--hbview-output-dir",
        str(args.output_dir),
    ]
    if args.capture_name:
        cmd += ["--capture-name", args.capture_name]
    if args.target_bytes is not None:
        cmd += ["--target-bytes", str(args.target_bytes)]
    if args.rx_clock:
        cmd += ["--rx-clock", args.rx_clock]
    if args.rx_clk_gpio is not None:
        cmd += ["--rx-clk-gpio", str(args.rx_clk_gpio)]
    if args.rx_sample_edge:
        cmd += ["--rx-sample-edge", args.rx_sample_edge]
    if args.trigger:
        cmd += ["--trigger", args.trigger]
    if args.trigger_channel is not None:
        cmd += ["--trigger-channel", str(args.trigger_channel)]
    if args.edge:
        cmd += ["--edge", args.edge]
    if args.pre_samples is not None:
        cmd += ["--pre-samples", str(args.pre_samples)]
    if args.post_samples is not None:
        cmd += ["--post-samples", str(args.post_samples)]
    if args.pair_policy:
        cmd += ["--pair-policy", args.pair_policy]
    if args.raw_pairs:
        cmd += ["--raw-pairs", args.raw_pairs]
    if args.timeout_ms is not None:
        cmd += ["--timeout-ms", str(args.timeout_ms)]
    if args.quiet:
        cmd.append("--quiet")
    cmd += args.extra_args
    return cmd


def open_in_hbview(args, summary_path):
    client = Path(args.hbview_root) / "tools" / "hbview_rpc.py"
    cmd = [sys.executable, str(client), "open-summary", str(summary_path)]
    return run(cmd, check=False)


def main():
    parser = argparse.ArgumentParser(
        description="Agent-friendly wrapper: run la-product-capture and open it in HBView"
    )
    parser.add_argument("--hbprobe-bulk", default="code/hbprobe/tools/hbprobe_bulk.py")
    parser.add_argument("--hbview-root", default=str(DEFAULT_HBVIEW_ROOT))
    parser.add_argument("--sample-rate", "--sample-rate-hz", dest="sample_rate_hz",
                        type=int, default=40000000)
    parser.add_argument("--seconds", type=float, default=0.1)
    parser.add_argument("--active-channels", type=int, default=16)
    parser.add_argument("--target-bytes", type=lambda value: int(value, 0))
    parser.add_argument("--product-storage-bytes", type=lambda value: int(value, 0),
                        default=30 * 1024 * 1024)
    parser.add_argument("--output-dir", type=Path, default=Path("capture"))
    parser.add_argument("--summary-json", type=Path)
    parser.add_argument("--capture-name")
    parser.add_argument("--rx-clock", choices=("internal", "external"))
    parser.add_argument("--rx-clk-gpio", type=int)
    parser.add_argument("--rx-sample-edge", choices=("pos", "neg"))
    parser.add_argument("--trigger", choices=("none", "pc", "gpio"))
    parser.add_argument("--trigger-channel", type=int)
    parser.add_argument("--edge", choices=("rising", "falling", "either"))
    parser.add_argument("--pre-samples", type=int)
    parser.add_argument("--post-samples", type=int)
    parser.add_argument("--pair-policy")
    parser.add_argument("--raw-pairs")
    parser.add_argument("--timeout-ms", type=int, default=10000)
    parser.add_argument("--quiet", action="store_true")
    parser.add_argument("--skip-hbview-open", action="store_true")
    parser.add_argument("--allow-open-fail", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("extra_args", nargs=argparse.REMAINDER,
                        help="extra arguments passed to hbprobe_bulk.py after --")
    args = parser.parse_args()
    if args.extra_args and args.extra_args[0] == "--":
        args.extra_args = args.extra_args[1:]

    output_dir = args.output_dir
    if not output_dir.is_absolute():
        output_dir = REPO / output_dir
    output_dir.mkdir(parents=True, exist_ok=True)

    summary_path = args.summary_json or default_summary_path(args.sample_rate_hz, output_dir)
    if not summary_path.is_absolute():
        summary_path = REPO / summary_path
    summary_path.parent.mkdir(parents=True, exist_ok=True)

    capture_cmd = build_capture_command(args, summary_path)
    if args.dry_run:
        print("capture-command:", " ".join(str(item) for item in capture_cmd))
        if not args.skip_hbview_open:
            print("hbview-open-command:",
                  " ".join([sys.executable, str(Path(args.hbview_root) / "tools" / "hbview_rpc.py"),
                             "open-summary", str(summary_path)]))
        return 0

    run(capture_cmd)

    summary = load_product_summary(summary_path)
    artifact_key, artifact_path = artifact_from_summary(summary)
    print(
        "hbview-agent-result:",
        f"summary={summary_path}",
        f"class={summary.get('result_class')}",
        f"mode={summary.get('selected_mode')}",
        f"action={summary.get('recommended_action')}",
        f"artifact={artifact_key}:{artifact_path}" if artifact_key else "artifact=none",
    )

    if args.skip_hbview_open:
        return 0
    result = open_in_hbview(args, summary_path)
    if result.returncode != 0 and not args.allow_open_fail:
        print("hbview-open-failed: capture completed, but HBView did not open the summary",
              file=sys.stderr)
        return result.returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
