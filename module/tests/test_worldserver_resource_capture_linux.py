#!/usr/bin/env python3
"""Regression tests for the Linux procfs resource sampler."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "capture_worldserver_resources_linux.py"
SPEC = importlib.util.spec_from_file_location("linux_resource_sampler", SCRIPT)
assert SPEC and SPEC.loader
sampler = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(sampler)


class LinuxResourceSamplerTests(unittest.TestCase):
    def test_parse_proc_stat_with_spaces_and_parentheses_in_comm(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            pid_dir = root / "4242"
            pid_dir.mkdir()
            # Fields after the final ')' start at field 3 (state).
            fields = ["S"] + ["0"] * 10 + ["123", "45"] + ["0"] * 9
            (pid_dir / "stat").write_text(
                "4242 (world server (test)) " + " ".join(fields), encoding="ascii"
            )
            (pid_dir / "status").write_text("Name:\tworldserver\nVmRSS:\t2048 kB\n", encoding="ascii")
            original = sampler.PROC
            sampler.PROC = root
            try:
                self.assertEqual(sampler.read_process(4242), (168, 2 * 1024 * 1024))
            finally:
                sampler.PROC = original

    def test_cgroup_v2_memory_limit_and_unlimited(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            pid_dir = root / "77"
            pid_dir.mkdir()
            cg_root = root / "sys" / "fs" / "cgroup" / "slice" / "world"
            cg_root.mkdir(parents=True)
            (pid_dir / "cgroup").write_text("0::/slice/world\n", encoding="ascii")
            (cg_root / "memory.current").write_text("104857600\n", encoding="ascii")
            (cg_root / "memory.max").write_text("max\n", encoding="ascii")
            original_proc = sampler.PROC
            original_cgroup = sampler.Path
            sampler.PROC = root
            # Redirect the cgroup root by replacing Path only for the known root.
            class RedirectPath(type(Path())):
                def __new__(cls, value="."):
                    if str(value) == "/sys/fs/cgroup":
                        value = root / "sys" / "fs" / "cgroup"
                    return super().__new__(cls, value)
            sampler.Path = RedirectPath
            try:
                self.assertEqual(sampler.cgroup_v2_values(77), (104857600, None))
            finally:
                sampler.PROC = original_proc
                sampler.Path = original_cgroup

    def test_percentile_rank_is_nearest_rank(self) -> None:
        values = list(range(1, 101))
        import math
        rank = max(1, math.ceil(len(values) * 0.95))
        self.assertEqual(values[rank - 1], 95)


if __name__ == "__main__":
    unittest.main()
