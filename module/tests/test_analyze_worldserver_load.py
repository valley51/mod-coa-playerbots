from __future__ import annotations

import csv
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.analyze_worldserver_load import build_report, parse_log, parse_resource_csv


class AnalyzeWorldserverLoadTests(unittest.TestCase):
    def test_parse_tick_and_model_windows(self):
        log = """
[INFO] World tick latency (last 8192 samples, overwritten=0): min=800us p50=2100us p95=12000us p99=28000us max=40000us
[INFO] HumanLike model metrics: workers=1/1 active=0, queue_depth=0, queued=5, coalesced=0, cache_hits=0, completed=5, success=5, failures=0, invalid=0, cancelled=0, result_mailbox_depth=0, result_mailbox_dropped=0, delivered=5, invalidated=0, handler_exceptions=0, advisory_depth=0, advisory_stored=5, advisory_consumed=5, advisory_replaced=0, advisory_dropped_full=0, advisory_expired=0, advisory_rejected=0
"""
        parsed = parse_log(log)
        self.assertEqual(len(parsed["tick_windows"]), 1)
        self.assertEqual(parsed["tick_windows"][0]["p95"], 12000)
        self.assertEqual(parsed["tick_windows"][0]["p99"], 28000)
        self.assertEqual(len(parsed["model_windows"]), 1)
        self.assertEqual(parsed["model_windows"][0]["success"], 5)
        self.assertEqual(parsed["model_windows"][0]["handler_exceptions"], 0)
        self.assertEqual(parsed["model_windows"][0]["advisory_consumed"], 5)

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

    def test_resource_csv_rejects_non_finite_samples(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "bad.csv"
            path.write_text("elapsed_s,cpu_pct,rss_mb\\n1,nan,100\\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "invalid CPU/RSS"):
                parse_resource_csv(path)
    def test_report_flags_missing_logs_and_exceptions(self):
        report = build_report(
            "[INFO] World tick latency (last 10 samples, overwritten=0): min=1us p50=2us p95=60000us p99=120000us max=150000us\n"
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
            "[INFO] World tick latency (last 8192 samples, overwritten=0): min=1us p50=2us p95=10000us p99=20000us max=30000us\\n"
            "[INFO] World tick latency (last 8192 samples, overwritten=2): min=1us p50=2us p95=60000us p99=120000us max=150000us\\n"
            "[INFO] HumanLike model metrics: queue_depth=0, failures=0, result_mailbox_dropped=0, handler_exceptions=0, advisory_depth=0, advisory_dropped_full=0, advisory_expired=0, advisory_rejected=0\\n"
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
        log = "[INFO] World tick latency (last 8192 samples, overwritten=0): min=1us p50=2us p95=10000us p99=20000us max=30000us"
        report = build_report(log, {"cpu_p95_pct": 20.0}, 10, "A1-no-model")
        self.assertTrue(report["checks"]["tick_metrics_present"])
        self.assertTrue(report["checks"]["model_metrics_present"])
        self.assertTrue(report["checks"]["handler_exceptions_zero"])
        self.assertTrue(report["checks"]["provider_failures_zero"])
        self.assertTrue(report["checks"]["model_runtime_was_off_for_phase"])
    def test_reject_negative_bot_count(self):
        with self.assertRaises(ValueError):
            build_report("", {}, -1, "invalid")


if __name__ == "__main__":
    unittest.main()
