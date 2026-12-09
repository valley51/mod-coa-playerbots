#!/usr/bin/env python3
"""Read-only Linux preflight for a planned worldserver load-test phase.

This command never starts/stops worldserver, starts Bot traffic, or invokes
Ollama generation. It only validates the host, process, config, log and (for
model phases) the local Ollama /api/tags endpoint.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import platform
import re
import sys
from urllib.error import URLError
from urllib.request import ProxyHandler, build_opener, Request
from urllib.parse import urlsplit
import socket

CONFIG_KEYS = {
    "model_enabled": "CoaBots.HumanLike.Model.Enable",
    "social_enabled": "CoaBots.HumanLike.SocialChat.Enable",
    "workers": "CoaBots.HumanLike.Model.Workers",
    "model_name": "CoaBots.HumanLike.Model.Name",
    "endpoint": "CoaBots.HumanLike.Model.Endpoint",
    "bots_enabled": "CoaBots.Enable",
    "spawn_auto_login": "CoaBots.RandomSpawn.AutoLogin",
    "spawn_max_count": "CoaBots.RandomSpawn.MaxCount",
    "spawn_batch_size": "CoaBots.RandomSpawn.BatchSize",
    "spawn_batch_interval_ms": "CoaBots.RandomSpawn.BatchIntervalMs",
}
PHASE_EXPECTATIONS = {
    "A1-no-model": {"model_enabled": False, "social_enabled": False},
    "A2-model": {"model_enabled": True, "social_enabled": False, "workers": 1},
    "A3-social": {"model_enabled": True, "social_enabled": True, "workers": 1},
    # L3 is the first capacity tier: local model and social layer enabled.
    # L3 acceptance policy caps the worker count at 4 (the runtime supports a higher hard maximum).
    "L3-250": {"model_enabled": True, "social_enabled": True,
               "workers_min": 1, "workers_max": 4},
    "L3-500": {"model_enabled": True, "social_enabled": True,
               "workers_min": 1, "workers_max": 4},
    "L4-1000": {"model_enabled": True, "social_enabled": True,
                "workers_min": 1, "workers_max": 4},
}


def parse_config(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].split(";", 1)[0].strip()
        if not line or "=" not in line:
            continue
        key, value = line.split("=", 1)
        values[key.strip()] = value.strip().strip('"').strip("'")
    return values


def as_bool(value: str, key: str) -> bool:
    normalized = value.strip().lower()
    if normalized in {"1", "true", "yes", "on"}:
        return True
    if normalized in {"0", "false", "no", "off"}:
        return False
    raise ValueError(f"{key} must be a boolean value, got {value!r}")


def validate_phase_config(values: dict[str, str], phase: str) -> dict[str, object]:
    if phase not in PHASE_EXPECTATIONS:
        raise ValueError(f"unsupported phase: {phase}")
    expected = PHASE_EXPECTATIONS[phase]
    actual: dict[str, object] = {}
    for field in ("model_enabled", "social_enabled", "workers"):
        if field not in expected and f"{field}_min" not in expected:
            continue
        key = CONFIG_KEYS[field]
        if key not in values:
            raise ValueError(f"config is missing required key: {key}")
        value: object = int(values[key]) if field == "workers" else as_bool(values[key], key)
        actual[field] = value
        if field in expected and value != expected[field]:
            raise ValueError(
                f"{key}={value!r} conflicts with {phase}; expected {expected[field]!r}"
            )
        minimum = expected.get(f"{field}_min")
        maximum = expected.get(f"{field}_max")
        if minimum is not None and not minimum <= value <= maximum:
            raise ValueError(
                f"{key}={value!r} conflicts with {phase}; expected {minimum}..{maximum}"
            )
    if phase != "A1-no-model":
        model_name = values.get(CONFIG_KEYS["model_name"], "").strip()
        if not model_name:
            raise ValueError(f"config is missing required key: {CONFIG_KEYS['model_name']}")
        actual["model_name"] = model_name
        actual["endpoint"] = values.get(
            CONFIG_KEYS["endpoint"], "http://127.0.0.1:11434/api/generate"
        ).strip()
    if phase.startswith(("L3-", "L4-")):
        for field in ("bots_enabled", "spawn_auto_login"):
            key = CONFIG_KEYS[field]
            if key not in values or not as_bool(values[key], key):
                raise ValueError(f"{key} must be enabled for {phase}")
            actual[field] = True
        numeric_limits = {
            "spawn_max_count": ((1000, 2000) if phase.startswith("L4-") else (500, 1000)),
            "spawn_batch_size": (1, 5),
            "spawn_batch_interval_ms": (500, 60000),
        }
        for field, (minimum, maximum) in numeric_limits.items():
            key = CONFIG_KEYS[field]
            if key not in values:
                raise ValueError(f"config is missing required key: {key}")
            value = int(values[key])
            if not minimum <= value <= maximum:
                raise ValueError(
                    f"{key}={value!r} conflicts with {phase}; expected {minimum}..{maximum}"
                )
            actual[field] = value
    return actual


def read_host_facts(pid: int) -> dict[str, object]:
    proc = Path("/proc") / str(pid)
    if not proc.is_dir():
        raise ValueError(f"worldserver PID {pid} is not present in /proc")
    exe = os.readlink(proc / "exe").removesuffix(" (deleted)")
    if Path(exe).name != "worldserver":
        raise ValueError(f"PID {pid} executable is not worldserver: {exe}")
    stat = (proc / "stat").read_text(encoding="ascii")
    if stat.rfind(")") < 0:
        raise ValueError("malformed worldserver /proc stat")
    status = (proc / "status").read_text(encoding="ascii")
    vmrss = next((line.split()[1] for line in status.splitlines() if line.startswith("VmRSS:")), None)
    mem_total = None
    for line in Path("/proc/meminfo").read_text(encoding="ascii").splitlines():
        if line.startswith("MemTotal:"):
            mem_total = int(line.split()[1]) * 1024
            break
    cpu_model = "unknown"
    for line in Path("/proc/cpuinfo").read_text(encoding="ascii", errors="replace").splitlines():
        if line.lower().startswith(("model name", "hardware")) and ":" in line:
            cpu_model = line.split(":", 1)[1].strip()
            break
    cgroup_lines = (proc / "cgroup").read_text(encoding="ascii").splitlines()
    cgroup_v2 = any(line.startswith("0::") for line in cgroup_lines)
    return {
        "pid": pid,
        "executable": exe,
        "rss_kb": int(vmrss) if vmrss else None,
        "logical_cpus": os.cpu_count() or 1,
        "memory_total_bytes": mem_total,
        "cpu_model": cpu_model,
        "kernel": platform.release(),
        "cgroup_v2": cgroup_v2,
    }


def ollama_base_url(endpoint: str, override: str | None = None) -> str:
    candidate = override or endpoint
    parsed = urlsplit(candidate)
    if parsed.scheme != "http" or parsed.hostname not in {"127.0.0.1", "localhost"}:
        raise ValueError("Ollama endpoint must use loopback HTTP (127.0.0.1 or localhost)")
    if not parsed.port or parsed.username or parsed.password or parsed.query or parsed.fragment:
        raise ValueError("Ollama endpoint must have a port and no credentials/query/fragment")
    if override is None and parsed.path not in {"/api/generate", ""}:
        raise ValueError("configured Ollama endpoint path must be /api/generate")
    return f"http://{parsed.netloc}"


def check_ollama(base_url: str, model_name: str) -> dict[str, object]:
    if not base_url.startswith("http://127.0.0.1:") and not base_url.startswith("http://localhost:"):
        raise ValueError("Ollama preflight endpoint must be loopback HTTP")
    url = base_url.rstrip("/") + "/api/tags"
    opener = build_opener(ProxyHandler({}))
    request = Request(url, headers={"Accept": "application/json"})
    try:
        with opener.open(request, timeout=3) as response:
            payload = json.loads(response.read(1024 * 1024).decode("utf-8"))
    except (OSError, URLError, TimeoutError, json.JSONDecodeError, UnicodeDecodeError, socket.timeout) as exc:
        raise ValueError(f"Ollama /api/tags check failed: {exc}") from exc
    models = payload.get("models")
    if not isinstance(models, list):
        raise ValueError("Ollama /api/tags response has no models array")
    installed = [
        item.get("name") for item in models
        if isinstance(item, dict) and isinstance(item.get("name"), str)
    ]
    if model_name not in installed:
        raise ValueError(f"configured Ollama model {model_name!r} is not installed; found: {installed}")
    return {"endpoint": url, "model": model_name, "installed": True}


def run_preflight(pid: int, log_path: Path, config_path: Path, phase: str,
                  ollama_url: str | None = None) -> dict[str, object]:
    if not sys.platform.startswith("linux"):
        raise RuntimeError("live load-test preflight is Linux-only; do not run on macOS or Windows")
    if sys.version_info < (3, 10):
        raise RuntimeError("Python 3.10+ is required")
    facts = read_host_facts(pid)
    if not log_path.is_file() or not os.access(log_path, os.R_OK):
        raise ValueError(f"worldserver log is missing or unreadable: {log_path}")
    config_values = parse_config(config_path)
    phase_config = validate_phase_config(config_values, phase)
    ollama = None
    if phase != "A1-no-model":
        base_url = ollama_base_url(str(phase_config["endpoint"]), ollama_url)
        ollama = check_ollama(base_url, str(phase_config["model_name"]))
    return {
        "phase": phase,
        "platform": platform.platform(),
        "host": facts,
        "log": str(log_path.resolve()),
        "config": str(config_path.resolve()),
        "phase_config": phase_config,
        "ollama": ollama,
        "live_load_started": False,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--phase", choices=PHASE_EXPECTATIONS, required=True)
    parser.add_argument("--ollama-url", help="optional loopback Ollama base URL override; default derives from Model.Endpoint")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        result = run_preflight(args.pid, args.log, args.config, args.phase, args.ollama_url)
        rendered = json.dumps(result, indent=2)
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(rendered + "\n", encoding="utf-8")
        print("LINUX_LOAD_PREFLIGHT=PASS")
        print(rendered)
        return 0
    except (OSError, ValueError, RuntimeError) as exc:
        print(f"LINUX_LOAD_PREFLIGHT=FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
