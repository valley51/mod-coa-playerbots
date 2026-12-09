#!/usr/bin/env python3
"""Run one controlled Linux load-observation phase and emit JSON + Markdown.

This tool does not create Bots or generate traffic. It validates the selected
phase configuration, snapshots the existing worldserver log, samples process
resources, then analyzes only the log bytes appended during that capture.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.capture_worldserver_resources_linux import capture
from tools.linux_load_preflight import run_preflight
from tools.analyze_worldserver_load import build_report, parse_resource_csv


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def render_markdown(report: dict) -> str:
    checks = report["checks"]
    lines = [
        f"# Worldserver load report — {report['phase']}",
        "",
        f"- Acceptance: **{'PASS' if report['acceptance_pass'] else 'FAIL'}**",
        f"- Bot count: {report['online_bots']} (operator argument; server-observed: {report.get('online_bots_observed', [])})",
        f"- Bot count source: {report.get('bot_count_source', 'unverified')}",
        f"- Commit: `{report.get('commit_sha') or 'not supplied'}`",
        f"- CoA core commit: `{report.get('core_sha') or 'not supplied'}`",
        f"- Host: {report['host'].get('cpu_model', 'unknown')} / "
        f"{report['host'].get('logical_cpus', 'unknown')} logical CPUs",
        f"- Kernel: {report['host'].get('kernel', platform.release())}",
        "",
        "## Resource metrics",
        "",
        "| Metric | Value |",
        "|---|---:|",
    ]
    for key, value in report["resource"].items():
        lines.append(f"| {key} | {value} |")
    lines += [
        "",
        "## WorldScript metrics",
        "",
        f"- Windows: {report['tick_summary']['windows']}",
        f"- Worst P95: {report['tick_summary']['worst_p95_us']} µs",
        f"- Worst P99: {report['tick_summary']['worst_p99_us']} µs",
        f"- Overwritten samples: {report['tick_summary']['overwritten_samples_total']}",
        "",
        "## Model metrics",
        "",
        f"- Windows: {report['model_summary']['windows']}",
        f"- Provider failures: {report['model_summary']['provider_failures']}",
        f"- Handler exceptions: {report['model_summary']['handler_exceptions']}",
        f"- Provider exceptions: {report['model_summary']['provider_exceptions']}",
        f"- Max request queue depth: {report['model_summary']['max_request_queue_depth']}/{report['model_summary']['request_queue_capacity']} "
        f"({report['model_summary']['request_queue_utilization_pct']}% peak utilization)",
        f"- Request queue full rejections: {report['model_summary']['request_queue_rejections']}",
        f"- Request queue expired requests: {report['model_summary']['request_queue_expired']}",
        f"- Max advisory inbox depth: {report['model_summary']['max_advisory_inbox_depth']}",
        f"- Result mailbox drops: {report['model_summary']['result_mailbox_drops']}",
        f"- Advisory drops: {report['model_summary']['advisory_drops']}",
        f"- Queue wait overwritten samples: {report['model_summary']['queue_wait_overwritten']}",
        f"- Queue wait P50/P95/P99: {report['model_summary']['queue_wait_p50_us']}/"
        f"{report['model_summary']['queue_wait_p95_us']}/{report['model_summary']['queue_wait_p99_us']} µs",
        f"- Provider latency overwritten samples: {report['model_summary']['provider_latency_overwritten']}",
        f"- Provider latency P50/P95/P99: {report['model_summary']['provider_latency_p50_us']}/"
        f"{report['model_summary']['provider_latency_p95_us']}/{report['model_summary']['provider_latency_p99_us']} µs",
        f"- End-to-end overwritten samples: {report['model_summary']['end_to_end_overwritten']}",
        f"- End-to-end P50/P95/P99: {report['model_summary']['end_to_end_p50_us']}/"
        f"{report['model_summary']['end_to_end_p95_us']}/{report['model_summary']['end_to_end_p99_us']} µs",
        "",
    ]
    if "scale_comparison" in report:
        scale = report["scale_comparison"]
        lines += [
            "## L3 scale comparison",
            "",
            f"- Bot population: {scale['from_bots']} → {scale['to_bots']}",
            f"- WorldScript P95 change: {scale['tick_p95_change_pct']}%",
            f"- CPU P95 delta: {scale['cpu_p95_delta_pct_points']} percentage points",
            f"- RSS P95 delta: {scale['rss_p95_delta_mb']} MB",
            f"- Provider latency P95 delta: {scale['provider_latency_p95_delta_us']} µs",
            "",
        ]
    lines += [
        "## Acceptance checks",
        "",
        "| Check | Result |",
        "|---|---|",
    ]
    for key, value in checks.items():
        if report["phase"] == "A1-no-model" and key in {"model_metrics_present", "model_metrics_required"}:
            rendered = "N/A (expected for A1)"
        else:
            rendered = "PASS" if value else "FAIL"
        lines.append(f"| {key} | {rendered} |")
    lines += [
        "",
        "## Evidence",
        "",
        f"- Resource CSV: `{report['artifacts']['resources']}`",
        f"- Worldserver log slice: `{report['artifacts']['log_slice']}`",
        f"- Preflight: `{report['artifacts']['preflight']}`",
        "",
        "This report is based on one Linux observation phase. It does not establish capacity beyond the measured Bot count.",
        "",
    ]
    return "\n".join(lines)


def run_phase(*, pid: int, log_path: Path, config_path: Path, phase: str,
              bots: int, duration: int, interval: float, output_dir: Path,
              ollama_url: str | None, baseline_report: Path | None,
              commit_sha: str | None, core_sha: str | None) -> dict:
    if not sys.platform.startswith("linux"):
        raise RuntimeError("live load phases are Linux-only; no Mac/Windows sampling is permitted")
    if bots < 1:
        raise ValueError("Bot count must be at least 1")
    expected_bots = {"L3-250": 250, "L3-500": 500, "L4-1000": 1000}.get(phase)
    if expected_bots is not None and bots != expected_bots:
        raise ValueError(f"{phase} requires exactly {expected_bots} online Bots; got {bots}")
    if phase.startswith(("L3-", "L4-")) and (not commit_sha or not core_sha):
        raise ValueError("capacity phases require explicit module --commit-sha and CoA --core-sha")
    if phase == "L4-1000" and duration < 1800:
        raise ValueError("L4-1000 requires at least 1800 seconds of steady-state capture")
    if phase == "A1-no-model" and baseline_report is not None:
        raise ValueError("A1 must not use a baseline report")
    if phase in {"A2-model", "A3-social"} and baseline_report is None:
        raise ValueError("A2/A3 require the same-host A1 --baseline-report")
    if phase == "L3-250" and baseline_report is not None:
        raise ValueError("L3-250 is the first capacity stage and must not use a baseline report")
    if phase == "L3-500" and baseline_report is None:
        raise ValueError("L3-500 requires a L3-250 baseline report")
    if phase == "L4-1000" and baseline_report is not None:
        raise ValueError("L4-1000 is the direct 1,000-Bot capacity test and does not use L3 baselines")

    output_dir.mkdir(parents=True, exist_ok=True)
    preflight_path = output_dir / f"{phase}-preflight.json"
    resource_path = output_dir / f"{phase}-resources.csv"
    log_slice_path = output_dir / f"{phase}-worldserver.log"
    report_path = output_dir / f"{phase}-report.json"
    markdown_path = output_dir / f"{phase}-report.md"

    preflight = run_preflight(pid, log_path, config_path, phase, ollama_url)
    preflight_path.write_text(json.dumps(preflight, indent=2) + "\n", encoding="utf-8")

    # Keep the original inode open, so a log rotation during sampling does not
    # silently redirect the evidence window to a different file.
    with log_path.open("rb") as log_stream:
        log_stream.seek(0, os.SEEK_END)
        initial_offset = log_stream.tell()
        capture_summary = capture(pid, duration, interval, resource_path)
        log_stream.seek(initial_offset)
        appended_log = log_stream.read()
    log_text = appended_log.decode("utf-8", errors="replace")
    log_slice_path.write_text(log_text, encoding="utf-8")

    resources = parse_resource_csv(resource_path)
    report = build_report(log_text, resources, bots, phase)
    report["host"] = preflight["host"]
    report["platform"] = preflight["platform"]
    report["bot_count_operator_argument"] = bots
    report["phase_config"] = preflight["phase_config"]
    report["ollama"] = preflight["ollama"]
    report["commit_sha"] = commit_sha
    report["core_sha"] = core_sha
    report["config_sha256"] = sha256_file(config_path)
    report["capture"] = {
        "duration_requested_s": duration,
        "duration_observed_s": capture_summary["duration_s"],
        "samples": capture_summary["samples"],
        "interval_s": interval,
        "live_load_started_by_tool": False,
    }
    report["artifacts"] = {
        "resources": str(resource_path),
        "log_slice": str(log_slice_path),
        "preflight": str(preflight_path),
    }

    minimum_windows = 20 if phase == "L4-1000" else (5 if phase.startswith("L3-") else 3)
    report["checks"]["minimum_tick_windows_present"] = len(report["tick_windows"]) >= minimum_windows
    report["checks"]["minimum_model_windows_present"] = (
        phase == "A1-no-model" or len(report["model_windows"]) >= minimum_windows
    )
    report["checks"]["minimum_model_latency_samples"] = (
        phase == "A1-no-model" or report["model_summary"]["provider_latency_samples"] >= 1
    )
    if phase in {"A1-no-model", "L3-250", "L4-1000"}:
        report["checks"]["baseline_comparison_valid"] = True
    else:
        baseline = json.loads(baseline_report.read_text(encoding="utf-8"))
        expected_baseline_phase = "A1-no-model" if phase in {"A2-model", "A3-social"} else "L3-250"
        if baseline.get("phase") != expected_baseline_phase:
            raise ValueError(f"{phase} requires a {expected_baseline_phase} baseline report")
        if phase == "L3-500" and baseline.get("acceptance_pass") is not True:
            raise ValueError("L3-500 requires a passing L3-250 baseline report")
        expected_baseline_bots = 250 if phase == "L3-500" else bots
        if baseline.get("online_bots") != expected_baseline_bots:
            raise ValueError("baseline Bot count must match current phase Bot count and required preceding stage")
        baseline_host = baseline.get("host", {})
        current_host = preflight["host"]
        host_identity_fields = ("cpu_model", "logical_cpus", "kernel", "memory_total_bytes")
        if any(baseline_host.get(key) != current_host.get(key) for key in host_identity_fields):
            raise ValueError("baseline host identity (CPU/kernel/RAM) does not match")
        if phase == "L3-500":
            if baseline.get("commit_sha") != commit_sha or baseline.get("core_sha") != core_sha:
                raise ValueError("L3-500 must use the same module and CoA core SHAs as L3-250")
            if baseline.get("config_sha256") != report.get("config_sha256"):
                raise ValueError("L3-500 must use the same worldserver config as L3-250")
            previous_config = baseline.get("phase_config", {})
            current_config = preflight.get("phase_config", {})
            for key in ("model_name", "workers", "endpoint"):
                if previous_config.get(key) != current_config.get(key):
                    raise ValueError(f"L3-500 must retain L3-250 model setting {key}")
        baseline_p95 = baseline.get("tick_summary", {}).get("worst_p95_us")
        current_p95 = report["tick_summary"]["worst_p95_us"]
        regression = round(((current_p95 / baseline_p95) - 1.0) * 100.0, 2) if isinstance(baseline_p95, (int, float)) and baseline_p95 > 0 else None
        report["baseline_comparison"] = {
            "phase": baseline.get("phase"),
            "tick_p95_regression_pct": regression,
            "cpu_p95_delta_pct_points": resources.get("cpu_p95_pct", 0) - baseline.get("resource", {}).get("cpu_p95_pct", 0),
            "rss_p95_delta_mb": resources.get("rss_p95_mb", 0) - baseline.get("resource", {}).get("rss_p95_mb", 0),
        }
        if phase in {"A2-model", "A3-social"}:
            report["checks"]["tick_p95_regression_below_20pct"] = regression is not None and regression <= 20.0
        else:
            report["scale_comparison"] = {
                "from_bots": 250,
                "to_bots": 500,
                "tick_p95_change_pct": regression,
                "cpu_p95_delta_pct_points": report["baseline_comparison"]["cpu_p95_delta_pct_points"],
                "rss_p95_delta_mb": report["baseline_comparison"]["rss_p95_delta_mb"],
                "provider_latency_p95_delta_us": (
                    report["model_summary"]["provider_latency_p95_us"]
                    - baseline.get("model_summary", {}).get("provider_latency_p95_us", 0)
                ),
            }
        report["checks"]["baseline_comparison_valid"] = True

    required_checks = [
        "tick_metrics_present",
        "bot_count_metrics_present",
        "bot_count_consistent_across_windows",
        "bot_count_matches_operator_argument",
        "model_runtime_phase_configuration_valid",
        "tick_p95_below_50ms",
        "tick_p99_below_100ms",
        "tick_sample_overwrites_zero",
        "handler_exceptions_zero",
        "provider_exceptions_zero",
        "provider_failures_zero",
        "request_queue_empty_at_last_sample",
        "request_queue_never_exceeded_capacity",
        "request_queue_rejections_zero",
        "request_queue_expired_zero",
        "advisory_inbox_empty_at_last_sample",
        "result_mailbox_drops_zero",
        "advisory_drops_zero",
        "minimum_tick_windows_present",
        "minimum_model_windows_present",
        "provider_latency_metrics_present",
        "minimum_model_latency_samples",
        "baseline_comparison_valid",
    ]
    if phase != "A1-no-model":
        required_checks.append("model_metrics_present")
    if phase in {"A2-model", "A3-social"}:
        required_checks.append("tick_p95_regression_below_20pct")
    report["acceptance_pass"] = all(
        report["checks"].get(key) is True for key in required_checks
    )
    report_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    markdown_path.write_text(render_markdown(report), encoding="utf-8")
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--phase", choices=("A1-no-model", "A2-model", "A3-social", "L3-250", "L3-500", "L4-1000"), required=True)
    parser.add_argument("--bots", type=int, required=True, help="actual online Bot count; never inferred")
    parser.add_argument("--duration", type=int, default=1800)
    parser.add_argument("--interval", type=float, default=1.0)
    parser.add_argument("--output-dir", type=Path, default=Path("artifacts/linux-m6"))
    parser.add_argument("--ollama-url", help="optional loopback Ollama base URL override; defaults to configured Model.Endpoint")
    parser.add_argument("--baseline-report", type=Path)
    parser.add_argument("--commit-sha")
    parser.add_argument("--core-sha")
    args = parser.parse_args()
    try:
        report = run_phase(
            pid=args.pid, log_path=args.log, config_path=args.config, phase=args.phase,
            bots=args.bots, duration=args.duration, interval=args.interval,
            output_dir=args.output_dir, ollama_url=args.ollama_url,
            baseline_report=args.baseline_report, commit_sha=args.commit_sha,
            core_sha=args.core_sha,
        )
    except (OSError, ValueError, RuntimeError, KeyError, TypeError) as exc:
        print(f"LINUX_LOAD_PHASE=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"LINUX_LOAD_PHASE={'PASS' if report['acceptance_pass'] else 'FAIL'}")
    print(f"phase={report['phase']}")
    print(f"bots={report['online_bots']}")
    print(f"json={args.output_dir / (args.phase + '-report.json')}")
    print(f"markdown={args.output_dir / (args.phase + '-report.md')}")
    return 0 if report["acceptance_pass"] else 2


if __name__ == "__main__":
    raise SystemExit(main())
