#!/usr/bin/env python3
"""Combine worldserver tick/model log metrics with the macOS CPU/RSS CSV."""
from __future__ import annotations

import argparse
import csv
import json
import re
import statistics
import sys
from pathlib import Path


TICK_RE = re.compile(
    r"World tick latency \(last (?P<samples>\d+) samples, overwritten=(?P<overwritten>\d+)\): "
    r"min=(?P<min>\d+)us p50=(?P<p50>\d+)us "
    r"p95=(?P<p95>\d+)us p99=(?P<p99>\d+)us max=(?P<max>\d+)us"
)
MODEL_RE = re.compile(r"HumanLike model metrics: (?P<body>.*)")
KV_RE = re.compile(r"([a-z_]+)=([0-9]+)")


def parse_log(text: str) -> dict:
    ticks = []
    model_windows = []
    for line in text.splitlines():
        tick_match = TICK_RE.search(line)
        if tick_match:
            ticks.append({key: int(value) for key, value in tick_match.groupdict().items()})
        model_match = MODEL_RE.search(line)
        if model_match:
            model_windows.append({
                key: int(value) for key, value in KV_RE.findall(model_match.group("body"))
            })
    return {"tick_windows": ticks, "model_windows": model_windows}


def parse_resource_csv(path: Path) -> dict:
    cpus: list[float] = []
    rss_values: list[float] = []
    with path.open(newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream)
        required = {"elapsed_s", "cpu_pct", "rss_mb"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise ValueError("resource CSV must contain elapsed_s,cpu_pct,rss_mb")
        for row in reader:
            cpu = float(row["cpu_pct"])
            rss = float(row["rss_mb"])
            if cpu < 0 or rss < 0:
                raise ValueError("resource CSV contains negative CPU/RSS")
            cpus.append(cpu)
            rss_values.append(rss)
    if not cpus:
        raise ValueError("resource CSV contains no samples")

    def pct(values: list[float], percent: int) -> float:
        ordered = sorted(values)
        rank = max(1, (len(ordered) * percent + 99) // 100)
        return ordered[min(len(ordered), rank) - 1]

    return {
        "samples": len(cpus),
        "cpu_avg_pct": statistics.fmean(cpus),
        "cpu_p95_pct": pct(cpus, 95),
        "cpu_max_pct": max(cpus),
        "rss_avg_mb": statistics.fmean(rss_values),
        "rss_p95_mb": pct(rss_values, 95),
        "rss_max_mb": max(rss_values),
    }


def build_report(log_text: str, resource_summary: dict, bots: int, phase: str) -> dict:
    if bots < 0:
        raise ValueError("Bot count cannot be negative")
    parsed = parse_log(log_text)
    tick_windows = parsed["tick_windows"]
    model_windows = parsed["model_windows"]
    latest_model = model_windows[-1] if model_windows else {}
    latest_tick = tick_windows[-1] if tick_windows else {}
    return {
        "phase": phase,
        "online_bots": bots,
        "resource": resource_summary,
        "tick_windows": tick_windows,
        "latest_tick": latest_tick,
        "model_windows": model_windows,
        "latest_model": latest_model,
        "checks": {
            "tick_metrics_present": bool(tick_windows),
            "model_metrics_present": bool(model_windows),
            "tick_p95_below_50ms": latest_tick.get("p95", 10**18) < 50000,
            "tick_p99_below_100ms": latest_tick.get("p99", 10**18) < 100000,
            "handler_exceptions_zero": latest_model.get("handler_exceptions", 0) == 0,
            "provider_failures_zero": latest_model.get("failures", 0) == 0,
            "request_queue_empty": latest_model.get("queue_depth", 0) == 0,
            "advisory_inbox_empty": latest_model.get("advisory_depth", 0) == 0,
            "result_mailbox_drops_zero": latest_model.get("result_mailbox_dropped", 0) == 0,
            "advisory_drops_zero": latest_model.get("advisory_dropped_full", 0) == 0 and
                latest_model.get("advisory_expired", 0) == 0 and
                latest_model.get("advisory_rejected", 0) == 0,
        },
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, required=True, help="worldserver log file")
    parser.add_argument("--resources", type=Path, required=True, help="resource CSV from capture_worldserver_resources.py")
    parser.add_argument("--bots", type=int, required=True, help="actual online Bot count during the sample")
    parser.add_argument("--phase", required=True, help="e.g. A1-no-model, A2-model, A3-social")
    parser.add_argument("--output", type=Path, default=Path("worldserver-load-report.json"))
    args = parser.parse_args()
    try:
        log_text = args.log.read_text(encoding="utf-8", errors="replace")
        resources = parse_resource_csv(args.resources)
        report = build_report(log_text, resources, args.bots, args.phase)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"LOAD_REPORT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("LOAD_REPORT=CREATED")
    print(f"output={args.output}")
    print(f"online_bots={args.bots}")
    print(f"tick_windows={len(report['tick_windows'])}")
    print(f"model_windows={len(report['model_windows'])}")
    for key, value in report["resource"].items():
        print(f"{key}={value:.2f}" if isinstance(value, float) else f"{key}={value}")
    for key, value in report["checks"].items():
        print(f"{key}={'PASS' if value else 'FAIL'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
