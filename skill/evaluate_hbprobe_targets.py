#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TARGETS = ROOT / "skill" / "hbprobe_benchmark_targets.json"
DEFAULT_RESULTS = ROOT / "skill" / "hbprobe_stress_results.json"
DEFAULT_OUTPUT = ROOT / "skill" / "hbprobe_target_eval.json"


def best_result(results: list[dict], direction: str) -> float | None:
    values = [
        item["mb_per_s"]
        for item in results
        if item.get("direction") == direction and item.get("returncode") == 0 and "mb_per_s" in item
    ]
    return max(values) if values else None


def status_for(value: float | None, minimum: float | None, stretch: float | None = None) -> str:
    if value is None:
        return "missing"
    if stretch is not None and value >= stretch:
        return "stretch_pass"
    if minimum is not None and value >= minimum:
        return "pass"
    return "fail"


def add_metric(metrics: list[dict], name: str, value: float | None,
               minimum: float | None, stretch: float | None = None,
               unit: str = "MB/s") -> None:
    metrics.append({
        "name": name,
        "unit": unit,
        "measured": value,
        "minimum": minimum,
        "stretch": stretch,
        "status": status_for(value, minimum, stretch),
    })


def evaluate(targets: dict, results: list[dict]) -> dict:
    metrics: list[dict] = []
    t = targets["targets"]

    add_metric(metrics, "cdc_acm_pc_to_device", None, t["cdc_acm"]["minimum_rx_mb_per_s"])
    add_metric(metrics, "cdc_acm_device_to_pc", None, t["cdc_acm"]["minimum_tx_mb_per_s"])

    dap = t["cmsis_dap_v2"]
    add_metric(metrics, "cmsis_dap_v2_pc_to_device",
               best_result(results, dap["directions"]["out"]), dap["minimum_out_mb_per_s"])
    add_metric(metrics, "cmsis_dap_v2_device_to_pc",
               best_result(results, dap["directions"]["in"]), dap["minimum_in_mb_per_s"])
    add_metric(metrics, "cmsis_dap_v2_debug_download_to_ram",
               None, dap["minimum_debug_download_mb_per_s"])
    add_metric(metrics, "cmsis_dap_v2_target_interface_clock",
               None, dap["minimum_target_interface_speed_mhz"], unit="MHz")

    swo = t["swo"]
    add_metric(metrics, "swo_sustained_usb_stream",
               None, swo["minimum_sustained_stream_mb_per_s"])
    add_metric(metrics, "swo_decoded_payload",
               None, swo["minimum_decoded_payload_mb_per_s"])

    bridge = t["hb_bridge"]
    add_metric(metrics, "hb_bridge_pc_to_device",
               best_result(results, bridge["directions"]["out"]),
               bridge["minimum_out_mb_per_s"], bridge["stretch_out_mb_per_s"])
    add_metric(metrics, "hb_bridge_device_to_pc",
               best_result(results, bridge["directions"]["in"]),
               bridge["minimum_in_mb_per_s"], bridge["stretch_in_mb_per_s"])

    la = t["logic_analyzer"]
    add_metric(metrics, "logic_analyzer_device_to_pc",
               best_result(results, la["directions"]["in"]),
               la["minimum_in_mb_per_s"], la["stretch_in_mb_per_s"])

    summary = {
        "pass": sum(1 for item in metrics if item["status"] in ("pass", "stretch_pass")),
        "fail": sum(1 for item in metrics if item["status"] == "fail"),
        "missing": sum(1 for item in metrics if item["status"] == "missing"),
        "stretch_pass": sum(1 for item in metrics if item["status"] == "stretch_pass"),
    }
    return {
        "default_units": targets["units"],
        "summary": summary,
        "metrics": metrics,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Evaluate HBProbe benchmark results against product targets.")
    parser.add_argument("--targets", default=str(DEFAULT_TARGETS))
    parser.add_argument("--results", default=str(DEFAULT_RESULTS))
    parser.add_argument("-o", "--output", default=str(DEFAULT_OUTPUT))
    args = parser.parse_args()

    targets = json.loads(Path(args.targets).read_text(encoding="utf-8"))
    results = json.loads(Path(args.results).read_text(encoding="utf-8"))
    report = evaluate(targets, results)

    for item in report["metrics"]:
        unit = item["unit"]
        measured = "missing" if item["measured"] is None else f"{item['measured']:.2f} {unit}"
        stretch = "" if item["stretch"] is None else f" stretch={item['stretch']} {unit}"
        print(
            f"{item['name']}: {item['status']} measured={measured} "
            f"minimum={item['minimum']} {unit}{stretch}"
        )
    print(f"summary: {report['summary']}")

    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"wrote {output}")
    return 1 if report["summary"]["fail"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
