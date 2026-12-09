from __future__ import annotations

import csv
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.analyze_worldserver_load import build_report, main, parse_log, parse_resource_csv


class AnalyzeWorldserverLoadTests(unittest.TestCase):
    def test_parse_tick_and_model_windows(self):
        log = """
[INFO] Bot WorldScript update latency (last 8192 samples, overwritten=0): min=800us p50=2100us p95=12000us p99=28000us max=40000us online_bots=10
[INFO] HumanLike model metrics: workers=1/1 active=0, queue_depth=0, rejected_full=0, expired=0, queue_max_depth=5, queue_capacity=1024, queued=5, coalesced=0, cache_hits=0, completed=5, success=5, failures=0, invalid=0, cancelled=0, result_mailbox_depth=0, result_mailbox_dropped=0, delivered=5, invalidated=0, handler_exceptions=0, advisory_depth=0, advisory_stored=5, advisory_consumed=5, advisory_replaced=0, advisory_dropped_full=0, advisory_expired=0, advisory_rejected=0, queue_wait_samples=5, queue_wait_p50_us=100, queue_wait_p95_us=200, queue_wait_p99_us=300, provider_latency_samples=5, provider_latency_p50_us=500, provider_latency_p95_us=1000, provider_latency_p99_us=1500, end_to_end_samples=5, end_to_end_p50_us=600, end_to_end_p95_us=1200, end_to_end_p99_us=1800
"""
        parsed = parse_log(log)
        self.assertEqual(len(parsed["tick_windows"]), 1)
        self.assertEqual(parsed["tick_windows"][0]["p95"], 12000)
        self.assertEqual(parsed["tick_windows"][0]["p99"], 28000)
        self.assertEqual(parsed["tick_windows"][0]["online_bots"], 10)
        report = build_report(log, {}, 10, "A2-model")
        self.assertTrue(report["checks"]["bot_count_metrics_present"])
        self.assertTrue(report["checks"]["bot_count_consistent_across_windows"])
        self.assertTrue(report["checks"]["bot_count_matches_operator_argument"])
        self.assertEqual(report["online_bots_observed"], [10])
        mismatched = build_report(log, {}, 11, "A2-model")
        self.assertFalse(mismatched["checks"]["bot_count_matches_operator_argument"])
        unstable_log = log + "[INFO] Bot WorldScript update latency (last 8192 samples, overwritten=0): min=800us p50=2100us p95=12000us p99=28000us max=40000us online_bots=11\n"
        unstable = build_report(unstable_log, {}, 10, "A2-model")
        self.assertFalse(unstable["checks"]["bot_count_consistent_across_windows"])
        self.assertFalse(unstable["checks"]["bot_count_matches_operator_argument"])
        self.assertEqual(len(parsed["model_windows"]), 1)
        self.assertEqual(parsed["model_windows"][0]["success"], 5)
        self.assertEqual(parsed["model_windows"][0]["handler_exceptions"], 0)
        self.assertEqual(parsed["model_windows"][0]["advisory_consumed"], 5)
        self.assertEqual(parsed["model_windows"][0]["provider_latency_p95_us"], 1000)
        report = build_report(log, {}, 10, "A2-model")
        self.assertEqual(report["model_summary"]["provider_latency_samples"], 5)
        self.assertEqual(report["model_summary"]["queue_wait_p95_us"], 200)
        self.assertEqual(report["model_summary"]["end_to_end_p99_us"], 1800)
        self.assertTrue(report["checks"]["provider_latency_metrics_present"])
        self.assertEqual(report["model_summary"]["request_queue_capacity"], 1024)
        self.assertEqual(report["model_summary"]["max_request_queue_depth"], 5)
        self.assertEqual(report["model_summary"]["request_queue_rejections"], 0)
        self.assertTrue(report["checks"]["request_queue_never_exceeded_capacity"])
        self.assertTrue(report["checks"]["request_queue_rejections_zero"])
        rejected_log = log.replace("rejected_full=0", "rejected_full=1")
        rejected_report = build_report(rejected_log, {}, 10, "L3-250")
        self.assertFalse(rejected_report["checks"]["request_queue_rejections_zero"])

    def test_resource_csv_summary(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "resources.csv"
            with path.open("w", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream)
                writer.writerow(["elapsed_s", "cpu_pct", "rss_mb"])
                for i in range(1, 101):
                    writer.writerow([i, i, i * 2])
            summary = parse_resource_csv(path)
        self.assertEqual(summary["samples"], 100)
        self.assertEqual(summary["cpu_p95_pct"], 95)
        self.assertEqual(summary["rss_p95_mb"], 190)
        self.assertEqual(summary["rss_max_mb"], 200)

    def test_linux_resource_csv_includes_host_and_cgroup_metrics(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "linux-resources.csv"
            path.write_text(
                "elapsed_s,cpu_pct,cpu_cores,cpu_host_pct,rss_mb,cgroup_memory_current_mb,cgroup_memory_limit_mb\n"
                "1,150,1.5,18.75,512,600,2048\n"
                "2,200,2.0,25.00,520,620,2048\n",
                encoding="utf-8",
            )
            summary = parse_resource_csv(path)
        self.assertEqual(summary["cpu_avg_pct"], 175.0)
        self.assertEqual(summary["cpu_host_avg_pct"], 21.875)
        self.assertEqual(summary["cpu_host_p95_pct"], 25.0)
        self.assertEqual(summary["cgroup_memory_current_max_mb"], 620.0)
        self.assertEqual(summary["cgroup_memory_limit_max_mb"], 2048.0)

    def test_resource_csv_rejects_non_finite_samples(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "bad.csv"
            path.write_text("elapsed_s,cpu_pct,rss_mb\n1,nan,100\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "invalid CPU/RSS"):
                parse_resource_csv(path)
    def test_report_flags_missing_logs_and_exceptions(self):
        report = build_report(
            "[INFO] Bot WorldScript update latency (last 10 samples, overwritten=0): min=1us p50=2us p95=60000us p99=120000us max=150000us\n"
            "[INFO] HumanLike model metrics: workers=1/1 active=0, queue_depth=2, queued=10, coalesced=0, cache_hits=0, completed=8, success=7, failures=1, invalid=0, cancelled=0, result_mailbox_depth=0, result_mailbox_dropped=0, delivered=8, invalidated=0, handler_exceptions=1, advisory_depth=1, advisory_stored=7, advisory_consumed=6, advisory_replaced=0, advisory_dropped_full=0, advisory_expired=0, advisory_rejected=0",
            {"samples": 10, "cpu_avg_pct": 30.0, "cpu_p95_pct": 40.0,
             "cpu_max_pct": 50.0, "rss_avg_mb": 100.0, "rss_p95_mb": 110.0,
             "rss_max_mb": 120.0},
            10, "A3-social",
        )
        self.assertEqual(report["online_bots"], 10)
        self.assertEqual(report["phase"], "A3-social")
        self.assertFalse(report["checks"]["tick_p95_below_50ms"])
        self.assertFalse(report["checks"]["tick_p99_below_100ms"])
        self.assertFalse(report["checks"]["handler_exceptions_zero"])
        self.assertFalse(report["checks"]["provider_failures_zero"])

    def test_report_uses_worst_window_and_cumulative_counters(self):
        log = (
            "[INFO] Bot WorldScript update latency (last 8192 samples, overwritten=0): min=1us p50=2us p95=10000us p99=20000us max=30000us\n"
            "[INFO] Bot WorldScript update latency (last 8192 samples, overwritten=2): min=1us p50=2us p95=60000us p99=120000us max=150000us\n"
            "[INFO] HumanLike model metrics: queue_depth=0, failures=0, result_mailbox_dropped=0, handler_exceptions=0, advisory_depth=0, advisory_dropped_full=0, advisory_expired=0, advisory_rejected=0\n"
            "[INFO] HumanLike model metrics: queue_depth=2, failures=1, result_mailbox_dropped=1, handler_exceptions=1, advisory_depth=3, advisory_dropped_full=0, advisory_expired=1, advisory_rejected=0"
        )
        report = build_report(log, {"cpu_p95_pct": 20.0, "rss_p95_mb": 100.0}, 10, "A3-social")
        self.assertEqual(report["tick_summary"]["worst_p95_us"], 60000)
        self.assertEqual(report["tick_summary"]["overwritten_samples_total"], 2)
        self.assertEqual(report["model_summary"]["max_request_queue_depth"], 2)
        self.assertEqual(report["model_summary"]["max_advisory_inbox_depth"], 3)
        self.assertFalse(report["checks"]["tick_p95_below_50ms"])
        self.assertFalse(report["checks"]["tick_sample_overwrites_zero"])
        self.assertFalse(report["checks"]["provider_failures_zero"])
        self.assertFalse(report["checks"]["handler_exceptions_zero"])
        self.assertFalse(report["checks"]["result_mailbox_drops_zero"])
        self.assertFalse(report["checks"]["advisory_drops_zero"])

    def test_a1_no_model_phase_does_not_require_model_metrics(self):
        log = "[INFO] Bot WorldScript update latency (last 8192 samples, overwritten=0): min=1us p50=2us p95=10000us p99=20000us max=30000us"
        report = build_report(log, {"cpu_p95_pct": 20.0}, 10, "A1-no-model")
        self.assertTrue(report["checks"]["tick_metrics_present"])
        self.assertFalse(report["checks"]["model_metrics_present"])
        self.assertFalse(report["checks"]["model_metrics_required"])
        self.assertTrue(report["checks"]["handler_exceptions_zero"])
        self.assertTrue(report["checks"]["provider_failures_zero"])
        self.assertTrue(report["checks"]["model_runtime_phase_configuration_valid"])
    def test_cli_compares_against_a1_baseline_report(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            log = root / "server.log"
            resources = root / "resources.csv"
            baseline = root / "a1.json"
            output = root / "a2.json"
            log.write_text(
                "[INFO] Bot WorldScript update latency (last 8192 samples, overwritten=0): min=1us p50=2us p95=12000us p99=20000us max=30000us\n"
                "[INFO] HumanLike model metrics: queue_depth=0, failures=0, result_mailbox_dropped=0, handler_exceptions=0, advisory_depth=0, advisory_dropped_full=0, advisory_expired=0, advisory_rejected=0\n",
                encoding="utf-8",
            )
            resources.write_text("elapsed_s,cpu_pct,rss_mb\n1,30,120\n2,40,130\n", encoding="utf-8")
            baseline.write_text(
                '{"phase":"A1-no-model","tick_summary":{"worst_p95_us":10000},"resource":{"cpu_p95_pct":20.0,"rss_p95_mb":100.0}}',
                encoding="utf-8",
            )
            argv = ["analyze", "--log", str(log), "--resources", str(resources),
                    "--bots", "10", "--phase", "A2-model", "--baseline-report",
                    str(baseline), "--output", str(output)]
            with patch("sys.argv", argv):
                self.assertEqual(main(), 0)
            report = __import__("json").loads(output.read_text(encoding="utf-8"))
            self.assertEqual(report["baseline_comparison"]["phase"], "A1-no-model")
            self.assertAlmostEqual(report["baseline_comparison"]["tick_p95_regression_pct"], 20.0)
            self.assertTrue(report["checks"]["tick_p95_regression_below_20pct"])
            self.assertEqual(report["baseline_comparison"]["cpu_p95_delta_pct_points"], 20.0)
            self.assertEqual(report["baseline_comparison"]["rss_p95_delta_mb"], 30.0)
    def test_reject_negative_bot_count(self):
        with self.assertRaises(ValueError):
            build_report("", {}, -1, "invalid")


if __name__ == "__main__":
    unittest.main()
