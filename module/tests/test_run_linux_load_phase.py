#!/usr/bin/env python3
from __future__ import annotations

import importlib.util
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "run_linux_load_phase.py"
SPEC = importlib.util.spec_from_file_location("run_linux_load_phase", SCRIPT)
assert SPEC and SPEC.loader
runner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(runner)


HOST = {"pid": 123, "cpu_model": "Test CPU", "logical_cpus": 8, "kernel": "test-kernel"}


def tick_line(p95: int = 10000, bots: int = 10) -> str:
    return (
        "[INFO] Bot WorldScript update latency (last 8192 samples, overwritten=0): "
        f"min=100us p50=2000us p95={p95}us p99=20000us max=30000us online_bots={bots}\n"
    )


def fake_capture(pid, duration, interval, output):
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(
        "elapsed_s,cpu_pct,cpu_cores,cpu_host_pct,rss_mb,cgroup_memory_current_mb,cgroup_memory_limit_mb\n"
        "1,20,0.2,2.5,512,600,2048\n"
        "2,30,0.3,3.75,520,620,2048\n",
        encoding="utf-8",
    )
    return {"duration_s": duration, "samples": 2}


class LinuxLoadPhaseRunnerTests(unittest.TestCase):
    def test_l4_1000_direct_capacity_run_requires_30_minutes_and_20_windows(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            output = root / "l4-1000"
            log.write_text("", encoding="utf-8")
            config.write_text("config", encoding="utf-8")

            def capture_and_append(pid, duration, interval, resource_path):
                result = fake_capture(pid, duration, interval, resource_path)
                model_line = (
                    "[INFO] HumanLike model metrics: workers=2/2 active=0, queue_depth=0, "
                    "rejected_full=0, expired=0, queue_max_depth=10, queue_capacity=1024, "
                    "queued=10, coalesced=0, cache_hits=0, completed=10, success=10, "
                    "failures=0, invalid=0, provider_exceptions=0, cancelled=0, "
                    "result_mailbox_depth=0, result_mailbox_dropped=0, delivered=10, "
                    "invalidated=0, handler_exceptions=0, advisory_depth=0, "
                    "advisory_stored=10, advisory_consumed=10, advisory_replaced=0, "
                    "advisory_dropped_full=0, advisory_expired=0, advisory_rejected=0, "
                    "queue_wait_samples=10, queue_wait_overwritten=0, queue_wait_p50_us=100, "
                    "queue_wait_p95_us=200, queue_wait_p99_us=300, provider_latency_samples=10, "
                    "provider_latency_overwritten=0, provider_latency_p50_us=500, "
                    "provider_latency_p95_us=1000, provider_latency_p99_us=1500, "
                    "end_to_end_samples=10, end_to_end_overwritten=0, end_to_end_p50_us=600, "
                    "end_to_end_p95_us=1200, end_to_end_p99_us=1800\\n"
                )
                with log.open("a", encoding="utf-8") as stream:
                    stream.write(tick_line(bots=1000) * 20)
                    stream.write(model_line * 20)
                return result

            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test",
                    "phase_config": {
                        "workers": 2, "model_enabled": True, "social_enabled": True,
                        "model_name": "llama3.2:3b",
                        "endpoint": "http://127.0.0.1:11434/api/generate",
                    },
                    "ollama": {"installed": True},
                }):
                    with patch.object(runner, "capture", side_effect=capture_and_append):
                        report = runner.run_phase(
                            pid=123, log_path=log, config_path=config, phase="L4-1000",
                            bots=1000, duration=1800, interval=1, output_dir=output,
                            ollama_url=None, baseline_report=None,
                            commit_sha="module-sha", core_sha="core-sha",
                        )
            self.assertTrue(report["acceptance_pass"], report["checks"])
            self.assertEqual(report["online_bots_observed"], [1000] * 20)
            self.assertEqual(report["tick_summary"]["windows"], 20)
            self.assertEqual(report["model_summary"]["windows"], 20)
            self.assertEqual(report["capture"]["duration_requested_s"], 1800)

    def test_l4_1000_rejects_short_capture(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            log.write_text("", encoding="utf-8")
            config.write_text("config", encoding="utf-8")
            with patch.object(runner.sys, "platform", "linux"):
                with self.assertRaisesRegex(ValueError, "at least 1800 seconds"):
                    runner.run_phase(
                        pid=123, log_path=log, config_path=config, phase="L4-1000",
                        bots=1000, duration=900, interval=1, output_dir=root / "out",
                        ollama_url=None, baseline_report=None,
                        commit_sha="module-sha", core_sha="core-sha",
                    )

    def test_l3_250_runs_without_10_bot_baseline_and_requires_five_windows(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            output = root / "l3-250"
            log.write_text("", encoding="utf-8")
            config.write_text("config", encoding="utf-8")

            def capture_and_append(pid, duration, interval, resource_path):
                result = fake_capture(pid, duration, interval, resource_path)
                model_line = (
                    "[INFO] HumanLike model metrics: workers=4/4 active=0, queue_depth=0, "
                    "failures=0, handler_exceptions=0, provider_exceptions=0, rejected_full=0, expired=0, queue_max_depth=5, queue_capacity=1024, "
                    "result_mailbox_dropped=0, advisory_depth=0, advisory_dropped_full=0, "
                    "advisory_expired=0, advisory_rejected=0, queue_wait_samples=5, "
                    "queue_wait_p50_us=100, queue_wait_p95_us=200, queue_wait_p99_us=300, "
                    "provider_latency_samples=5, provider_latency_p50_us=500, "
                    "provider_latency_p95_us=1000, provider_latency_p99_us=1500, "
                    "end_to_end_samples=5, end_to_end_p50_us=600, "
                    "end_to_end_p95_us=1200, end_to_end_p99_us=1800\n"
                )
                with log.open("a", encoding="utf-8") as stream:
                    stream.write(tick_line(bots=250) * 5)
                    stream.write(model_line * 5)
                return result

            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test",
                    "phase_config": {"workers": 4, "model_enabled": True, "social_enabled": True},
                    "ollama": {"installed": True},
                }):
                    with patch.object(runner, "capture", side_effect=capture_and_append):
                        report = runner.run_phase(
                            pid=123, log_path=log, config_path=config, phase="L3-250",
                            bots=250, duration=900, interval=1, output_dir=output,
                            ollama_url=None, baseline_report=None,
                            commit_sha="module-sha", core_sha="core-sha",
                        )
            self.assertTrue(report["acceptance_pass"])
            self.assertEqual(report["online_bots_observed"], [250] * 5)
            self.assertEqual(report["model_summary"]["windows"], 5)

    def test_l3_500_compares_against_same_host_250_stage(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            baseline = root / "L3-250-report.json"
            output = root / "l3-500"
            log.write_text("", encoding="utf-8")
            config.write_text("config", encoding="utf-8")
            baseline.write_text(json.dumps({
                "phase": "L3-250", "online_bots": 250, "host": HOST,
                "acceptance_pass": True,
                "commit_sha": "module-sha", "core_sha": "core-sha",
                "config_sha256": hashlib.sha256(b"config").hexdigest(),
                "phase_config": {
                    "model_name": "llama3.2:3b", "workers": 2,
                    "endpoint": "http://127.0.0.1:11434/api/generate",
                },
                "tick_summary": {"worst_p95_us": 12000},
                "model_summary": {"provider_latency_p95_us": 1000},
                "resource": {"cpu_p95_pct": 80, "rss_p95_mb": 5000},
            }), encoding="utf-8")

            def capture_and_append(pid, duration, interval, resource_path):
                result = fake_capture(pid, duration, interval, resource_path)
                model_line = (
                    "[INFO] HumanLike model metrics: workers=2/2 active=0, queue_depth=0, "
                    "failures=0, handler_exceptions=0, provider_exceptions=0, rejected_full=0, expired=0, queue_max_depth=5, queue_capacity=1024, "
                    "result_mailbox_dropped=0, advisory_depth=0, advisory_dropped_full=0, "
                    "advisory_expired=0, advisory_rejected=0, queue_wait_samples=5, "
                    "queue_wait_p50_us=100, queue_wait_p95_us=200, queue_wait_p99_us=300, "
                    "provider_latency_samples=5, provider_latency_p50_us=500, "
                    "provider_latency_p95_us=1100, provider_latency_p99_us=1500, "
                    "end_to_end_samples=5, end_to_end_p50_us=600, "
                    "end_to_end_p95_us=1200, end_to_end_p99_us=1800\n"
                )
                with log.open("a", encoding="utf-8") as stream:
                    stream.write(tick_line(bots=500) * 5)
                    stream.write(model_line * 5)
                return result

            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test",
                    "phase_config": {
                        "model_name": "llama3.2:3b", "workers": 2,
                        "endpoint": "http://127.0.0.1:11434/api/generate",
                        "model_enabled": True, "social_enabled": True,
                    },
                    "ollama": {"installed": True},
                }):
                    with patch.object(runner, "capture", side_effect=capture_and_append):
                        report = runner.run_phase(
                            pid=123, log_path=log, config_path=config, phase="L3-500",
                            bots=500, duration=900, interval=1, output_dir=output,
                            ollama_url=None, baseline_report=baseline,
                            commit_sha="module-sha", core_sha="core-sha",
                        )
            self.assertTrue(report["acceptance_pass"], report["checks"])
            self.assertEqual(report["online_bots_observed"], [500] * 5)
            self.assertEqual(report["scale_comparison"]["from_bots"], 250)
            self.assertEqual(report["scale_comparison"]["to_bots"], 500)
            self.assertEqual(report["scale_comparison"]["provider_latency_p95_delta_us"], 100)

    def test_l3_500_rejects_failed_l3_250_baseline(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            baseline = root / "l3-250.json"
            log.write_text("", encoding="utf-8")
            config.write_text("config", encoding="utf-8")
            baseline.write_text(json.dumps({
                "phase": "L3-250", "online_bots": 250, "acceptance_pass": False,
                "host": HOST,
            }), encoding="utf-8")
            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test",
                    "phase_config": {"workers": 2}, "ollama": {"installed": True},
                }):
                    with patch.object(runner, "capture", side_effect=fake_capture):
                        with self.assertRaisesRegex(ValueError, "passing L3-250"):
                            runner.run_phase(
                                pid=123, log_path=log, config_path=config, phase="L3-500",
                                bots=500, duration=1, interval=1, output_dir=root / "out",
                                ollama_url=None, baseline_report=baseline,
                                commit_sha="module-sha", core_sha="core-sha",
                            )

    def test_l3_500_requires_the_250_bot_report_and_exact_population(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            baseline = root / "l3-250.json"
            baseline.write_text(json.dumps({
                "phase": "L3-250", "online_bots": 250, "host": HOST,
                "tick_summary": {"worst_p95_us": 12000},
                "model_summary": {"provider_latency_p95_us": 1000},
                "resource": {"cpu_p95_pct": 80, "rss_p95_mb": 5000},
            }), encoding="utf-8")
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            log.write_text("", encoding="utf-8")
            config.write_text("config", encoding="utf-8")
            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test",
                    "phase_config": {"workers": 4}, "ollama": {"installed": True},
                }):
                    with patch.object(runner, "capture", side_effect=fake_capture):
                        with self.assertRaisesRegex(ValueError, "requires exactly 500"):
                            runner.run_phase(
                                pid=123, log_path=log, config_path=config, phase="L3-500",
                                bots=250, duration=900, interval=1, output_dir=root / "out",
                                ollama_url=None, baseline_report=baseline,
                                commit_sha="module-sha", core_sha="core-sha",
                            )
            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test",
                    "phase_config": {"workers": 4}, "ollama": {"installed": True},
                }):
                    with patch.object(runner, "capture", side_effect=fake_capture):
                        with self.assertRaisesRegex(ValueError, "requires a L3-250"):
                            runner.run_phase(
                                pid=123, log_path=log, config_path=config, phase="L3-500",
                                bots=500, duration=900, interval=1, output_dir=root / "out2",
                                ollama_url=None, baseline_report=None,
                                commit_sha="module-sha", core_sha="core-sha",
                            )

    def test_refuses_non_linux(self):
        with patch.object(runner.sys, "platform", "darwin"):
            with self.assertRaisesRegex(RuntimeError, "Linux-only"):
                runner.run_phase(
                    pid=1, log_path=Path("unused"), config_path=Path("unused"),
                    phase="A1-no-model", bots=10, duration=1, interval=1,
                    output_dir=Path("unused-output"), ollama_url="http://127.0.0.1:11434",
                    baseline_report=None, commit_sha=None, core_sha=None,
                )

    def test_a1_creates_json_and_markdown_report_from_appended_log_only(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            output = root / "artifacts"
            log.write_text("old unrelated log line\n", encoding="utf-8")
            config.write_text("config", encoding="utf-8")

            def capture_and_append(pid, duration, interval, resource_path):
                result = fake_capture(pid, duration, interval, resource_path)
                with log.open("a", encoding="utf-8") as stream:
                    stream.write(tick_line() * 3)
                return result

            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test", "phase_config": {},
                    "ollama": None,
                }):
                    with patch.object(runner, "capture", side_effect=capture_and_append):
                        report = runner.run_phase(
                            pid=123, log_path=log, config_path=config, phase="A1-no-model",
                            bots=10, duration=600, interval=1, output_dir=output,
                            ollama_url="http://127.0.0.1:11434", baseline_report=None,
                            commit_sha="abc123", core_sha="core123",
                        )
            self.assertTrue(report["acceptance_pass"])
            self.assertEqual(len(report["tick_windows"]), 3)
            self.assertNotIn("old unrelated", (output / "A1-no-model-worldserver.log").read_text())
            self.assertTrue((output / "A1-no-model-report.json").is_file())
            markdown = (output / "A1-no-model-report.md").read_text()
            self.assertIn("Acceptance: **PASS**", markdown)

    def test_a1_markdown_marks_absent_model_metrics_as_expected(self):
        report = {
            "phase": "A1-no-model", "online_bots": 10, "acceptance_pass": True,
            "commit_sha": None, "core_sha": None,
            "host": {"cpu_model": "Test CPU", "logical_cpus": 8, "kernel": "test"},
            "resource": {}, "tick_summary": {"windows": 3, "worst_p95_us": 10000,
                "worst_p99_us": 20000, "overwritten_samples_total": 0},
            "model_summary": {"windows": 0, "provider_failures": 0,
                "handler_exceptions": 0, "provider_exceptions": 0, "max_request_queue_depth": 0,
                "max_advisory_inbox_depth": 0, "result_mailbox_drops": 0,
                "advisory_drops": 0, "request_queue_capacity": 1024,
                "request_queue_utilization_pct": 0.0, "request_queue_rejections": 0,
                "request_queue_expired": 0, "queue_wait_overwritten": 0, "queue_wait_p50_us": 0, "queue_wait_p95_us": 0,
                "queue_wait_p99_us": 0, "provider_latency_overwritten": 0, "provider_latency_p50_us": 0,
                "provider_latency_p95_us": 0, "provider_latency_p99_us": 0,
                "end_to_end_overwritten": 0, "end_to_end_p50_us": 0, "end_to_end_p95_us": 0,
                "end_to_end_p99_us": 0},
            "checks": {"model_metrics_present": False, "model_metrics_required": False},
            "artifacts": {"resources": "r.csv", "log_slice": "l.log", "preflight": "p.json"},
        }
        markdown = runner.render_markdown(report)
        self.assertIn("N/A (expected for A1)", markdown)
        self.assertIn("Acceptance: **PASS**", markdown)

    def test_a2_requires_matching_a1_baseline_and_reports_regression(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "worldserver.log"
            config = root / "worldserver.conf"
            baseline = root / "a1.json"
            output = root / "a2"
            log.write_text("", encoding="utf-8")
            config.write_text("config", encoding="utf-8")
            baseline.write_text(json.dumps({
                "phase": "A1-no-model", "online_bots": 10, "host": HOST,
                "tick_summary": {"worst_p95_us": 10000},
                "resource": {"cpu_p95_pct": 20, "rss_p95_mb": 500},
            }), encoding="utf-8")

            def capture_and_append(pid, duration, interval, resource_path):
                result = fake_capture(pid, duration, interval, resource_path)
                with log.open("a", encoding="utf-8") as stream:
                    stream.write(tick_line(12000) * 3)
                    model_line = (
                        "[INFO] HumanLike model metrics: workers=1/1 active=0, queue_depth=0, "
                        "failures=0, handler_exceptions=0, provider_exceptions=0, rejected_full=0, expired=0, queue_max_depth=3, queue_capacity=1024, result_mailbox_dropped=0, "
                        "advisory_depth=0, advisory_dropped_full=0, advisory_expired=0, "
                        "advisory_rejected=0, queue_wait_samples=3, queue_wait_p50_us=100, "
                        "queue_wait_p95_us=200, queue_wait_p99_us=300, provider_latency_samples=3, "
                        "provider_latency_p50_us=500, provider_latency_p95_us=1000, "
                        "provider_latency_p99_us=1500, end_to_end_samples=3, "
                        "end_to_end_p50_us=600, end_to_end_p95_us=1200, end_to_end_p99_us=1800\n"
                    )
                    stream.write(model_line * 3)
                return result

            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test",
                    "phase_config": {"workers": 1}, "ollama": {"installed": True},
                }):
                    with patch.object(runner, "capture", side_effect=capture_and_append):
                        report = runner.run_phase(
                            pid=123, log_path=log, config_path=config, phase="A2-model",
                            bots=10, duration=600, interval=1, output_dir=output,
                            ollama_url="http://127.0.0.1:11434", baseline_report=baseline,
                            commit_sha="abc123", core_sha="core123",
                        )
            self.assertTrue(report["acceptance_pass"])
            self.assertEqual(report["baseline_comparison"]["tick_p95_regression_pct"], 20.0)

    def test_a2_rejects_wrong_bot_count_baseline(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            baseline = root / "a1.json"
            baseline.write_text(json.dumps({
                "phase": "A1-no-model", "online_bots": 9, "host": HOST,
            }), encoding="utf-8")
            (root / "log").write_text("", encoding="utf-8")
            (root / "config").write_text("config", encoding="utf-8")
            with patch.object(runner.sys, "platform", "linux"):
                with patch.object(runner, "run_preflight", return_value={
                    "host": HOST, "platform": "Linux-test", "phase_config": {},
                    "ollama": None,
                }):
                    with patch.object(runner, "capture", side_effect=fake_capture):
                        with self.assertRaisesRegex(ValueError, "Bot count must match"):
                            runner.run_phase(
                                pid=123, log_path=root / "log", config_path=root / "config",
                                phase="A2-model", bots=10, duration=1, interval=1,
                                output_dir=root / "out", ollama_url="http://127.0.0.1:11434",
                                baseline_report=baseline, commit_sha=None, core_sha=None,
                            )


if __name__ == "__main__":
    unittest.main()
