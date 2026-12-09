from __future__ import annotations

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]


class BotWorldSocialChatIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.world_script = (ROOT / "module/src/BotWorldScript.cpp").read_text(encoding="utf-8")
        cls.config = (ROOT / "module/conf/mod_coa_playerbots.conf.dist").read_text(encoding="utf-8")

    def test_numeric_pending_guid_is_never_treated_as_object_guid(self):
        self.assertNotIn("pending.playerGuid.GetCounter()", self.world_script)
        self.assertNotIn("pending.botGuid.GetCounter()", self.world_script)
        self.assertIn("Forget(pending.playerGuid);", self.world_script)
        self.assertIn("Forget(pending.botGuid);", self.world_script)

    def test_requeued_items_are_not_reprocessed_in_same_world_tick(self):
        self.assertIn("pendingAtStart", self.world_script)
        self.assertIn("GlobalSocialChatPendingQueue().Size()", self.world_script)
        self.assertIn("processed < pendingAtStart", self.world_script)

    def test_model_completion_is_stored_and_consumed_on_world_thread(self):
        self.assertIn("GlobalModelAdvisoryInbox().Store(", self.world_script)
        self.assertIn("GlobalModelRuntime().Update(", self.world_script)
        self.assertIn("GlobalSocialDialogueConsumer().TryConsume(", self.world_script)
        self.assertLess(
            self.world_script.index("GlobalModelRuntime().Update("),
            self.world_script.index("ProcessPendingHumanChatResponses();"),
        )

    def test_player_hook_does_not_queue_raw_chat_or_player_pointers(self):
        start = self.world_script.index("void OnPlayerAfterChat(")
        end = self.world_script.index("void OnPlayerLogout(", start)
        callback = self.world_script[start:end]
        self.assertIn("ClassifyHumanChat(message)", callback)
        self.assertIn("DetectHumanChatLocale(message)", callback)
        self.assertIn("pending.playerGuid = player->GetGUID().GetCounter()", callback)
        self.assertNotIn("pending.message", callback)
        self.assertNotIn("pending.player = ", callback)
        self.assertNotIn("contextJson", callback)

    def test_world_tick_latency_metrics_use_bounded_window_and_log_percentiles(self):
        self.assertIn("TickLatencyWindow", self.world_script)
        self.assertIn("_worldTickLatency.Add(", self.world_script)
        self.assertIn("_worldTickLatency.Snapshot()", self.world_script)
        self.assertIn("overwritten={}): min={}us p50={}us p95={}us p99={}us", self.world_script)
        header = (ROOT / "module/src/humanlike/TickLatencyWindow.h").read_text(encoding="utf-8")
        self.assertIn("CAPACITY = 8192", header)
        self.assertIn("void Add(std::uint64_t durationUs)", header)

    def test_default_local_timeout_has_margin_for_observed_cpu_inference(self):
        self.assertIn("CoaBots.HumanLike.Model.TimeoutMs = 10000", self.config)
        self.assertIn('"CoaBots.HumanLike.Model.TimeoutMs", 10000)', self.world_script)


if __name__ == "__main__":
    unittest.main()
