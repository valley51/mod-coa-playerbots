#!/usr/bin/env python3
"""Combine worldserver tick/model log metrics with the macOS CPU/RSS CSV."""
from __future__ import annotations

import argparse
import csv
import json
import math
import re
import statistics
import sys
from pathlib import Path


TICK_RE = re.compile(
    r"Bot WorldScript update latency \(last (?P<samples>\d+) samples, overwritten=(?P<overwritten>\d+)\): "
    r"min=(?P<min>\d+)us p50=(?P<p50>\d+)us "
    r"p95=(?P<p95>\d+)us p99=(?P<p99>\d+)us max=(?P<max>\d+)us"
    r"(?: online_bots=(?P<online_bots>\d+))?"
)
MODEL_RE = re.compile(r"HumanLike model metrics: (?P<body>.*)")
KV_RE = re.compile(r"([a-z0-9_]+)=([0-9]+)")


def parse_log(text: str) -> dict:
    ticks = []
    model_windows = []
    for line in text.splitlines():
        tick_match = TICK_RE.search(line)
        if tick_match:
            ticks.append({
                key: int(value) for key, value in tick_match.groupdict().items()
                if value is not None
            })
        model_match = MODEL_RE.search(line)
        if model_match:
            model_windows.append({
                key: int(value) for key, value in KV_RE.findall(model_match.group("body"))
            })
    return {"tick_windows": ticks, "model_windows": model_windows}


def parse_resource_csv(path: Path) -> dict:
    cpus: list[float] = []
    host_cpus: list[float] = []
    rss_values: list[float] = []
    cgroup_current: list[float] = []
    cgroup_limits: list[float] = []
    with path.open(newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream)
        required = {"elapsed_s", "cpu_pct", "rss_mb"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise ValueError("resource CSV must contain elapsed_s,cpu_pct,rss_mb")
        for row in reader:
            cpu = float(row["cpu_pct"])
            rss = float(row["rss_mb"])
            if not math.isfinite(cpu) or not math.isfinite(rss) or cpu < 0 or rss < 0:
                raise ValueError("resource CSV contains invalid CPU/RSS values")
            cpus.append(cpu)
            rss_values.append(rss)
            for column, target in (
                ("cpu_host_pct", host_cpus),
                ("cgroup_memory_current_mb", cgroup_current),
                ("cgroup_memory_limit_mb", cgroup_limits),
            ):
                raw = row.get(column, "")
                if raw not in (None, ""):
                    value = float(raw)
                    if not math.isfinite(value) or value < 0:
                        raise ValueError(f"resource CSV contains invalid {column} values")
                    target.append(value)
    if not cpus:
        raise ValueError("resource CSV contains no samples")

    def pct(values: list[float], percent: int) -> float:
        ordered = sorted(values)
        rank = max(1, (len(ordered) * percent + 99) // 100)
        return ordered[min(len(ordered), rank) - 1]

    summary = {
        "samples": len(cpus),
        "cpu_avg_pct": statistics.fmean(cpus),
        "cpu_p95_pct": pct(cpus, 95),
        "cpu_max_pct": max(cpus),
        "rss_avg_mb": statistics.fmean(rss_values),
        "rss_p95_mb": pct(rss_values, 95),
        "rss_max_mb": max(rss_values),
    }
    if host_cpus:
        summary["cpu_host_avg_pct"] = statistics.fmean(host_cpus)
        summary["cpu_host_p95_pct"] = pct(host_cpus, 95)
        summary["cpu_host_max_pct"] = max(host_cpus)
    if cgroup_current:
        summary["cgroup_memory_current_p95_mb"] = pct(cgroup_current, 95)
        summary["cgroup_memory_current_max_mb"] = max(cgroup_current)
    if cgroup_limits:
        summary["cgroup_memory_limit_max_mb"] = max(cgroup_limits)
    return summary

def build_report(log_text: str, resource_summary: dict, bots: int, phase: str) -> dict:
    if bots < 0:
        raise ValueError("Bot count cannot be negative")
    parsed = parse_log(log_text)
    tick_windows = parsed["tick_windows"]
    model_windows = parsed["model_windows"]
    latest_model = model_windows[-1] if model_windows else {}
    latest_tick = tick_windows[-1] if tick_windows else {}
    observed_bot_counts = [item["online_bots"] for item in tick_windows if "online_bots" in item]
    bot_count_windows_complete = bool(tick_windows) and len(observed_bot_counts) == len(tick_windows)
    bot_count_consistent = bot_count_windows_complete and len(set(observed_bot_counts)) == 1
    bot_count_matches_argument = bot_count_consistent and observed_bot_counts[0] == bots
    worst_tick_p95 = max((item["p95"] for item in tick_windows), default=10**18)
    worst_tick_p99 = max((item["p99"] for item in tick_windows), default=10**18)
    max_tick_overwritten = max((item["overwritten"] for item in tick_windows), default=0)
    max_queue_depth = max((item.get("queue_max_depth", item.get("queue_depth", 0)) for item in model_windows), default=0)
    queue_capacity = max((item.get("queue_capacity", 0) for item in model_windows), default=0)
    cumulative_queue_rejections = max((item.get("rejected_full", 0) for item in model_windows), default=0)
    cumulative_queue_expired = max((item.get("expired", 0) for item in model_windows), default=0)
    max_advisory_depth = max((item.get("advisory_depth", 0) for item in model_windows), default=0)
    cumulative_model_failures = max((item.get("failures", 0) for item in model_windows), default=0)
    cumulative_handler_exceptions = max((item.get("handler_exceptions", 0) for item in model_windows), default=0)
    cumulative_provider_exceptions = max((item.get("provider_exceptions", 0) for item in model_windows), default=0)
    cumulative_result_drops = max((item.get("result_mailbox_dropped", 0) for item in model_windows), default=0)
    cumulative_advisory_drops = max((item.get("advisory_dropped_full", 0) + item.get("advisory_expired", 0) + item.get("advisory_rejected", 0) for item in model_windows), default=0)
    phase_uses_model = phase.lower() not in {"a1-no-model", "baseline-no-model", "no-model"}
    return {
        "phase": phase,
        "online_bots": bots,
        "online_bots_observed": observed_bot_counts,
        "bot_count_source": "worldserver BotMgr::GetOnlineBotCount() diagnostics",
        "resource": resource_summary,
        "tick_windows": tick_windows,
        "latest_tick": latest_tick,
        "tick_summary": {"windows": len(tick_windows), "worst_p95_us": worst_tick_p95, "worst_p99_us": worst_tick_p99, "overwritten_samples_total": sum(item["overwritten"] for item in tick_windows)},
        "model_windows": model_windows,
        "model_summary": {
            "windows": len(model_windows),
            "provider_failures": cumulative_model_failures,
            "handler_exceptions": cumulative_handler_exceptions,
            "provider_exceptions": cumulative_provider_exceptions,
            "max_request_queue_depth": max_queue_depth,
            "request_queue_capacity": queue_capacity,
            "request_queue_utilization_pct": (
                round(max_queue_depth * 100.0 / queue_capacity, 2) if queue_capacity else None
            ),
            "request_queue_rejections": cumulative_queue_rejections,
            "request_queue_expired": cumulative_queue_expired,
            "max_advisory_inbox_depth": max_advisory_depth,
            "result_mailbox_drops": cumulative_result_drops,
            "advisory_drops": cumulative_advisory_drops,
            "queue_wait_samples": max((item.get("queue_wait_samples", 0) for item in model_windows), default=0),
            "queue_wait_overwritten": max((item.get("queue_wait_overwritten", 0) for item in model_windows), default=0),
            "queue_wait_p50_us": max((item.get("queue_wait_p50_us", 0) for item in model_windows), default=0),
            "queue_wait_p95_us": max((item.get("queue_wait_p95_us", 0) for item in model_windows), default=0),
            "queue_wait_p99_us": max((item.get("queue_wait_p99_us", 0) for item in model_windows), default=0),
            "provider_latency_samples": max((item.get("provider_latency_samples", 0) for item in model_windows), default=0),
            "provider_latency_overwritten": max((item.get("provider_latency_overwritten", 0) for item in model_windows), default=0),
            "provider_latency_p50_us": max((item.get("provider_latency_p50_us", 0) for item in model_windows), default=0),
            "provider_latency_p95_us": max((item.get("provider_latency_p95_us", 0) for item in model_windows), default=0),
            "provider_latency_p99_us": max((item.get("provider_latency_p99_us", 0) for item in model_windows), default=0),
            "end_to_end_samples": max((item.get("end_to_end_samples", 0) for item in model_windows), default=0),
            "end_to_end_overwritten": max((item.get("end_to_end_overwritten", 0) for item in model_windows), default=0),
            "end_to_end_p50_us": max((item.get("end_to_end_p50_us", 0) for item in model_windows), default=0),
            "end_to_end_p95_us": max((item.get("end_to_end_p95_us", 0) for item in model_windows), default=0),
            "end_to_end_p99_us": max((item.get("end_to_end_p99_us", 0) for item in model_windows), default=0),
        },
        "latest_model": latest_model,
        "checks": {
            "tick_metrics_present": bool(tick_windows),
            "bot_count_metrics_present": bot_count_windows_complete,
            "bot_count_consistent_across_windows": bot_count_consistent,
            "bot_count_matches_operator_argument": bot_count_matches_argument,
            "model_metrics_present": bool(model_windows),
            "model_metrics_required": phase_uses_model,
            "provider_latency_metrics_present": (not phase_uses_model) or any(
                item.get("provider_latency_samples", 0) > 0 for item in model_windows
            ),
            "model_runtime_phase_configuration_valid": bool(model_windows) if phase_uses_model else not bool(model_windows),
            "tick_p95_below_50ms": worst_tick_p95 < 50000,
            "tick_p99_below_100ms": worst_tick_p99 < 100000,
            "tick_sample_overwrites_zero": max_tick_overwritten == 0,
            "handler_exceptions_zero": (not phase_uses_model) or (bool(model_windows) and cumulative_handler_exceptions == 0),
            "provider_exceptions_zero": (not phase_uses_model) or (bool(model_windows) and cumulative_provider_exceptions == 0),
            "provider_failures_zero": (not phase_uses_model) or (bool(model_windows) and cumulative_model_failures == 0),
            "request_queue_empty_at_last_sample": (not phase_uses_model) or (bool(model_windows) and latest_model.get("queue_depth", 0) == 0),
            "request_queue_never_exceeded_capacity": (not phase_uses_model) or (queue_capacity > 0 and max_queue_depth <= queue_capacity),
            "request_queue_rejections_zero": (not phase_uses_model) or (bool(model_windows) and cumulative_queue_rejections == 0),
            "request_queue_expired_zero": (not phase_uses_model) or (bool(model_windows) and cumulative_queue_expired == 0),
            "advisory_inbox_empty_at_last_sample": (not phase_uses_model) or (bool(model_windows) and latest_model.get("advisory_depth", 0) == 0),
            "result_mailbox_drops_zero": (not phase_uses_model) or (bool(model_windows) and cumulative_result_drops == 0),
            "advisory_drops_zero": (not phase_uses_model) or (bool(model_windows) and cumulative_advisory_drops == 0),
        },
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, required=True, help="worldserver log file")
    parser.add_argument("--resources", type=Path, required=True, help="resource CSV from capture_worldserver_resources.py")
    parser.add_argument("--bots", type=int, required=True, help="actual online Bot count during the sample")
    parser.add_argument("--phase", required=True, help="e.g. L4-1000 (A1/A2/A3 and L3-250/L3-500 remain legacy diagnostic phases)")
    parser.add_argument("--baseline-report", type=Path, help="optional A1 report JSON for same-host comparison")
    parser.add_argument("--output", type=Path, default=Path("worldserver-load-report.json"))
    args = parser.parse_args()
    try:
        log_text = args.log.read_text(encoding="utf-8", errors="replace")
        resources = parse_resource_csv(args.resources)
        report = build_report(log_text, resources, args.bots, args.phase)
        if args.baseline_report:
            baseline = json.loads(args.baseline_report.read_text(encoding="utf-8"))
            baseline_p95 = baseline.get("tick_summary", {}).get("worst_p95_us")
            current_p95 = report.get("tick_summary", {}).get("worst_p95_us")
            regression = ((current_p95 / baseline_p95) - 1.0) * 100.0 if isinstance(baseline_p95, (int, float)) and baseline_p95 > 0 else None
            report["baseline_comparison"] = {"phase": baseline.get("phase"), "tick_p95_regression_pct": regression, "cpu_p95_delta_pct_points": resources.get("cpu_p95_pct", 0) - baseline.get("resource", {}).get("cpu_p95_pct", 0), "rss_p95_delta_mb": resources.get("rss_p95_mb", 0) - baseline.get("resource", {}).get("rss_p95_mb", 0)}
            report["checks"]["tick_p95_regression_below_20pct"] = regression is not None and regression <= 20.0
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
        if isinstance(value, bool):
            print(f"{key}={'PASS' if value else 'FAIL'}")
        else:
            print(f"{key}={value}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
