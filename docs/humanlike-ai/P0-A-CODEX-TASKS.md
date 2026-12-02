# HumanLike AI P0-A — Codex Execution Plan

**Branch:** `feature/humanlike-ai-p0-a`  
**Base:** `master` at `bd5bfd4c77ec3c56b6199cb73957158bace00c90`  
**Mode:** additive-only; no overwrite, no merge, no deployment.

## Global instructions for Codex

1. Work only on `feature/humanlike-ai-p0-a`.
2. Before each change, inspect the current checkout, `git status`, branch and HEAD. If the checkout is not on the specified branch or is dirty, stop and report; do not reset, stash, clean, checkout another branch or overwrite user work.
3. Read `AGENTS.md`, `docs/architecture.md`, `docs/capabilities.md`, `module/README.md`, `module/conf/mod_coa_playerbots.conf.dist`, and relevant source before coding.
4. Keep existing APIs and behavior compatible. Add new files and narrow integration points. Never replace an existing source/config/SQL/test file wholesale.
5. Do not change AzerothCore/CoA core files in P0-A unless a proven missing hook is documented and separately approved. The HumanLike layer should work as a module-level extension first.
6. No synchronous SQL, HTTP, local-model inference, GPT or Claude calls from world/map/BotAI/WorldBrain threads.
7. Do not add random actions that bypass ActionEvaluator, target validation, BotMovement ownership, WorldSocial safety or economy guardrails.
8. Build and test after each task. Report exact commands, test results, changed files and remaining risks. Never claim tests were run if they were not.

## P0-A0 — Baseline and source inventory

**Goal:** Capture a reproducible baseline before implementation.

Tasks:
- Record branch, HEAD SHA, dirty status, CoA core commit/version, compiler, CMake options, MySQL/MariaDB version and build configuration.
- Locate module CMake source registration and SQL migration conventions from the real checkout; do not assume paths.
- Run current module unit tests, Python tests and available CoA build.
- Record baseline world-thread tick p50/p95/p99 and module BotMgr/BotAI timing at 100/300 bots where the server is available.
- Inventory PlayerSettings profile keys 0–8 and their version constant; document exact defaults and migration behavior.
- Add a new `docs/humanlike-ai/P0-A0-BASELINE.md`; do not edit existing docs.

Acceptance:
- Baseline is reproducible and identifies tests unavailable due to environment.
- No runtime source changes.

## P0-A1 — Versioned PersonaProfile and legacy adapter

**Goal:** Expand the existing profile without duplicating it.

New files (after verifying source registration/build wiring):
- `module/src/humanlike/PersonaProfile.h/.cpp`
- `module/src/humanlike/PersonaService.h/.cpp`
- `module/tests/humanlike_persona_tests.cpp`

Important: `BotAI.cpp` already persists `coa.bot_profile` through PlayerSettings, version 1, slots 0–8. This is the canonical legacy profile. Do NOT create `character_bot_persona` or another duplicate profile table. Preserve all existing slot values and load behavior. Verify the target core's PlayerSettings persistence and slot/key limits before appending fields. If version 2 is introduced, use an explicit compatibility adapter and deterministic defaults for only the new fields.

Profile fields:
- identity: schemaVersion, archetype, deterministic seed;
- activity traits: questing, gathering, fishing, grinding, exploring, crafting, economy, social;
- combat traits: proficiency tier, aggression, caution, resource conservation, interrupt discipline, formation discipline;
- social traits: sociability, initiative, trust propensity, group preference;
- life traits: patience, session preference, hub preference, rest tendency;
- all normalized and clamped to documented ranges.

Implementation:
- Read existing `BOT_PROFILE_SETTING` slots 0–8 through a legacy adapter.
- Preserve existing values exactly; do not regenerate profiles already at version 1.
- Core source shows PlayerSettings are held in a dynamic vector and saved/loaded through `character_settings`; `UpdatePlayerSetting` only changes the in-memory vector and normal character save serializes it.
- CRITICAL: `coa.bot_profile` is not a `core.*` source. Core load/save skips non-core sources when `CONFIG_PLAYER_SETTINGS_ENABLED` is false. Verify the effective production setting and add a test for both enabled/disabled behavior before claiming durable persona persistence.
- Append new slots only after verifying no existing code uses those indexes. The API vector is dynamically resized; do not invent a fixed slot limit.
- Do not add a second source of truth or a persona SQL table.
- Profile generation is deterministic and stable across restarts.

Acceptance:
- Existing bot profile produces identical legacy trait values.
- New fields are stable for the same persisted seed/schema version.
- Effective PlayerSettings.Enabled behavior is verified against the live config; persistence is not claimed when disabled.
- Different seeds yield a diverse distribution without invalid values.
- Unit tests cover old profile version, missing setting, out-of-range setting, migration repeat and restart determinism.

### P0-A1 implementation status

The additive DTO and standalone test now exist at `module/src/humanlike/PersonaProfile.h` and `module/tests/humanlike_persona_tests.cpp`. The test command is:

`g++ -std=c++20 -O2 -Wall -Wextra -Werror -I module/src module/tests/humanlike_persona_tests.cpp -o /tmp/humanlike_persona_tests && /tmp/humanlike_persona_tests`

The pure test passed in the implementation environment. `BotAI::GetHumanLikePersona(Player*, PersonaProfile&)` is now wired into `BotAI.cpp`/`BotAI.h`; it reads the existing in-memory profile after `EnsurePersonality()` and adapts it without DB calls or writes. `tools/run_training_tests.py` now includes the standalone persona test. This is only the profile read seam; no runtime decisions consume the new traits yet. Full CoA build and in-game tests remain pending. Do not mark P0-A1 complete until those steps are performed and tested against the actual CoA checkout.

## P0-A1-B — Runtime profile read seam (implemented; build verification pending)

- Added `BotAI::GetHumanLikePersona(Player*, HumanLike::PersonaProfile&)` in `BotAI.cpp` and its declaration in `BotAI.h`.
- It calls the existing `EnsurePersonality`, copies the current in-memory legacy profile into the v1 adapter DTO and derives new fields deterministically from the existing seed.
- It performs no database access, does not alter PlayerSettings slots, and does not change current behavior.
- Added the standalone persona test to `tools/run_training_tests.py`.
- The target CoA checkout must compile the module and run the full MSVC suite before this task is considered verified. Runtime consumption of the new traits belongs to P0-A2.

## P0-A2 — BehaviorContext and pure BehaviorPolicy

**Goal:** Personality influences decisions without taking ownership of actions.

New files:
- `module/src/humanlike/BehaviorContext.h`
- `module/src/humanlike/BehaviorPolicy.h/.cpp`
- `module/tests/humanlike_policy_tests.cpp`

BehaviorContext must be an immutable value snapshot; do not retain Player*, Unit*, Map*, Group* or other core pointers beyond the synchronous call.

Policy outputs:
- bounded utility modifiers for existing WorldPlanner/WorldUtility;
- bounded combat style modifiers for ActionEvaluator/SpecStrategy;
- social initiative score;
- economy/activity preference;
- preferred rest/session intent.

Rules:
- modifiers are bounded and explainable;
- safety and action validity remain in existing systems;
- no policy can issue movement, spell, trade, loot, group or guild actions;
- deterministic seed and context produce reproducible results;
- personality must not make every action suboptimal; skill tier affects error distribution within safe constraints, not validity.

Acceptance:
- Pure tests cover bounds, deterministic results, trait influence, no-op neutral profile and conflict resolution.
- Existing baseline behavior remains unchanged when HumanLike is disabled.

### P0-A2 implementation status

Added:
- `module/src/humanlike/BehaviorContext.h` — pointer-free immutable snapshot.
- `module/src/humanlike/BehaviorPolicy.h` — pure, bounded policy multipliers.
- `module/tests/humanlike_behavior_policy_tests.cpp` — neutral profile, trait effects, context dampening and bounds.
- Extended `WorldPersona` with the derived trait values, populated through the new BotAI accessor.
- Applied risk-tolerance weighting to elite/dangerous quest objective scoring in `WorldPlanner`/`WorldUtility`.
- Added a world-logic regression assertion that cautious profiles penalize dangerous objectives more than bold profiles.

The behavior-policy test is included in `tools/run_training_tests.py`. Risk tolerance now affects world task selection. Combat style and social multipliers remain advisory and are not yet consumed by ActionEvaluator/WorldSocial. Full CoA build and test execution remain pending.

## P0-A3 — Staggered DecisionScheduler and budgets

**Goal:** Add no new full-population per-frame work.

New files:
- `module/src/humanlike/DecisionScheduler.h/.cpp`
- `module/src/humanlike/HumanLikeConfig.h/.cpp`
- `module/src/humanlike/HumanLikeMetrics.h`
- `module/tests/humanlike_scheduler_tests.cpp`

Requirements:
- due-time buckets or equivalent bounded scheduler; deterministic per-bot jitter;
- global work budget per world tick and per-work-class budgets;
- priorities: combat safety never scheduled here; active task/social; idle/life; persistence/decay; model work;
- queue age/depth metrics, coalescing and backpressure;
- fairness: low-priority bots cannot starve indefinitely;
- safe cancellation on logout/despawn;
- no global lock held while invoking core API or DB;
- scheduler integration through existing BotMgr/WorldBrain cadence, not a second loop.

Acceptance:
- 1,000 simulated bot states do not cause all decisions to fire on one tick.
- Work per tick is capped and measured.
- Queue-full policy is tested; combat remains unaffected.
- Compare module tick overhead against P0-A0 baseline.

### P0-A3 implementation status

Added:
- `module/src/humanlike/DecisionScheduler.h`
- `module/tests/humanlike_scheduler_tests.cpp`
- Test runner integration in `tools/run_training_tests.py`

Scheduler behavior: bounded capacity, (bot GUID, work kind) coalescing, due-time ordering, per-priority caps, global cap, rotating priority start, cancellation by bot, invalid identity rejection and queue-full rejection without evicting existing jobs. The scheduler returns plain job DTOs; the world-thread consumer must revalidate session/current state before acting. No callbacks, Player pointers, SQL or model calls are stored.

**Runtime integration status:** `BotMgr::Update` now schedules ambient-life work per bot and drains a bounded budget once per world tick. `BotAI::Update` consumes a ready token only when that bot reaches its existing AI cadence. `BotWorldBehavior` continues existing active errands every normal update but gates new ambient discovery/errand starts. `BotAI::Forget` cancels pending/ready scheduler state. Defaults are 3000ms per bot and 64 due jobs per world tick, configurable through `CoaBots.HumanLike.*`.

**Still not complete:** social, relationship persistence, memory compaction and model tasks are not connected. Combat, emergency healing, movement safety and active tasks are intentionally not scheduled here. Full CoA build, MSVC suite and load tests remain pending.

### P0-A3-C implementation status

Added:
- `module/src/humanlike/AdaptiveBudget.h` — bounded EWMA-based adaptive budget controller.
- `module/tests/humanlike_adaptive_budget_tests.cpp` — overload, gradual recovery, no-backlog and config-clamp tests.
- `BotMgr.cpp` now measures the BotAI loop duration and applies adaptive low-priority ambient dispatch budgets.
- Optional periodic metrics log and configuration settings in `mod_coa_playerbots.conf.dist`.

The standalone adaptive controller test was compiled and passed with g++ C++20 (`-Wall -Wextra -Werror`). The measurement includes the entire existing BotAI loop, not isolated ambient CPU time, intentionally making the controller conservative. Only AmbientLife work is throttled; combat cadence is unchanged. Live server p50/p95/p99, world-thread profiling and 1,000+ soak remain pending.

## P0-A4 — Typed event queue and bounded memory contracts

**Goal:** Capture meaningful experiences, not every tick.

New files:
- `module/src/humanlike/MemoryEvent.h`
- `module/src/humanlike/MemoryEventQueue.h/.cpp`
- `module/src/humanlike/MemoryPolicy.h/.cpp`
- `module/tests/humanlike_memory_tests.cpp`

Initial event vocabulary:
- quest/task started/completed/failed;
- dungeon entered/boss attempt/boss cleared/wipe;
- player interaction, party formed/disbanded;
- assist/resurrection received or given;
- trade/economy milestone;
- death, retreat, stuck recovery;
- dialogue interaction.

Rules:
- dedupe repetitive events and aggregate counters;
- queue is bounded with priority and coalescing;
- keep short-term hot memory in memory;
- persist only meaningful events/aggregates;
- retention and compaction are mandatory;
- never perform DB work from event producers.

Acceptance:
- Event queue is bounded and deterministic under overflow.
- Duplicate events coalesce.
- Event processing survives restart through persistence integration later.
- No synchronous DB work on producers.

### P0-A4 implementation status

Added:
- `module/src/humanlike/MemoryEvent.h`
- `module/src/humanlike/MemoryEventQueue.h`
- `module/tests/humanlike_memory_queue_tests.cpp`
- Test runner integration.

The queue is bounded globally and per bot, coalesces identical (bot, type, other GUID, subject ID) events, saturates aggregate counters, drains round-robin, drops Low events on overflow, and only evicts Low events for higher-importance arrivals. High/Critical events are never evicted. Logout cleanup is available through `ForgetBot`.

**Not yet complete:** no gameplay producer, persistence consumer, retention/compaction or restart recovery is wired. The queue remains an isolated contract until the consumer/ledger exists; do not enqueue live gameplay events yet.

### P0-A4-B implementation status

Added `humanlike/MemoryLedger.h` and migration `dist/sql/2026_12_02_01_humanlike_memory_ledger.sql`. Connected real event producers for quest task start/completion/failure, death, dungeon map entry, boss attempt/clear, resurrection, help given/received, temporary party formation/dissolution and dynamic encounter start/resolution.

Storage model:
- `mod_coa_bot_memory_event`: detailed episodic events, indexed for bot history and retention.
- `mod_coa_bot_memory_summary`: compact long-term aggregate keyed by bot/event/other GUID/subject.
- short-term cache: 32 recent events per bot.
- long-term cache: bounded summary rows restored at startup.
- asynchronous batch size 128; at most 4 pending transactions; retries up to 5; shutdown wait capped at 3 seconds.
- retention: 30-day detailed events, 365-day summary by default, cleanup queued hourly.

The migration must be applied before setting `CoaBots.HumanLike.Memory.Enable=1`; shipped default remains disabled to protect existing deployments. The MemoryEventQueue is mutex-protected because PlayerScript callbacks may execute on map threads. No synchronous SQL write occurs in event producers or the world tick; bounded startup SELECTs are synchronous. The pure memory queue test is in the MSVC test runner and a new Ubuntu GitHub Actions workflow. Workflow run `46712119665` passed six standalone HumanLike C++ tests (including the memory-ledger stub integration), open-world pure logic regression tests and Python report tests at commit `e2def8f9b2ff9de718dc879b626c5e56eb32ecc3`. Actual CoA core build and live database tests remain pending. This workflow does not build the CoA core or compile the DB-dependent ledger integration. Full CoA build, MSVC suite, live DB migration/restart/outage tests and load tests are still pending. See `docs/humanlike-ai/P0-A4-B-MEMORY-LEDGER.md` for rollout steps.

### P0-A4-B / P0-A5 implementation status

P0-A4-B event capture, async memory persistence and bounded restart restore are implemented and documented in `P0-A4-B-MEMORY-LEDGER.md`.

P0-A5 is now implemented additively:
- `humanlike/RelationshipPolicy.h`: pure score deltas, classification tiers, bounded social/party modifiers and seven-day decay.
- `humanlike/RelationshipStore.h`: directed bot->other relationship cache, bounded to 65,536 global / 64 per bot, restore, top-N lookup and bounded decay batches.
- `MemoryLedger.h`: startup restore, relationship cache update on real events, transactional upsert in the same async event batch and hourly persistent decay.
- `2026_12_02_02_humanlike_relationship_store.sql`: additive Character DB table.
- Runtime use: relationship weights adjust assist willingness only after `SocialRules::ShouldAssist` passes, and party candidate ranking/consent only after existing eligibility checks. Actual PvP kills involving a bot add directed conflict.
- Tests: `humanlike_relationship_tests.cpp` and extended memory-ledger stub integration test, both included in the MSVC runner and GitHub Actions workflow.

Apply migration 01 and then migration 02 before enabling `CoaBots.HumanLike.Memory.Enable`. Config default remains disabled. The cache is bounded and the scoring policy is tested, but actual CoA build, live DB migration/restart, outage and 1,000+ population soak are still required.

See `docs/humanlike-ai/P0-A5-RELATIONSHIP-NETWORK.md` for the schema, scoring model, safety gates and rollout procedure.

## P0-A5 — Persistent relationship store contract

**Goal:** Add the durable relationship graph without changing existing group mechanics.

New files:
- `module/src/humanlike/RelationshipStore.h/.cpp`
- `module/src/humanlike/RelationshipPolicy.h/.cpp`
- `module/tests/humanlike_relationship_tests.cpp`

Relationship data:
- directed bot->other GUID pair;
- relation type and bounded affinity/trust/conflict scores;
- interaction counts, positive/negative event counts and last interaction;
- optional guild/party context.

Rules:
- actual shared play events update relations; proximity alone does not;
- relation scores decay slowly in background batches;
- relation policy may adjust invitation/help/chat priority only after current SocialRules safety checks;
- real-player consent, faction, loot ownership, PvP and group rules remain authoritative;
- do not create unsolicited party invites or whisper spam.

DB:
- inspect actual migration path and supported SQL dialect/version;
- add a new migration for relationship table; never modify existing migrations;
- add indexes only for measured access patterns;
- prepare batched upsert/load and bounded cache.

Acceptance:
- restart persistence test;
- directed relation asymmetry test;
- decay/retention test;
- no relation score can bypass safety policy.

### P0-A6 implementation status

Implemented as a provider-neutral, standard-library-only contract; no model vendor SDK, API key, endpoint, network call, runtime worker or new world-thread dependency is introduced:
- `humanlike/ModelProvider.h`: task/locale/priority enums, bounded request/result DTOs, shared cancellation token and worker-only `IModelProvider` interface.
- `humanlike/ModelRequestQueue.h`: bounded 1,024-request queue, priority dequeue, bot-scoped dedupe including in-flight requests, cancellation, 2,048-entry bot-scoped TTL cache and provider circuit breaker (3 failures / 30s / one half-open probe).
- `humanlike/ModelResultValidator.h`: request/task/locale/lifetime checks, text-only output, task-specific byte caps, control/markup rejection and confidence bounds.
- `humanlike_model_contract_tests.cpp`: fake-provider tests for success, timeout, provider outage, malformed outputs, queue full, duplicate requests, expiry, cache isolation/TTL, cancellation and circuit-breaker behavior.
- CI and MSVC test runner include the model contract suite.

GitHub Actions run `46790123359` passed at commit `d27c3471fa0fad99421d6d72650867caa7cb50cb`, including the model contract test, all existing HumanLike suites, world logic and Python report tests. No provider is enabled; existing curated dialogue remains the only runtime path. See `docs/humanlike-ai/P0-A6-MODEL-PROVIDER-CONTRACT.md`. Full CoA build, live provider worker integration, local/cloud SDK tests and end-to-end dialogue delivery are not part of this contract-only milestone.

## P0-A6 — Async ModelProvider boundary (contract only)

**Goal:** Prepare local model + GPT/Claude support without introducing runtime dependency.

New files:
- `module/src/humanlike/ModelProvider.h`
- `module/src/humanlike/ModelRequestQueue.h/.cpp`
- `module/src/humanlike/ModelResultValidator.h/.cpp`
- `module/tests/humanlike_model_contract_tests.cpp`

Allowed initial use:
- optional dialogue candidate generation;
- offline persona summaries;
- offline encounter flavor text;
- batch/offline analysis of anonymized aggregate outcomes.

Forbidden:
- real-time combat/target decisions;
- movement, teleport, loot, trade, auction or guild action;
- SQL generation/execution;
- GM commands or permission changes.

Requirements:
- provider-neutral API;
- local provider and cloud providers are adapters, not dependencies of core;
- bounded async queue, timeout, cancellation, dedupe, cache and circuit breaker;
- strict schema, enum allow-list, output length cap, locale validation;
- results are advisory, short-lived and revalidated against current world state;
- default disabled; curated dialogue fallback always works;
- no secrets in repository/config templates.

Acceptance:
- fake provider tests for success, malformed output, timeout, duplicate request, queue full and provider outage.
- no network call in world thread.
- feature-off path is identical to existing behavior.

### P0-A6-B implementation status

Implemented the fixed worker execution primitives, still disabled and not wired into world/game runtime:
- `humanlike/ModelWorkerPool.h`: fixed provider-per-worker pool, max 16 threads, one-shot lifecycle, bounded request dequeue, cancellation, exception handling, validation, cache/circuit reporting and graceful join.
- `humanlike/ModelResultMailbox.h`: bounded 2,048 completion mailbox, bounded drain inspection, expiry, bot cancellation and shutdown clear. Completion DTOs carry GUID/context/request/status/result and a shared cancellation token; world consumers must recheck it before applying.
- `ModelRequestQueue::CancelAll()`: cancels queued and in-flight requests during shutdown.
- `humanlike_model_worker_tests.cpp`: fake-provider concurrency test with 1,000 unique bot requests served by four workers, max concurrency assertion, mailbox expiry/cancellation and in-flight bot cancellation.
- CI and MSVC test runner include the worker/mailbox suite.

Provider adapters must enforce deadlines and cooperative cancellation; C++ cannot safely kill a thread blocked inside a third-party SDK. No provider SDK, local model process, API key, runtime worker startup or WorldScript mailbox drain is enabled. See `docs/humanlike-ai/P0-A6-B-MODEL-WORKERS.md`.

GitHub Actions run `46793649730` passed the fixed-worker 1,000-request test, all HumanLike suites, MemoryLedger stub integration, world logic and Python report tests. The synthetic 1,000-request test is not a live 1,000-bot server benchmark. Existing repository scope docs still say handful of companions and need reconciliation with the user's newer 1,000+ requirement before claiming production scale support.

### P0-A6-C implementation status

Implemented the WorldScript runtime bridge and stale-request lifecycle integration:
- `humanlike/ModelRuntime.h`: owns bounded request queue/mailbox, optional worker pool, explicit provider start, world-thread completion callback, second-stage result validation, delivery metrics and shutdown ordering.
- `BotWorldScript.cpp`: initializes runtime on startup, drains at most 32 completions per WorldScript update, and stops the runtime before bot logout/teardown.
- PlayerScript hooks cancel bot model work on logout, death and map transfer.
- `ModelCompletion` now carries immutable request metadata required for world-thread revalidation.
- Completion callbacks run outside queue/mailbox locks; callback exceptions are caught and counted. Consumers must resolve bot GUID again, verify context key and re-check cancellation immediately before consuming output.
- `humanlike_model_runtime_tests.cpp` verifies provider-enabled dispatch on the caller/world thread, second-stage validation, 100 requests, cancellation of posted completions and shutdown.

GitHub Actions run `46795641855` passed the runtime suite, fixed-worker 1,000-request suite, all HumanLike suites, MemoryLedger stub integration, world logic and Python report tests.

Important: the module currently supplies no provider adapter and registers no completion consumer. Therefore the global runtime remains disabled, creates no worker threads and preserves curated dialogue. P0-A6-C establishes lifecycle and mailbox wiring; live model-powered dialogue is not yet enabled. Full CoA compilation and live worldserver tests remain required.

See `docs/humanlike-ai/P0-A6-C-WORLD-RUNTIME-BRIDGE.md`.

## P0-A7 — Relationship persistence, rollout and migration

**Goal:** Persist relationship aggregates safely. Persona remains in the existing `coa.bot_profile` PlayerSettings key; do not create a duplicate persona table.

Implementation:
- follow actual module character DB migration conventions.
- Add new migration(s) only; do not edit prior SQL.
- Add schema version and rollback/backup instructions.
- Leave existing PlayerSettings profile data intact.
- Use batched writes and bounded worker queue for new relationship/event data; no blocking shutdown.
- Add read-only/shadow mode first, then write mode behind config.
- Do not create another database server or modify core-owned character schema.

Acceptance:
- fresh DB install, existing DB upgrade, repeated migration and restart tests.
- DB outage leaves bots operational using cache/fallback.
- shutdown flush has timeout and cannot deadlock worldserver.

## P0-A8 — Scale, replay and regression benchmark

**Goal:** Verify the 1,000+ design target empirically.

Extend existing training/metrics tooling rather than creating a competing benchmark harness.

Test populations: 100, 300, 500, 1,000, 1,500.
Scenarios: idle/open world, questing, combat, five-player parties, dungeon, BG, high-density city, DB latency, model provider timeout.
Duration: 30-minute warm-up + 2-hour soak at target population.

Measure:
- world-thread tick p50/p95/p99;
- BotMgr iteration and BotAI cost;
- scheduler work/depth/age/drops;
- DB writes/sec and flush latency;
- RSS and per-bot memory;
- model queue and latency;
- deadlocks, movement-owner leaks, stale relationships and shutdown duration.

Acceptance:
- compare to baseline on same core/hardware/config;
- no unbounded queue/memory growth;
- no world-thread model/DB blocking;
- no regressions to combat, movement, group, loot, economy or shutdown;
- 1,000+ is marked verified only if the soak passes.

## Suggested execution order

1. P0-A0 baseline.
2. P0-A1 persona compatibility.
3. P0-A2 pure behavior policy.
4. P0-A3 scheduler and budgets.
5. P0-A4 event queue.
6. P0-A5 relationship store.
7. P0-A6 async model contract (disabled by default).
8. P0-A7 persistence rollout.
9. P0-A8 population benchmark.

Do not parallelize changes to BotMgr hot path, profile migration and DB migrations until the contracts are stable. Pure DTO/policy/test work can be parallelized.

## Codex final report format

- branch and base/head SHA;
- changed/new files;
- exact migrations and schema compatibility;
- build/test commands and actual results;
- before/after performance metrics by population;
- features disabled by default;
- unresolved risks;
- explicit statement that no production deployment or merge occurred.
