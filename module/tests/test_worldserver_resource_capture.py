from __future__ import annotations

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / ".."))

from tools.capture_worldserver_resources import parse_ps_output, percentile, summarize


class WorldserverResourceCaptureTests(unittest.TestCase):
    def test_parse_ps_cpu_and_rss(self):
        cpu, rss = parse_ps_output("125.4 1048576\n")
        self.assertAlmostEqual(cpu, 125.4)
        self.assertAlmostEqual(rss, 1024.0)

    def test_reject_invalid_ps_output(self):
        for output in ("", "not-a-number 10", "-1 10", "nan 10", "1 -10"):
            with self.subTest(output=output):
                with self.assertRaises(ValueError):
                    parse_ps_output(output)

    def test_percentiles_and_summary(self):
        values = [float(x) for x in range(1, 101)]
        self.assertEqual(percentile(values, 50), 50.0)
        self.assertEqual(percentile(values, 95), 95.0)
        self.assertEqual(percentile(values, 99), 99.0)
        summary = summarize([(float(x), float(x * 2)) for x in range(1, 101)])
        self.assertEqual(summary["samples"], 100.0)
        self.assertEqual(summary["cpu_p95_pct"], 95.0)
        self.assertEqual(summary["rss_p95_mb"], 190.0)
        self.assertEqual(summary["cpu_max_pct"], 100.0)

    def test_empty_summary_is_safe(self):
        summary = summarize([])
        self.assertEqual(summary["samples"], 0.0)
        self.assertEqual(summary["cpu_max_pct"], 0.0)


if __name__ == "__main__":
    unittest.main()
