# P0-A4-B — HumanLike Memory Ledger

## Status

Implemented on `feature/humanlike-ai-p0-a` as an additive milestone. Runtime capture is wired, durable persistence is asynchronous, and SQL schema is delivered as a separate migration. The subsystem is deliberately opt-in until the migration is applied.

## Event capture map

| Event | Source | Recorded payload |
|---|---|---|
| TaskStarted | `WorldBrain::StartTask` | quest ID, objective index |
| TaskCompleted | `WorldBrain::EndTask` | quest ID, task duration |
| TaskFailed | `WorldBrain::EndTask` | quest ID, failure reason |
| QuestAccepted | `PlayerScript::OnPlayerQuestAccept` | quest ID |
| QuestCompleted | `PlayerScript::OnPlayerCompleteQuest` | quest ID |
| QuestAbandoned | `PlayerScript::OnPlayerQuestAbandon` | quest ID |
| Death | `PlayerScript::OnPlayerJustDied` | map ID |
| DungeonEntered | `PlayerScript::OnPlayerMapChanged` | dungeon/raid map ID |
| BossAttempt | `PlayerScript::OnPlayerEnterCombat` | boss creature entry |
| BossCleared | `PlayerScript::OnPlayerRewardKillRewarder` | boss entry, dungeon flag |
| ResurrectionAttempted | `WorldSocial::TryResurrect` | target GUID after the cast is accepted |
| Resurrected | `PlayerScript::OnPlayerResurrect` | completed revive of this bot |
| PlayerWasHelped | `WorldSocial` / `PlayerScript::OnPlayerResurrect` | helper GUID when known, otherwise 0 |
| PlayerHelped | `WorldSocial::TryAssist` | helped player GUID, attacker entry |
| PlayerWasHelped | `WorldSocial` | helper GUID (only when recipient is also a bot) |
| PartyFormed | `WorldParties::TryForm` | peer GUID and quest ID |
| PartyDisbanded | `WorldParties::EndParty/DropMember` | peer GUID and quest ID |
| EncounterStarted | `WorldEncounterDirector::CommitEncounter` | encounter type, target player GUID |
| EncounterResolved | `WorldEncounterDirector::FinalizeEncounter` | encounter type, stop reason |

All producers submit compact numeric DTOs. No player names, chat text, model prompts, session pointers or world-object pointers are persisted.

## Runtime architecture

- `MemoryEventQueue` is bounded (16,384 global / 32 per bot by default), coalesces duplicate event keys, and is mutex-protected for map-thread PlayerScript producers.
- `MemoryLedger::Record` updates a bounded 32-event per-bot short-term cache and queues the event.
- `MemoryLedger::Update` runs from `WorldScript::OnUpdate`, drains at most 128 events per batch, and enqueues `CharacterDatabase.AsyncCommitTransaction`.
- Transaction completion callbacks are polled on the world update path. Failed batches are requeued with at most five retries; the queue remains bounded.
- Long-term summaries are upserted by (bot GUID, event type, other GUID, subject ID), storing occurrence count, first/last timestamps and last numeric value.
- Startup restores recent events and summary aggregates using bounded startup-only SELECTs. Normal world ticks never perform synchronous SQL.
- Shutdown drains bounded batches and waits up to three seconds for already-asynchronous transactions; if the deadline expires it logs remaining queue/transaction counts.

## Database migration and activation

1. Back up the Character database.
2. Apply `dist/sql/2026_12_02_01_humanlike_memory_ledger.sql` to the Character database.
3. Apply `dist/sql/2026_12_02_02_humanlike_relationship_store.sql` to the Character database.
4. Add/merge these settings into the active module config:
   ```ini
   CoaBots.HumanLike.Memory.Enable = 1
   CoaBots.HumanLike.Memory.EventRetentionDays = 30
   CoaBots.HumanLike.Memory.SummaryRetentionDays = 365
   ```
5. Restart worldserver. The ledger loads recent events, long-term summaries and bounded relationship edges during startup.
6. Verify the initialization log and then inspect the Character database tables after bots produce events.

The shipped default is `Enable = 0` intentionally. Do not enable before applying the SQL migration. No existing character tables or PlayerSettings slots are modified. P0-A5 relationship scoring, decay and safety-gated runtime integration are documented in `P0-A5-RELATIONSHIP-NETWORK.md`.

## Retention

- Detailed episodic events: 30 days by default, configurable 1–365 days.
- Aggregated long-term summaries: 365 days by default, configurable 30–3650 days.
- Retention cleanup is enqueued asynchronously once per hour.
- Short-term cache: most recent 32 events per bot.
- Startup restore: latest 163,840 detailed events and 262,144 summary rows (bounded).

## Failure and safety behavior

- Database writes are asynchronous; no synchronous SQL write occurs in BotAI, WorldBrain, WorldSocial, WorldParties, WorldEncounterDirector or PlayerScript event producers.
- Event queue and recent cache are mutex-protected for map-thread callbacks.
- Queue overflow coalesces or drops Low-priority events; High/Critical events can evict only Low-priority entries. High/Critical events are not evicted.
- Failed transactions retry up to five times, then emit an error and discard the exhausted in-memory event. A process crash before a transaction is accepted/completed can still lose queued events; this is not a write-ahead log.
- Startup SELECTs are synchronous but occur once during world startup, not in the per-tick path.
- The three-second shutdown wait is only for outstanding asynchronous commits after the world loop has stopped.

## Verification status

- Static source/API mapping completed against the repository and the linked CoA core's DatabaseWorkerPool API.
- The pure MemoryEventQueue test verifies payload/occurrence coalescing. `humanlike_memory_ledger_stub_tests.cpp` compiles `MemoryLedger.h` against narrow mock core DB/config headers and exercises queue → async transaction callback → long-term summary update. GitHub Actions workflow (`.github/workflows/humanlike-tests.yml`) runs six standalone HumanLike C++ suites, `world_logic_tests`, and Python report regressions. Workflow run `46712119665` passed at commit `e2def8f9b2ff9de718dc879b626c5e56eb32ecc3`. The stub test validates C++ syntax and the callback contract only; it does not replace compilation against the actual CoA core or a live Character DB.
- Full module compile, MSVC test runner, migration execution, restart test, DB outage test and live 1,000+ bot soak have not been run in this GitHub-only development session. Do not claim these are passing.
