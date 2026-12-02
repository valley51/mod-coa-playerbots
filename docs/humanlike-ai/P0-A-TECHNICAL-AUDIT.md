# HumanLike AI P0-A — Repository Audit & Incremental Architecture

**Repository:** valley51/mod-coa-playerbots  
**Audit baseline:** `master` @ `bd5bfd4c77ec3c56b6199cb73957158bace00c90`  
**Working branch:** `feature/humanlike-ai-p0-a`  
**Decision:** Full AI player ecosystem; C++ real-time decisions + optional local model + GPT/Claude assistance; design target 1,000+ concurrently online bots.

## 1. Scope and safety boundary

This is a design/audit milestone, not a rewrite. The existing module remains the runtime chassis. P0-A adds a bounded HumanLike layer through narrow interfaces and new files. It must not replace BotAI, WorldBrain, BotMovement, WorldSocial, Dialogue, WorldEncounterDirector, BotEconomy, or the current CoA fake-session Player implementation.

No existing source, SQL, config, test, workflow, or documentation file is to be overwritten by this milestone. New implementation must be additive. Existing profile values and existing character data must remain readable. Database migrations must be forward-only and idempotent where the project's migration conventions allow.

## 2. Confirmed repository baseline

- Default branch is `master`; repository is public and the linked GitHub identity has push/admin permissions.
- The audit branch was created from `master`; no change was made to `master`.
- Existing module is a real Player-based bot implementation using a null-socket WorldSession; preserve this architecture.
- README describes 21 CoA custom classes, data-driven combat, group/LFG/BG, leveling, professions, guild, economy and client addon features.
- Existing tests include combat decision, encounter, locomotion, map service, world logic, gear policy, spell resolver and training data coverage.
- This audit was performed against repository source and documentation. No live production server, database, profiler, 1,000-bot soak test, or build environment was available in this audit. Therefore 1,000+ concurrency is a design target, not a verified capacity claim.

## 3. Existing code map and reuse contract

| Capability | Existing source | Current responsibility | HumanLike integration |
|---|---|---|---|
| Bot lifecycle / scheduling | `module/src/BotMgr.cpp`, `BotMgr.h` | Session lifecycle, global update, per-bot AI cadence | Add bounded scheduler hook; do not add another per-frame loop |
| Combat decisions | `module/src/BotAI.cpp`, `engine/ActionEvaluator.cpp`, `engine/SpecStrategyRegistry.*`, role engines | Real-time target/action selection and execution | Pass immutable personality modifiers into existing scoring context |
| Persona seed/profile | `BotAI.cpp` `BotPersonality`, `EnsurePersonality`, `MakeWorldPersona` | Six archetypes, quest/gather/fish/grind/patience/sociability, deterministic seed | Extend/migrate existing profile; do not create a competing profile |
| World planning | `world/WorldBrain.cpp`, `WorldPlanner.cpp`, `WorldExecutor.cpp`, `WorldBrainState.h` | Goals, task phases, task persistence while online, travel, questing, breaks | Add a policy adapter that proposes preferences, not movement commands |
| World scoring | `world/WorldUtility.h`, `WorldBrainConfig.*` | Pure utility scoring and per-bot jitter | Reuse as baseline; add bounded personality bias |
| Movement ownership | `BotMovement.*`, `BotMovementPrimitives.h`, `BotMovementStateStore.h` | Movement request ownership, navigation, stuck recovery | HumanLike may request intent only; movement still goes through owner/token APIs |
| Social assist / resurrection | `world/WorldSocial.*`, `world/SocialRules.h` | Helps a tagged friendly player/bot and resurrects nearby allies | Add relationship-aware weights after existing loot/credit/faction safety gates |
| Temporary parties | `world/WorldParties.*` | Temporary bot parties based on shared quest work | Reuse group lifecycle; add persistent affinity and invitation policy |
| Dialogue | `dialogue/BotDialogueManager.*`, `DialogueSelector.h`, `DialogueMemory.h` | Semantic dialogue beats, localization, personality-weighted selection, cooldown and anti-repeat | Add context provider and optional text-generation provider; retain safe curated fallback |
| Dynamic encounters | `world/encounters/WorldEncounterDirector.*`, `EncounterMemory.h` | Ambient/hostile encounters, bounty and nemesis-lite memory, encounter budgets | Reuse event stream; separate relationship memory from encounter TTL state |
| Economy | `BotEconomy.*`, `BotWorldBehavior.*` | Supplies, repairs, vendors, auctions, guild share and trip budgets | Add preference inputs; preserve economy safety limits and dry-run |
| Training/observability | `training/TrainingArenaManager.*`, `tools/combat-intelligence`, `tools/run_training_tests.py`, `tools/training_reports.py` | Combat traces, deterministic training, reports | Extend with humanlike decision trace and population metrics |
| Addon protocol | `BotAddonChat.cpp`, `docs/addon-protocol.md`, `addon/CoABotUI` | Player-to-server bot commands | No protocol change required for P0-A; later expose opt-in inspect/debug only |

### Verified existing behavior worth preserving

1. `BotPersonality` is not wholly ephemeral: `EnsurePersonality` reads/writes versioned `BOT_PROFILE_SETTING` PlayerSettings slots 0–8. It stores archetype, five activity/preferences plus patience/sociability, and seed. New profile fields must be versioned and backward-compatible.
2. `MakeWorldPersona` adapts that profile into `WorldPersona` for WorldBrain. This is the preferred seam for a profile provider.
3. `WorldBrain` already has per-bot deterministic seeded rolls, planner/scan stagger windows, session rhythm and breaks, failure memory, reservations, task phases, and a social layer.
4. `BotMgr::Update` already runs global managers and then iterates online bot sessions. Combat/group/BG bots are configured at 100 ms and idle bots at 250 ms, with GUID-derived initial offsets. Its own source comment says a thousand bots made this loop most of the tick. This is the primary scaling hotspot to measure before adding any new work.
5. `BotEconomy` already uses a slow cadence (default scan interval 600 seconds, two bots per tick, five concurrent trips); do not turn it into a per-bot high-frequency scan.
6. `DialogueMemory` and `WorldBrain::_states` are in-memory state. `EncounterMemoryStore` contains bounty/nemesis-style memory, but it is not a general durable friendship/relationship graph. Do not describe these as complete cross-restart social memory.
7. `ActionEvaluator` already centralizes ability scoring and validation. Do not inject random spell execution outside this validation pipeline.

## 4. P0-A audit findings / gaps

### A. Persona foundation already persists in PlayerSettings — no duplicate persona table

P0-A1 has now added an isolated, header-only adapter DTO at `module/src/humanlike/PersonaProfile.h` and a standalone test at `module/tests/humanlike_persona_tests.cpp`. The adapter reads v1 slots into an in-memory schema-v2 profile, preserves all legacy trait values, derives only new traits deterministically from the existing seed, and does not write PlayerSettings or SQL. The standalone test was compiled with g++ C++20, `-Wall -Wextra -Werror`, and passed. This is a pure adapter milestone, not yet wired into BotAI or the runtime.

Source inspection confirms `BotAI.cpp` uses `BOT_PROFILE_SETTING = "coa.bot_profile"`, `PROFILE_VERSION = 1`, and PlayerSettings slots 0–8 for version, archetype, questing, gathering, fishing, grinding, patience, sociability and seed. `SavePersonality`, `EnsurePersonality` and `MakeWorldPersona` are the current persistence/load/adapter path. This supersedes the initial proposal for `character_bot_persona`: do not create that table in P0-A1. Preserve slots 0–8 exactly; inspect the actual core PlayerSettings key/value limits and persistence implementation before appending versioned fields. A separate persona table requires a demonstrated technical need and explicit review. New missing traits include combat proficiency, risk tolerance, social initiative, economic style, preferred hubs, role identity and controlled trait evolution.

### B. State ownership is distributed

BotAI owns its personality/runtime state; WorldBrain owns task state; Dialogue owns anti-repeat state; encounters own temporary notoriety/nemesis state; economy owns trip state. P0 must not consolidate all of these into one mega-manager. Add a small identity/profile service and event/memory contracts, while each subsystem remains owner of its own execution state.

### C. Persistent social graph gap and P0-A5 implementation

The original audit found no general durable relationship model. P0-A5 now adds a directed bot->other relationship store driven only by observed help, accepted resurrection attempts, temporary party formation/dissolution and PvP conflict events. It does not infer affinity from proximity, shared map or common quest availability.

Implementation:
- `humanlike/RelationshipPolicy.h`: bounded affinity/trust/conflict scoring, relation tiers and seven-day decay.
- `humanlike/RelationshipStore.h`: bounded directed cache (65,536 global / 64 per bot), restore and top-N queries.
- `MemoryLedger.h`: relationship cache update, async upsert in the same event transaction, startup restore and hourly DB decay.
- `2026_12_02_02_humanlike_relationship_store.sql`: additive relationship table.
- `WorldSocial`: relationship bias only adjusts help willingness after existing `SocialRules::ShouldAssist` safety checks.
- `WorldParties`: relationship bias only adjusts ranking/consent after all existing bot-only, same-faction, shared-quest, level, distance and group checks.
- PvP kills involving bots add directed conflict events. Ordinary party dissolution is explicitly neutral, not betrayal.

See `docs/humanlike-ai/P0-A5-RELATIONSHIP-NETWORK.md`. Both memory migration 01 and relationship migration 02 must be applied before enabling the feature. GitHub Actions run `46787784208` passed at commit `cc30feab017226e3e40747c16ed57e2bfd99db29`, including the MemoryLedger stub integration compile/run, covering six standalone HumanLike C++ suites, world logic and Python report tests. Actual core build, live DB migration/restart and scale soak remain pending.

### D. Learning must be bounded and auditable

TrainingArena is useful for offline deterministic evaluation. Runtime learning must not mutate combat strategy weights without guardrails. P0-A should collect outcomes and update bounded per-bot statistics only. Strategy changes should be generated offline, versioned, validated, and explicitly promoted.

### E. Model runtime is an additive asynchronous service, not an AI controller

No complete local-model/GPT/Claude runtime path was confirmed in the inspected core. P0-A defines a provider-neutral async interface and queue contract only. Models must never block world/map threads or directly issue combat/movement/database actions. C++ rules remain authoritative; model outputs are suggestions that pass validation and policy gates.

### E2. P0-A6 asynchronous model provider contract

P0-A6 adds a provider-neutral interface only. `IModelProvider::Generate` is a blocking adapter boundary that may be called only from a dedicated worker, never from World/Map/BotAI/WorldBrain/PlayerScript. Requests and results are compact DTOs; results are text-only and cannot express game actions. The bounded queue supports dedupe, cancellation, bot-scoped TTL cache and a circuit breaker. A strict validator checks task, locale, request ID, lifetime, output byte caps, control/markup and confidence.

P0-A6-B adds `ModelWorkerPool.h` and `ModelResultMailbox.h`: fixed provider-per-worker topology (max 16), bounded world-thread mailbox, request cancellation, provider exception handling, validation, expiry and shutdown clear. The worker pool is still not instantiated or wired to WorldScript; no provider SDK, API key, endpoint or network call is enabled. A synthetic test submits 1,000 unique bot requests through four fake workers and verifies max concurrent provider calls never exceeds four. This is not a live 1,000-bot server benchmark. Provider adapters must enforce deadlines/cooperative cancellation because C++ cannot safely terminate a blocked SDK thread. See `P0-A6-B-MODEL-WORKERS.md`. Existing curated dialogue remains the active fallback. Actual CoA build, local/cloud provider adapters, runtime mailbox integration and end-to-end dialogue tests remain future gates. Existing `AGENTS.md`/architecture docs still describe a handful-of-companions target and need reconciliation with the newer 1,000+ target. See `P0-A6-MODEL-PROVIDER-CONTRACT.md`.

### F. 1,000+ population requires explicit budgets

The current per-bot update cadence is already a known hotspot. HumanLike must be budgeted by tier:
- Tier 0: combat safety, cast validation, movement safety, death handling — existing engine cadence; never deferred behind LLM.
- Tier 1: active task/social decisions — staggered and rate-limited.
- Tier 2: persona drift, economy scans, relationship decay, memory compaction — background batches.
- Tier 3: local/cloud model generation — bounded asynchronous queue with deadlines, cache, deduplication and fallback.

No synchronous SQL per tick; no synchronous network/model call; no unbounded per-bot neighbor scan; no per-tick full profile serialization.

### P0-A2 initial implementation status

Added pointer-free `BehaviorContext.h`, pure `BehaviorPolicy.h`, and `humanlike_behavior_policy_tests.cpp`. Policy outputs bounded multipliers for activity preferences, combat style, social initiative and rest preference. It cannot execute actions or bypass existing safety/validation. The MSVC test runner now includes this suite. `WorldPersona` has been extended additively with the derived traits; `BotAI::MakeWorldPersona` fills them through `GetHumanLikePersona`, and `WorldPlanner` now applies risk-tolerance weighting to dangerous elite objectives via `WorldUtility::ScoreObjective`. Combat style and social multipliers remain advisory and are not yet consumed by ActionEvaluator/WorldSocial.

### P0-A3-C adaptive budget and observability implementation status

Added `humanlike/AdaptiveBudget.h` and `humanlike_adaptive_budget_tests.cpp`. The controller uses an EWMA of measured BotAI-loop wall time and the due ambient queue depth. Sustained overload reduces the optional ambient budget toward a configurable floor; sustained low-cost backlog recovers it gradually. BotMgr now measures the existing bot-loop duration using `steady_clock`, applies the adaptive budget to the AmbientLife queue drain, and can emit periodic scheduler diagnostics when `CoaBots.HumanLike.MetricsLogEnable=1`. New configuration: `AmbientMinBudgetPerTick=8`, `AmbientTargetWorkUs=1500`, `MetricsLogEnable=0`, `MetricsLogIntervalMs=60000`. The standalone adaptive controller test compiled with g++ C++20 and `-Wall -Wextra -Werror` and passed in the implementation environment. Full module build and live load validation remain pending.

### P0-A3 scheduler implementation status

Added `humanlike/DecisionScheduler.h` and `humanlike_scheduler_tests.cpp`. The scheduler is a bounded, pull-based, pointer-free queue keyed by (bot GUID, work kind), with coalescing, due-time ordering, five low/medium-frequency priority classes, per-priority and global dispatch budgets, cancellation on bot logout, queue-full backpressure and metrics. It deliberately excludes combat/movement/emergency work and stores no callbacks or core object pointers. The MSVC test runner includes the new test.

Runtime integration is now present for one low-priority workload: ambient life discovery and the creation of new ambient errands. `BotMgr::Update` schedules one `AmbientActivity` job per bot, drains a configured bounded number per world tick, and marks jobs ready for the next eligible BotAI update. `BotAI::Update` consumes the ready token and passes the allow-new-work gate to `UpdateSoloWorld`; `BotWorldBehavior::UpdateBeforeSolo` still advances existing errands every normal AI tick but only starts new needs/discovers taxi nodes when allowed, and `UpdateAfterSolo` only starts new cosmetic errands when allowed. `BotAI::Forget` cancels queued and ready work. Existing combat/group/BG AI cadence is unchanged. Config defaults: ambient interval 3000ms, budget 64 jobs/world tick.

This is a first low-priority runtime integration, not a complete scheduler migration. No production scheduler consumer exists yet for social, persistence or model work. No full CoA compile/test or population load test is claimed.

### P0-A4 memory event queue foundation status

Added `humanlike/MemoryEvent.h`, `humanlike/MemoryEventQueue.h`, and `humanlike_memory_queue_tests.cpp`. The queue provides compact pointer-free typed events, per-bot and global capacity limits, duplicate coalescing, round-robin draining across bots, low-priority dropping, eviction of oldest low-priority events for higher-importance arrivals, strict preservation of High/Critical events, and per-bot cleanup. The test was compiled with g++ C++20 and `-Wall -Wextra -Werror` in the implementation environment and passed. The test is added to the MSVC test runner. Event producers, durable storage and background consumer are intentionally not connected yet; do not emit events into a queue with no consumer.

### P0-A4-B implementation status

The first durable memory ledger is implemented additively:
- `MemoryEventQueue` is mutex-protected for map-thread producers, globally/per-bot bounded, and coalesces event occurrences separately from payload values.
- `MemoryLedger` maintains a 32-event per-bot short-term cache and a long-term aggregate cache.
- Startup-only bounded SELECTs restore recent event history and summary aggregates.
- World-thread `Update` drains 128 events per batch and enqueues `CharacterDatabase.AsyncCommitTransaction`; completion callbacks are polled without blocking the world tick.
- Failed batches retry up to five times; shutdown drains and waits at most three seconds for asynchronous commits.
- Retention defaults: event details 30 days, summaries 365 days; hourly cleanup is queued asynchronously.
- Event producers are connected in WorldBrain, WorldSocial, WorldParties, WorldEncounterDirector and BotWorldScript PlayerScript hooks.
- SQL migration: `dist/sql/2026_12_02_01_humanlike_memory_ledger.sql`.
- Memory persistence is opt-in (`CoaBots.HumanLike.Memory.Enable=0` by default) until the migration is applied.

No synchronous DB write is added to a world tick. Startup reads are synchronous and happen once during OnStartup. A new GitHub Actions workflow now runs all five standalone HumanLike C++ suites, `world_logic_tests`, and Python report regressions; run `46712119665` passed at commit `e2def8f9b2ff9de718dc879b626c5e56eb32ecc3`. The workflow also compiles `MemoryLedger.h` against narrow core DB/config stubs and exercises its async callback contract; this does not replace compilation against the actual CoA core or a live DB. Full CoA build, migration execution, restart/outage tests and population soak remain pending.

## 5. Target incremental architecture

Add a new namespace and directory: `module/src/humanlike/`. It is a policy layer, not a second BotAI.

```
BotMgr::Update
  ├─ existing BotAI::Update (authoritative execution)
  ├─ HumanLikeScheduler::TickBudget (only due work, bounded)
  │    ├─ PersonaService (profile cache + versioned migration)
  │    ├─ BehaviorPolicy (intent/preferences; no direct world actions)
  │    ├─ MemoryEventBus (bounded event ingestion)
  │    └─ ModelRequestQueue (async only; optional)
  ├─ WorldBrain::Update (task planning/execution)
  ├─ WorldSocial / WorldParties (validated social actions)
  ├─ DialogueManager (curated line or approved generated text)
  └─ BotMovement (sole movement ownership)
```

### New source layout (additive)

- `humanlike/PersonaProfile.h/.cpp`: versioned profile DTO, trait ranges, deterministic defaults.
- `humanlike/PersonaService.h/.cpp`: load/cache/save profile, import legacy PlayerSettings, dirty batching.
- `humanlike/BehaviorContext.h`: immutable snapshot of relevant bot state; no Player* retained across async boundaries.
- `humanlike/BehaviorPolicy.h/.cpp`: pure scoring for activity, social initiative, risk, combat-style modifiers.
- `humanlike/DecisionScheduler.h/.cpp`: due-time buckets, per-tick work budget, deterministic jitter, backpressure.
- `humanlike/MemoryEvent.h`: typed compact event DTO.
- `humanlike/MemoryEventQueue.h/.cpp`: bounded queues, dedupe keys, drop/coalesce policy.
- `humanlike/RelationshipStore.h/.cpp`: cache/API for persistent relation records; no direct world actions.
- `humanlike/ModelProvider.h`: provider-neutral interface and strict response schema.
- `humanlike/ModelRequestQueue.h/.cpp`: async request lifecycle, timeout, retry, dedupe, circuit breaker.
- `humanlike/HumanLikeConfig.h/.cpp`: feature flags and budgets.
- `humanlike/HumanLikeMetrics.h`: counters/histograms for queue depth, tick cost, cache hit, dropped work, model latency.
- `module/tests/humanlike_*.cpp`: pure unit tests and policy tests.

Database migration files must follow the exact existing module migration directory and naming convention discovered by Codex in the checkout. Do not invent a parallel database or change core-owned tables.

### Integration rules

- BotAI continues to own real-time combat and calls the existing ActionEvaluator / role engines.
- HumanLike policy can supply normalized modifiers, never bypass `ValidateAction`, `CanCast`, target legality, resource checks, cast guard, or combat reservations.
- WorldBrain continues to own world tasks and phase transitions. HumanLike can adjust utility inputs or propose an allowed goal, never call MovePoint/Teleport directly.
- BotMovement remains the only movement request owner. All movement goes through its ownership/token API.
- WorldSocial remains responsible for assist safety (same side, victim health, tapped target, level/rank restrictions); relationship affinity only changes priority after safety passes.
- Dialogue generated text is opt-in, bounded, locale-filtered, length-limited, rate-limited and falls back to existing curated dialogue. Never execute model-produced commands.
- Relationship/event persistence is asynchronous and batched. A DB failure must not stop a bot from fighting, moving, logging out or shutting down cleanly.
- Model requests contain no session pointers, no mutable world objects and no secrets. Results are validated on the world thread against current state and expiry before use.

## 6. Proposed data model

Use existing character database, additive tables, and the repository's existing SQL migration convention.

### `character_bot_persona`

- `guid` BIGINT UNSIGNED PRIMARY KEY (bot character low GUID; verify local schema type before writing migration)
- `schema_version` SMALLINT UNSIGNED NOT NULL
- `archetype` TINYINT UNSIGNED NOT NULL
- `traits_json` JSON NOT NULL (or validated compact text if target MySQL/MariaDB JSON support differs)
- `seed` INT UNSIGNED NOT NULL
- `proficiency_json` JSON NOT NULL
- `activity_preferences_json` JSON NOT NULL
- `created_at`, `updated_at` timestamps
- indexes only where queried; do not add speculative secondary indexes.

### `character_bot_relationship`

- `bot_guid`, `other_guid` composite primary key
- `relation_type` SMALLINT UNSIGNED
- `affinity`, `trust`, `conflict` bounded SMALLINT values
- `interaction_count`, `positive_events`, `negative_events`
- `last_interaction_at`, `last_event_type`, `schema_version`
- unique pair ordering policy must be explicit; directed relationship is recommended because each bot may feel differently.

### `character_bot_memory_event` (optional durable episodic tail)

- auto-increment event id, bot guid, event type, other guid nullable, map/zone ids, compact payload, created_at
- retention/compaction policy required; do not keep an unlimited event log.
- hot decisions use in-memory aggregates, not SQL event scans.

Prefer not to persist every tick or every dialogue cooldown. Persist meaningful events and profile/relationship aggregates. Verify the actual MySQL/MariaDB version and migration conventions before choosing JSON or timestamp syntax.

## 7. Async model boundary

Define provider-neutral interface only:
- `Submit(ModelRequest) -> RequestId`
- `Poll/DrainCompleted() -> validated ModelResult`
- providers: local model adapter first; cloud GPT/Claude adapters optional.
- tasks allowed: long-form dialogue candidate, offline persona summary, offline encounter flavor, batch strategy analysis.
- tasks forbidden: direct combat action, target GUID selection in a live tick, movement command, loot roll, trade, auction bid, guild permissions, database mutation, GM/admin command.

Hard constraints:
- bounded queue and per-bot/global quotas;
- deadlines, cancellation, request dedupe and cache;
- circuit breaker on provider failure;
- no retries that amplify overload;
- strict JSON schema / enum allow-list / output size cap;
- model result is advisory and expires quickly;
- no world thread waits on a model response;
- model disabled by default until privacy, cost, latency and failure tests pass.

## 8. Scale and performance gates

1,000+ online is the design target; no capacity claim until measured on the target CoA core/build/hardware.

Required metrics:
- world-thread p50/p95/p99 tick time and module-attributed time;
- BotMgr iteration time and BotAI update cost;
- active bot count by combat/idle/group/BG state;
- due scheduler work, queue depth, oldest age, dropped/coalesced events;
- DB writes/sec, batch size, flush duration, pool wait;
- model queue depth, latency, timeout, cache hit and fallback;
- memory per online bot and total humanlike cache memory.

Required load matrix: 100, 300, 500, 1,000, 1,500 bots; mix combat/idle/group/BG and real players; 30-minute warmup + 2-hour soak; repeat with model off, local model on, cloud adapter mocked, and provider outage. Compare against baseline commit.

Initial design budgets (tune from measurements, not assumptions):
- zero new synchronous model/DB calls in world tick;
- one bounded scheduler budget per world tick;
- profile dirty flush in batches on a slow cadence and shutdown;
- relation decay/compaction in background batches;
- neighbor scans use existing map/grid search and staggered cadence;
- no new global lock held while calling core APIs or DB;
- queue full => coalesce/drop low-priority event, never block combat.

## 9. Security, safety and operational constraints

- Existing GM commands and addon authorization remain unchanged.
- Model output is untrusted data; parse into allow-listed DTOs, never commands or SQL.
- No model/provider credentials in worldserver config committed to Git; use deployment secrets.
- Add feature flags: master enable, profile persistence, relationship persistence, model provider enable, generated dialogue enable.
- Defaults: new persistence can run in shadow/read-only migration mode; model provider off; generated dialogue off.
- On DB/provider outage, use existing deterministic profile and curated behavior.
- On logout/shutdown, flush only bounded dirty state with timeout; never hang world shutdown.
- Respect CoA/AzerothCore API and license boundaries; preserve AGPL-3.0 obligations.

## 10. P0-A acceptance criteria

- Existing master and existing files remain untouched.
- Existing PlayerSettings persona loads unchanged and imports deterministically into versioned PersonaProfile.
- Same GUID + same profile version yields stable baseline traits; different GUIDs differ; no synchronized behavior bursts.
- All new policy functions are pure/unit-testable.
- No model or SQL synchronous call from BotAI/WorldBrain hot path.
- HumanLike scheduler has deterministic per-tick work cap and backpressure.
- Relationship rules never override WorldSocial safety gates.
- Dialogue fallback remains available with provider disabled/unavailable.
- Existing test suite and CoA build pass.
- Baseline vs modified load tests report p50/p95/p99, CPU, memory and DB write rate at each population tier.
- 1,000-bot two-hour soak has no unbounded queue growth, memory leak, deadlock, stuck movement owner or shutdown regression.

## 11. Explicitly out of scope for P0-A

- Rewriting combat rotations or hand-authoring all 70 specs.
- Replacing WorldBrain or the movement system.
- Letting LLM decide live combat, navigation, loot, trading or permissions.
- Shipping cloud API keys or enabling paid generation by default.
- Claiming 1,000+ capacity before load testing.
- Large-scale content authoring for every dialogue beat, quest, dungeon or personality.

