#!/usr/bin/env python3
from __future__ import annotations

import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "linux_load_preflight.py"
SPEC = importlib.util.spec_from_file_location("linux_load_preflight", SCRIPT)
assert SPEC and SPEC.loader
preflight = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(preflight)


class LinuxLoadPreflightTests(unittest.TestCase):
    def test_a1_config_requires_model_and_social_disabled(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "false",
            preflight.CONFIG_KEYS["social_enabled"]: "false",
        }
        result = preflight.validate_phase_config(values, "A1-no-model")
        self.assertEqual(result, {"model_enabled": False, "social_enabled": False})

    def test_a2_config_requires_single_worker_and_social_disabled(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "false",
            preflight.CONFIG_KEYS["workers"]: "1",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
        }
        result = preflight.validate_phase_config(values, "A2-model")
        self.assertEqual(result["workers"], 1)
        self.assertEqual(result["model_name"], "llama3.2:3b")

    def test_a3_rejects_social_chat_disabled(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "false",
            preflight.CONFIG_KEYS["workers"]: "1",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
        }
        with self.assertRaisesRegex(ValueError, "conflicts with A3-social"):
            preflight.validate_phase_config(values, "A3-social")

    def test_rejects_worker_count_above_one_for_a2(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "false",
            preflight.CONFIG_KEYS["workers"]: "2",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
        }
        with self.assertRaisesRegex(ValueError, "expected 1"):
            preflight.validate_phase_config(values, "A2-model")

    def test_l3_250_requires_model_social_and_bounded_workers(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "true",
            preflight.CONFIG_KEYS["workers"]: "4",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
            preflight.CONFIG_KEYS["bots_enabled"]: "true",
            preflight.CONFIG_KEYS["spawn_auto_login"]: "true",
            preflight.CONFIG_KEYS["spawn_max_count"]: "1000",
            preflight.CONFIG_KEYS["spawn_batch_size"]: "5",
            preflight.CONFIG_KEYS["spawn_batch_interval_ms"]: "500",
        }
        result = preflight.validate_phase_config(values, "L3-250")
        self.assertTrue(result["model_enabled"])
        self.assertTrue(result["social_enabled"])
        self.assertEqual(result["workers"], 4)

    def test_l4_1000_requires_capacity_spawn_cap_and_model_social(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "true",
            preflight.CONFIG_KEYS["workers"]: "2",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
            preflight.CONFIG_KEYS["bots_enabled"]: "true",
            preflight.CONFIG_KEYS["spawn_auto_login"]: "true",
            preflight.CONFIG_KEYS["spawn_max_count"]: "1200",
            preflight.CONFIG_KEYS["spawn_batch_size"]: "5",
            preflight.CONFIG_KEYS["spawn_batch_interval_ms"]: "500",
        }
        result = preflight.validate_phase_config(values, "L4-1000")
        self.assertTrue(result["model_enabled"])
        self.assertTrue(result["social_enabled"])
        self.assertEqual(result["workers"], 2)
        self.assertEqual(result["spawn_max_count"], 1200)

    def test_l4_1000_rejects_spawn_cap_below_target(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "true",
            preflight.CONFIG_KEYS["workers"]: "2",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
            preflight.CONFIG_KEYS["bots_enabled"]: "true",
            preflight.CONFIG_KEYS["spawn_auto_login"]: "true",
            preflight.CONFIG_KEYS["spawn_max_count"]: "500",
            preflight.CONFIG_KEYS["spawn_batch_size"]: "5",
            preflight.CONFIG_KEYS["spawn_batch_interval_ms"]: "500",
        }
        with self.assertRaisesRegex(ValueError, "MaxCount"):
            preflight.validate_phase_config(values, "L4-1000")

    def test_l3_rejects_worker_count_outside_implementation_bound(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "true",
            preflight.CONFIG_KEYS["workers"]: "5",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
        }
        with self.assertRaisesRegex(ValueError, "expected 1..4"):
            preflight.validate_phase_config(values, "L3-500")

    def test_l3_rejects_unsafe_spawn_batch_size(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "true",
            preflight.CONFIG_KEYS["workers"]: "2",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
            preflight.CONFIG_KEYS["bots_enabled"]: "true",
            preflight.CONFIG_KEYS["spawn_auto_login"]: "true",
            preflight.CONFIG_KEYS["spawn_max_count"]: "1000",
            preflight.CONFIG_KEYS["spawn_batch_size"]: "100",
            preflight.CONFIG_KEYS["spawn_batch_interval_ms"]: "100",
        }
        with self.assertRaisesRegex(ValueError, "BatchSize"):
            preflight.validate_phase_config(values, "L3-250")

    def test_l3_rejects_social_chat_disabled(self):
        values = {
            preflight.CONFIG_KEYS["model_enabled"]: "true",
            preflight.CONFIG_KEYS["social_enabled"]: "false",
            preflight.CONFIG_KEYS["workers"]: "2",
            preflight.CONFIG_KEYS["model_name"]: "llama3.2:3b",
            preflight.CONFIG_KEYS["bots_enabled"]: "true",
            preflight.CONFIG_KEYS["spawn_auto_login"]: "true",
            preflight.CONFIG_KEYS["spawn_max_count"]: "1000",
            preflight.CONFIG_KEYS["spawn_batch_size"]: "5",
            preflight.CONFIG_KEYS["spawn_batch_interval_ms"]: "500",
        }
        with self.assertRaisesRegex(ValueError, "conflicts with L3-250"):
            preflight.validate_phase_config(values, "L3-250")

    def test_ollama_preflight_uses_configured_loopback_port(self):
        self.assertEqual(
            preflight.ollama_base_url("http://127.0.0.1:11435/api/generate"),
            "http://127.0.0.1:11435",
        )
        self.assertEqual(
            preflight.ollama_base_url("http://localhost:11436/api/generate"),
            "http://localhost:11436",
        )

    def test_ollama_preflight_rejects_non_loopback_endpoint(self):
        with self.assertRaisesRegex(ValueError, "loopback HTTP"):
            preflight.ollama_base_url("http://192.168.1.20:11434/api/generate")

    def test_config_parser_ignores_comments(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "worldserver.conf"
            path.write_text(
                "# ignored\nCoaBots.HumanLike.Model.Enable = true # comment\n"
                "CoaBots.HumanLike.SocialChat.Enable = off\n",
                encoding="utf-8",
            )
            values = preflight.parse_config(path)
        self.assertEqual(values[preflight.CONFIG_KEYS["model_enabled"]], "true")
        self.assertEqual(values[preflight.CONFIG_KEYS["social_enabled"]], "off")

    def test_non_linux_is_rejected_before_inspecting_pid(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            log.write_text("log", encoding="utf-8")
            config.write_text("", encoding="utf-8")
            with patch.object(preflight.sys, "platform", "darwin"):
                with self.assertRaisesRegex(RuntimeError, "Linux-only"):
                    preflight.run_preflight(123, log, config, "A1-no-model")

    def test_successful_a1_preflight_is_read_only(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            log.write_text("server log", encoding="utf-8")
            config.write_text(
                "CoaBots.HumanLike.Model.Enable = false\n"
                "CoaBots.HumanLike.SocialChat.Enable = false\n",
                encoding="utf-8",
            )
            with patch.object(preflight.sys, "platform", "linux"):
                with patch.object(preflight, "read_host_facts", return_value={"pid": 10}):
                    result = preflight.run_preflight(10, log, config, "A1-no-model")
        self.assertFalse(result["live_load_started"])
        self.assertIsNone(result["ollama"])


if __name__ == "__main__":
    unittest.main()
