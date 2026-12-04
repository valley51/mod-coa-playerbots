#!/usr/bin/env python3
"""Read-only Linux CoA deployment artifact preflight; never starts or changes services."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.check_coa_core_prereqs import inspect_core
from tools.mirror_coa_module import mirror
from tools.linux_load_preflight import parse_config, as_bool

ARCH_MACHINES = {
    "x86_64": 62,       # EM_X86_64
    "amd64": 62,
    "aarch64": 183,     # EM_AARCH64
    "arm64": 183,
}


def git_value(root: Path, *args: str) -> str:
    result = subprocess.run(
        ["git", "-C", str(root), *args],
        check=True, capture_output=True, text=True,
    )
    return result.stdout.strip()


def inspect_git_worktree(root: Path) -> dict[str, object]:
    root = root.resolve()
    status = git_value(root, "status", "--short", "--untracked-files=all")
    diff = subprocess.run(
        ["git", "-C", str(root), "diff", "HEAD", "--binary"],
        check=True, capture_output=True,
    ).stdout
    untracked_raw = subprocess.run(
        ["git", "-C", str(root), "ls-files", "--others", "--exclude-standard", "-z"],
        check=True, capture_output=True,
    ).stdout
    untracked = []
    for raw_path in untracked_raw.split(b"\\0"):
        if not raw_path:
            continue
        relative = os.fsdecode(raw_path)
        path = root / relative
        if path.is_symlink():
            content_hash = hashlib.sha256(os.fsencode(os.readlink(path))).hexdigest()
            kind = "symlink"
        elif path.is_file():
            content_hash = sha256_file(path)
            kind = "file"
        else:
            content_hash = None
            kind = "other"
        untracked.append({"path": relative, "kind": kind, "sha256": content_hash})
    return {
        "status": status,
        "tracked_diff_sha256": hashlib.sha256(diff).hexdigest(),
        "untracked": untracked,
    }


def inspect_elf(binary: Path) -> dict[str, object]:
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise ValueError(f"worldserver binary is missing or not executable: {binary}")
    with binary.open("rb") as stream:
        data = stream.read(64)
    if len(data) < 20 or data[:4] != b"\x7fELF":
        raise ValueError("worldserver artifact is not an ELF executable")
    elf_class = data[4]
    byte_order = data[5]
    if elf_class != 2:
        raise ValueError("worldserver must be a 64-bit ELF binary")
    if byte_order not in (1, 2):
        raise ValueError("worldserver ELF has an invalid byte order")
    endian = "<" if byte_order == 1 else ">"
    machine = struct.unpack(endian + "H", data[18:20])[0]
    host_arch = platform.machine().lower()
    expected_machine = ARCH_MACHINES.get(host_arch)
    if expected_machine is None:
        raise ValueError(f"unsupported Linux host architecture: {host_arch}")
    if machine != expected_machine:
        raise ValueError(
            f"worldserver ELF machine {machine} does not match host {host_arch} "
            f"(expected {expected_machine})"
        )
    return {
        "path": str(binary.resolve()),
        "elf_class_bits": 64,
        "elf_machine": machine,
        "host_arch": host_arch,
        "size_bytes": binary.stat().st_size,
    }


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def inspect_dynamic_dependencies(binary: Path) -> dict[str, object]:
    ldd = shutil.which("ldd")
    if not ldd:
        raise ValueError("ldd is required to inspect worldserver dynamic dependencies")
    result = subprocess.run([ldd, str(binary)], capture_output=True, text=True)
    output = result.stdout + result.stderr
    if "not a dynamic executable" in output or "statically linked" in output:
        return {"static": True, "missing": [], "output": output.strip()}
    missing = [
        line.strip() for line in output.splitlines()
        if "not found" in line
    ]
    if result.returncode != 0 or missing:
        raise ValueError(
            "worldserver dynamic dependency check failed: "
            + ("; ".join(missing) if missing else output.strip())
        )
    return {"static": False, "missing": [], "output": output.strip()}


def inspect_config(config_path: Path) -> dict[str, object]:
    values = parse_config(config_path)
    required = {
        "CoaBots.Enable": True,
        "CoaBots.HumanLike.Model.Enable": False,
        "CoaBots.HumanLike.SocialChat.Enable": False,
    }
    actual: dict[str, object] = {}
    for key, expected in required.items():
        if key not in values:
            raise ValueError(f"deployment config is missing required key: {key}")
        actual_value = as_bool(values[key], key)
        actual[key] = actual_value
        if actual_value is not expected:
            raise ValueError(f"{key}={actual_value}; L0 safe default requires {expected}")
    return actual


def run_preflight(core_root: Path, module_root: Path, binary: Path,
                  config: Path, expected_core_sha: str,
                  expected_module_sha: str) -> dict[str, object]:
    if not sys.platform.startswith("linux"):
        raise RuntimeError("Linux deployment preflight is Linux-only")
    if sys.version_info < (3, 10):
        raise RuntimeError("Python 3.10+ is required")
    core_root = core_root.resolve()
    module_root = module_root.resolve()
    binary = binary.resolve()
    config = config.resolve()
    if not (core_root / "CMakeLists.txt").is_file():
        raise ValueError(f"invalid CoA core checkout: {core_root}")
    if not (module_root / "module" / "src").is_dir():
        raise ValueError(f"invalid mod-coa-playerbots checkout: {module_root}")
    if not config.is_file() or not os.access(config, os.R_OK):
        raise ValueError(f"deployment config is missing or unreadable: {config}")

    core_sha = git_value(core_root, "rev-parse", "HEAD")
    module_sha = git_value(module_root, "rev-parse", "HEAD")
    if core_sha != expected_core_sha:
        raise ValueError(f"CoA core SHA mismatch: actual {core_sha}, expected {expected_core_sha}")
    if module_sha != expected_module_sha:
        raise ValueError(
            f"module SHA mismatch: actual {module_sha}, expected {expected_module_sha}"
        )

    missing = inspect_core(core_root)
    _, mirror_problems = mirror(module_root / "module" / "src", core_root, check=True)
    if missing or mirror_problems:
        details = missing + [f"module mirror: {item}" for item in mirror_problems]
        raise ValueError("CoA core/module prerequisites failed: " + "; ".join(details))

    elf = inspect_elf(binary)
    dependencies = inspect_dynamic_dependencies(binary)
    config_values = inspect_config(config)
    return {
        "phase": "L0-linux-deployment-artifact-preflight",
        "platform": platform.platform(),
        "core_root": str(core_root),
        "module_root": str(module_root),
        "core_sha": core_sha,
        "module_sha": module_sha,
        "core_worktree": inspect_git_worktree(core_root),
        "module_worktree": inspect_git_worktree(module_root),
        "worldserver": {**elf, "sha256": sha256_file(binary)},
        "dynamic_dependencies": dependencies,
        "config": str(config),
        "config_values": config_values,
        "service_started": False,
        "worldserver_started": False,
        "load_generated": False,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-root", type=Path, required=True)
    parser.add_argument("--module-root", type=Path, default=ROOT)
    parser.add_argument("--worldserver", type=Path, required=True)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--expected-core-sha", required=True)
    parser.add_argument("--expected-module-sha", required=True)
    parser.add_argument("--output", type=Path, default=Path("artifacts/linux-m6/l0-preflight.json"))
    args = parser.parse_args()
    try:
        report = run_preflight(
            args.core_root, args.module_root, args.worldserver, args.config,
            args.expected_core_sha, args.expected_module_sha,
        )
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2) + "\\n", encoding="utf-8")
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"LINUX_DEPLOYMENT_PREFLIGHT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("LINUX_DEPLOYMENT_PREFLIGHT=PASS")
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
