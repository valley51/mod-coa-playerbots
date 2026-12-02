# P0-A5 — Persistent HumanLike Relationship Network

## Status

Implemented additively on `feature/humanlike-ai-p0-a`. This milestone adds a bounded, directed relationship cache, a pure scoring/decay policy, persistence in the Character database, and narrow read-only influence on existing help/party selection. It does not create unsolicited whispers or party invites and does not change the underlying group or combat mechanics.

## Data model

A relationship is a directed edge `bot_guid -> other_guid`. A reciprocal edge is created only when a real event is observed from the other bot's perspective; the system never assumes friendship is reciprocal.

Stored fields:
- affinity, trust and conflict scores, each bounded to 0..100;
- total, positive and negative interaction counts;
- first and last interaction timestamps;
- last decay timestamp;
- last event type.

Relationship tiers are derived, not persisted:
- Unknown: no observed interaction.
- Acquaintance: at least one interaction.
- Familiar: at least five interactions or affinity >= 8.
- Friend: trust >= 15 and affinity >= 15.
- Trusted: trust >= 40 and affinity >= 30.
- Rival: conflict >= 30 and conflict > trust.

The thresholds are pure policy constants in `RelationshipPolicy.h` and are covered by standalone tests.

## Event scoring

Only confirmed interaction events affect relationship scores. Proximity, shared map, common quest availability and encounter targeting do not create affinity.

| Event | Affinity | Trust | Conflict | Notes |
|---|---:|---:|---:|---|
| PlayerHelped | +4 | +5 | 0 | bot helped another player |
| PlayerWasHelped | +3 | +4 | 0 | bot was helped |
| PartyFormed | +3 | +2 | 0 | each participant records its own directed edge |
| ResurrectionAttempted | +1 | +1 | 0 | cast accepted; not proof the target completed resurrection |
| PartyDisbanded | +1 | 0 | 0 | normal completion/expiry is not treated as betrayal |
| PvPConflict | 0 | 0 | +5 | recorded for both bot perspectives when a bot is killer or victim |

Counts are coalesced safely; event payload values and occurrence counts remain separate. Scores saturate at 100.

## Cache and scale limits

- Global relationship cache: 65,536 directed edges.
- Per-bot cache: 64 directed edges.
- Startup restore: latest 65,536 edges.
- Per-bot top relationship query: at most the requested count; intended default is 16.
- Eviction is oldest-first within a bot and then globally; insertion-order metadata is compacted when stale entries exceed twice the global cache capacity.
- Relationship cache locks are held only for bounded in-memory operations. No core API or database call is made while holding the relationship mutex.

The 65,536 global cap corresponds to a design budget of up to 64 cached relations per each of 1,024 bots. It is a memory bound, not a verified 1,000-bot capacity claim. Relationship scores decay one point per seven days; fully decayed edges are hidden from top-N social recommendations, and zero-score database rows inactive for two years are pruned.

## Decay

Affinity, trust and conflict each move one point toward zero per seven days without a new interaction. Decay:
- is applied incrementally to the in-memory cache in batches of at most 128 records per minute;
- is also persisted by the hourly CharacterDatabase maintenance transaction;
- advances `last_decay_at_ms` by whole seven-day intervals, preserving partial elapsed time;
- never converts an ordinary party disband into conflict;
- fully decayed relationships are omitted from top-N social recommendations;
- zero-score rows with no interaction for two years are pruned during hourly maintenance.

## Runtime integration and safety

- `WorldSocial::TryAssist`: after `SocialRules::ShouldAssist` has passed all existing faction, tag/loot-credit, target, health, level and distance gates, remembered affinity/trust/conflict adjusts only the bounded willingness roll (-15..+15 percentage points).
- `WorldParties::TryForm`: after the existing bot-only, same-faction, shared-quest, level, distance, role and group checks, the leader's directed relationship adjusts candidate ranking (-12..+12). The candidate bot's own directed relationship adjusts its consent roll (-15..+15). Existing invitation acceptance and core group rules remain authoritative.
- `BotWorldScript::OnPlayerRewardKillRewarder`: actual PvP kills involving a bot create directed conflict events for the bot side(s).
- No real player is pulled into a temporary party; no party invitation, whisper or combat action is issued by the relationship layer.
- Relationship reads are optional. With the memory feature disabled or no relationship row found, the existing behavior is unchanged.

## Database migration and rollout

New migration:
`dist/sql/2026_12_02_02_humanlike_relationship_store.sql`

Apply in order:
1. Back up the Character database.
2. Apply `2026_12_02_01_humanlike_memory_ledger.sql`.
3. Apply `2026_12_02_02_humanlike_relationship_store.sql`.
4. Only then set `CoaBots.HumanLike.Memory.Enable = 1`.

The shipped config remains disabled by default. The relationship table is additive and does not modify core-owned tables or existing PlayerSettings.

## Tests and verification

- `humanlike_relationship_tests.cpp`: event scoring, classification, directed asymmetry, time decay, party-disband neutrality, PvP conflict, proximity non-inference and per-bot cache eviction.
- `humanlike_memory_ledger_stub_tests.cpp`: relationship edge appears in the ledger's relationship query cache after a real social event.
- Both suites are included in `tools/run_training_tests.py` and `.github/workflows/humanlike-tests.yml`.
- GitHub Actions run `46787499219` passed at commit `26f9981c728292f11df5c781ed67fc9f2d235c31`: six standalone HumanLike policy/cache suites, the MemoryLedger stub integration compile/run, open-world pure logic regression tests and Python report tests.
- The CI validates pure C++ policy/cache logic and the ledger stub contract. It does not replace the actual CoA core build, a live Character DB migration/restart test, or a 1,000+ bot server soak.

## Remaining validation gates

- Compile the complete module against the exact production CoA core revision.
- Apply both SQL migrations on a disposable Character DB; verify fresh install, repeated migration and upgrade from existing data.
- Restart worldserver and verify relation cache restore.
- Test DB outage/retry/shutdown behavior.
- Compare help and party decisions with memory feature disabled vs enabled; prove no safety-gate bypass.
- Run 100/300/500/1,000/1,500 bot load tests and record world tick p50/p95/p99, DB write rate, cache size and memory.
