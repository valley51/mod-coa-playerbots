#!/usr/bin/env python3
from __future__ import annotations

import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "linux_deployment_preflight.py"
SPEC = importlib.util.spec_from_file_location("linux_deployment_preflight", SCRIPT)
assert SPEC and SPEC.loader
preflight = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(preflight)


class LinuxDeploymentPreflightTests(unittest.TestCase):
    def make_elf(self, path: Path, machine: int | None = None) -> Path:
        data = bytearray(64)
        data[:4] = b"\x7fELF"
        data[4] = 2
        data[5] = 1
        data[18:20] = struct.pack("<H", machine or preflight.ARCH_MACHINES.get(
            __import__("platform").machine().lower(), 62
        ))
        path.write_bytes(data)
        path.chmod(0o755)
        return path

    def test_inspect_elf_accepts_native_64_bit_binary(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = self.make_elf(Path(temp) / "worldserver")
            result = preflight.inspect_elf(binary)
        self.assertEqual(result["elf_class_bits"], 64)
        self.assertEqual(result["elf_machine"], preflight.ARCH_MACHINES[
            __import__("platform").machine().lower()
        ])

    def test_inspect_elf_rejects_non_elf(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "worldserver"
            binary.write_text("not an executable", encoding="utf-8")
            binary.chmod(0o755)
            with self.assertRaisesRegex(ValueError, "not an ELF"):
                preflight.inspect_elf(binary)

    def test_inspect_elf_rejects_32_bit_binary(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = self.make_elf(Path(temp) / "worldserver")
            data = bytearray(binary.read_bytes())
            data[4] = 1
            binary.write_bytes(data)
            with self.assertRaisesRegex(ValueError, "64-bit"):
                preflight.inspect_elf(binary)

    def test_config_requires_safe_model_and_social_defaults(self):
        with tempfile.TemporaryDirectory() as temp:
            config = Path(temp) / "worldserver.conf"
            config.write_text(
                "CoaBots.Enable = 1\n"
                "CoaBots.HumanLike.Model.Enable = 0\n"
                "CoaBots.HumanLike.SocialChat.Enable = 0\n",
                encoding="utf-8",
            )
            values = preflight.inspect_config(config)
        self.assertTrue(values["CoaBots.Enable"])
        self.assertFalse(values["CoaBots.HumanLike.Model.Enable"])
        self.assertFalse(values["CoaBots.HumanLike.SocialChat.Enable"])

    def test_config_rejects_model_enabled_for_l0(self):
        with tempfile.TemporaryDirectory() as temp:
            config = Path(temp) / "worldserver.conf"
            config.write_text(
                "CoaBots.Enable = 1\n"
                "CoaBots.HumanLike.Model.Enable = 1\n"
                "CoaBots.HumanLike.SocialChat.Enable = 0\n",
                encoding="utf-8",
            )
            with self.assertRaisesRegex(ValueError, "Model.Enable"):
                preflight.inspect_config(config)

    def test_run_preflight_records_provenance_and_never_starts_services(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            core = root / "core"
            module = root / "module"
            (core / "src" / "server").mkdir(parents=True)
            (core / "CMakeLists.txt").write_text("", encoding="utf-8")
            (module / "module" / "src").mkdir(parents=True)
            binary = self.make_elf(root / "worldserver")
            config = root / "worldserver.conf"
            config.write_text(
                "CoaBots.Enable = 1\n"
                "CoaBots.HumanLike.Model.Enable = 0\n"
                "CoaBots.HumanLike.SocialChat.Enable = 0\n",
                encoding="utf-8",
            )
            with patch.object(preflight.sys, "platform", "linux"):
                with patch.object(preflight, "git_value", side_effect=[
                    "core-sha", "module-sha", "", ""
                ]):
                    with patch.object(preflight, "inspect_core", return_value=[]):
                        with patch.object(preflight, "mirror", return_value=(0, [])):
                            with patch.object(preflight, "inspect_git_worktree", return_value={
                                "status": "", "tracked_diff_sha256": "empty", "untracked": [],
                            }):
                                with patch.object(preflight, "inspect_elf", return_value={
                                    "path": str(binary), "elf_class_bits": 64,
                                    "elf_machine": 62, "host_arch": "x86_64", "size_bytes": 64,
                                }):
                                    with patch.object(preflight, "inspect_dynamic_dependencies", return_value={
                                        "static": False, "missing": [], "output": "",
                                    }):
                                        report = preflight.run_preflight(
                                            core, module, binary, config, "core-sha", "module-sha"
                                        )
        self.assertEqual(report["core_sha"], "core-sha")
        self.assertEqual(report["module_sha"], "module-sha")
        self.assertFalse(report["service_started"])
        self.assertFalse(report["worldserver_started"])
        self.assertFalse(report["load_generated"])

    def test_worktree_fingerprint_records_tracked_diff_and_untracked_file(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            untracked = root / "new-config-fragment.conf"
            untracked.write_text("CoaBots.Enable = 1\n", encoding="utf-8")
            class Result:
                def __init__(self, stdout):
                    self.stdout = stdout
            with patch.object(preflight, "git_value", return_value=" M tracked.cpp\n?? new-config-fragment.conf"):
                with patch.object(preflight.subprocess, "run", side_effect=[
                    Result(b"tracked diff bytes"),
                    Result(b"new-config-fragment.conf\0"),
                ]):
                    result = preflight.inspect_git_worktree(root)
        self.assertIn("tracked.cpp", result["status"])
        self.assertEqual(
            result["tracked_diff_sha256"],
            __import__("hashlib").sha256(b"tracked diff bytes").hexdigest(),
        )
        self.assertEqual(result["untracked"][0]["path"], "new-config-fragment.conf")
        self.assertEqual(
            result["untracked"][0]["sha256"],
            __import__("hashlib").sha256(b"CoaBots.Enable = 1\n").hexdigest(),
        )

    def test_non_linux_is_rejected(self):
        with patch.object(preflight.sys, "platform", "darwin"):
            with self.assertRaisesRegex(RuntimeError, "Linux deployment"):
                preflight.run_preflight(
                    Path("."), Path("."), Path("worldserver"), Path("conf"), "a", "b"
                )


if __name__ == "__main__":
    unittest.main()
