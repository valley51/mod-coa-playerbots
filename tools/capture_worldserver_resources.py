#!/usr/bin/env python3
"""Capture macOS worldserver CPU/RSS samples to CSV for staged Bot load tests."""
from __future__ import annotations

import argparse
import csv
import math
from pathlib import Path
import statistics
import subprocess
import sys
import time


def parse_ps_output(output: str) -> tuple[float, float]:
    fields = output.split()
    if len(fields) < 2:
        raise ValueError("expected '%CPU RSS_KB' from ps")
    cpu = float(fields[0].rstrip("%"))
    rss_mb = float(fields[1]) / 1024.0
    if not math.isfinite(cpu) or not math.isfinite(rss_mb) or cpu < 0 or rss_mb < 0:
        raise ValueError("ps returned invalid CPU/RSS values")
    return cpu, rss_mb


def percentile(values: list[float], pct: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    rank = max(1, math.ceil(len(ordered) * pct / 100.0))
    return ordered[min(len(ordered), rank) - 1]


def summarize(samples: list[tuple[float, float]]) -> dict[str, float]:
    cpus = [item[0] for item in samples]
    rss = [item[1] for item in samples]
    return {
        "samples": float(len(samples)),
        "cpu_avg_pct": statistics.fmean(cpus) if cpus else 0.0,
        "cpu_p95_pct": percentile(cpus, 95),
        "cpu_max_pct": max(cpus, default=0.0),
        "rss_avg_mb": statistics.fmean(rss) if rss else 0.0,
        "rss_p95_mb": percentile(rss, 95),
        "rss_max_mb": max(rss, default=0.0),
    }


def sample_process(pid: int) -> tuple[float, float]:
    completed = subprocess.run(
        ["ps", "-o", "%cpu=", "-o", "rss=", "-p", str(pid)],
        check=True, capture_output=True, text=True, timeout=3,
    )
    if not completed.stdout.strip():
        raise ProcessLookupError(f"process {pid} is no longer running")
    return parse_ps_output(completed.stdout)


def capture(pid: int, duration: int, interval: float, output: Path) -> dict[str, float]:
    if pid <= 0 or duration < 1 or duration > 86400 or interval < 0.2 or interval > 60:
        raise ValueError("invalid pid, duration (1..86400s), or interval (0.2..60s)")
    output.parent.mkdir(parents=True, exist_ok=True)
    samples: list[tuple[float, float]] = []
    started = time.monotonic()
    deadline = started + duration
    with output.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(["elapsed_s", "cpu_pct", "rss_mb"])
        while time.monotonic() < deadline:
            cpu, rss = sample_process(pid)
            samples.append((cpu, rss))
            writer.writerow([f"{time.monotonic() - started:.3f}", f"{cpu:.2f}", f"{rss:.2f}"])
            stream.flush()
            time.sleep(min(interval, max(0.0, deadline - time.monotonic())))
    if not samples:
        raise RuntimeError("no process samples captured")
    return summarize(samples)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True, help="worldserver process ID")
    parser.add_argument("--duration", type=int, default=600, help="capture duration in seconds")
    parser.add_argument("--interval", type=float, default=1.0, help="sample interval in seconds")
    parser.add_argument("--output", type=Path, default=Path("worldserver-load.csv"))
    args = parser.parse_args()
    try:
        result = capture(args.pid, args.duration, args.interval, args.output)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"LOAD_CAPTURE=FAIL: {exc}", file=sys.stderr)
        return 1
    print("LOAD_CAPTURE=PASS")
    print(f"csv={args.output}")
    for key, value in result.items():
        print(f"{key}={value:.2f}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
