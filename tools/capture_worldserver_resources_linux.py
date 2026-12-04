#!/usr/bin/env python3
"""Capture Linux worldserver process CPU/RSS and cgroup-v2 limits to CSV.

CPU is reported in top-style percent-of-one-logical-core units (100 == one
fully occupied logical CPU); cpu_host_pct normalizes that value by the host's
logical CPU count. Sampling is observational and does not generate load.
"""
from __future__ import annotations

import argparse
import csv
import math
import os
from pathlib import Path
import sys
import time

PROC = Path("/proc")


def read_process(pid: int) -> tuple[int, int]:
    """Return (utime+stime ticks, resident bytes) for a Linux process."""
    proc = PROC / str(pid)
    stat_text = (proc / "stat").read_text(encoding="ascii")
    close = stat_text.rfind(")")
    if close < 0:
        raise ValueError("malformed /proc/<pid>/stat comm field")
    fields = stat_text[close + 1 :].split()  # begins with field 3 (state)
    if len(fields) <= 21:
        raise ValueError("short /proc/<pid>/stat")
    cpu_ticks = int(fields[11]) + int(fields[12])  # fields 14 and 15
    status = (proc / "status").read_text(encoding="ascii")
    rss_kb = None
    for line in status.splitlines():
        if line.startswith("VmRSS:"):
            parts = line.split()
            if len(parts) >= 2:
                rss_kb = int(parts[1])
            break
    if rss_kb is None:
        raise ValueError("VmRSS missing from /proc/<pid>/status")
    return cpu_ticks, rss_kb * 1024


def cgroup_v2_values(pid: int, cgroup_root: Path = Path("/sys/fs/cgroup")) -> tuple[int | None, int | None]:
    """Return (memory.current bytes, memory.max bytes); None if v2 unavailable."""
    try:
        entries = (PROC / str(pid) / "cgroup").read_text(encoding="ascii").splitlines()
    except OSError:
        return None, None
    relative = next((line.split("::", 1)[1] for line in entries if "::" in line), None)
    if relative is None:
        return None, None
    root = cgroup_root / relative.lstrip("/")
    try:
        current_text = (root / "memory.current").read_text().strip()
        max_text = (root / "memory.max").read_text().strip()
        current = int(current_text) if current_text != "max" else None
        maximum = int(max_text) if max_text != "max" else None
        return current, maximum
    except (OSError, ValueError):
        return None, None


def capture(pid: int, duration: int, interval: float, output: Path) -> dict[str, float | int | None]:
    if pid <= 0 or duration < 1 or duration > 86400:
        raise ValueError("pid must be positive and duration must be 1..86400 seconds")
    if not math.isfinite(interval) or interval < 0.2 or interval > 60:
        raise ValueError("interval must be between 0.2 and 60 seconds")
    if not (PROC / str(pid)).exists():
        raise ProcessLookupError(f"process {pid} does not exist")

    output.parent.mkdir(parents=True, exist_ok=True)
    ticks_per_second = os.sysconf("SC_CLK_TCK")
    logical_cpus = os.cpu_count() or 1
    start = time.monotonic()
    deadline = start + duration
    previous_ticks, _ = read_process(pid)
    previous_time = start
    rows: list[tuple[float, float, float, float, float, float | None, float | None]] = []

    with output.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow([
            "elapsed_s", "cpu_pct", "cpu_cores", "cpu_host_pct", "rss_mb",
            "cgroup_memory_current_mb", "cgroup_memory_limit_mb",
        ])
        while time.monotonic() < deadline:
            time.sleep(min(interval, max(0.0, deadline - time.monotonic())))
            now = time.monotonic()
            try:
                ticks, rss_bytes = read_process(pid)
            except FileNotFoundError as exc:
                raise ProcessLookupError(f"worldserver process {pid} exited during capture") from exc
            elapsed = now - previous_time
            if elapsed <= 0:
                continue
            cpu_pct = max(0.0, (ticks - previous_ticks) / ticks_per_second / elapsed * 100.0)
            cpu_cores = cpu_pct / 100.0
            cpu_host_pct = cpu_pct / logical_cpus
            cg_current, cg_max = cgroup_v2_values(pid)
            current_mb = cg_current / 1048576 if cg_current is not None else None
            max_mb = cg_max / 1048576 if cg_max is not None else None
            rss_mb = rss_bytes / 1048576
            writer.writerow([
                f"{now - start:.3f}", f"{cpu_pct:.2f}", f"{cpu_cores:.4f}",
                f"{cpu_host_pct:.3f}", f"{rss_mb:.2f}",
                f"{current_mb:.2f}" if current_mb is not None else "",
                f"{max_mb:.2f}" if max_mb is not None else "",
            ])
            stream.flush()
            rows.append((now - start, cpu_pct, cpu_cores, cpu_host_pct, rss_mb, current_mb, max_mb))
            previous_ticks, previous_time = ticks, now

    if not rows:
        raise RuntimeError("no resource samples captured")
    cpus = sorted(row[1] for row in rows)
    rss_values = sorted(row[4] for row in rows)
    rank = max(1, math.ceil(len(rows) * 0.95))
    return {
        "samples": len(rows),
        "duration_s": round(rows[-1][0], 3),
        "logical_cpus": logical_cpus,
        "cpu_avg_pct": sum(row[1] for row in rows) / len(rows),
        "cpu_p95_pct": cpus[rank - 1],
        "cpu_max_pct": cpus[-1],
        "cpu_host_avg_pct": sum(row[3] for row in rows) / len(rows),
        "rss_avg_mb": sum(row[4] for row in rows) / len(rows),
        "rss_p95_mb": rss_values[rank - 1],
        "rss_max_mb": rss_values[-1],
        "cgroup_v2_observed": any(row[5] is not None or row[6] is not None for row in rows),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True, help="worldserver PID")
    parser.add_argument("--duration", type=int, default=600, help="seconds (default: 600)")
    parser.add_argument("--interval", type=float, default=1.0, help="seconds (default: 1)")
    parser.add_argument("--output", type=Path, default=Path("worldserver-linux-resources.csv"))
    args = parser.parse_args()
    try:
        summary = capture(args.pid, args.duration, args.interval, args.output)
    except (OSError, ValueError, RuntimeError, ProcessLookupError) as exc:
        print(f"LINUX_LOAD_CAPTURE=FAIL: {exc}", file=sys.stderr)
        return 1
    print("LINUX_LOAD_CAPTURE=CREATED")
    print(f"csv={args.output}")
    for key, value in summary.items():
        print(f"{key}={value:.2f}" if isinstance(value, float) else f"{key}={value}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
