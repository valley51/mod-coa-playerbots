# HumanLike AI P0-A0 — Baseline Inventory

**Branch:** `feature/humanlike-ai-p0-a`  
**Audit baseline:** `master` @ `bd5bfd4c77ec3c56b6199cb73957158bace00c90`  
**Current source inspection:** same branch, after two documentation-only commits.

## Result

P0-A0 source inventory is complete to the extent possible through the GitHub repository. A local CoA checkout, running worldserver, database credentials, compiler environment and target hardware are not exposed in this GitHub-only session. Therefore no C++ build, test executable, database migration, live server experiment, profiler run or 1,000+ bot soak test is claimed as completed.

Codex must perform those environment-dependent steps from the user's actual CoA development checkout before runtime implementation.

## Confirmed existing profile persistence — important correction

The first P0-A technical audit proposed a new `character_bot_persona` table as a possible profile store. Source inspection of `module/src/BotAI.cpp` proves that a persistent profile already exists:

- setting key: `coa.bot_profile`
- current version: `PROFILE_VERSION = 1`
- storage: existing core character PlayerSettings / `character_settings` mechanism
- slots 0–8: version, archetype, questing, gathering, fishing, grinding, patience, sociability, seed
- `SavePersonality()` writes those slots
- `EnsurePersonality()` loads them and deterministically creates a profile when version 1 is absent
- `MakeWorldPersona()` adapts the existing profile for WorldBrain

**Decision:** Do not create `character_bot_persona` in P0-A1. The existing profile is the source of truth. Core source review confirms `PlayerSettingVector` is dynamically resized by `UpdatePlayerSetting`; there is no fixed slot-count limit in this API. `Player::_SavePlayerSettings` serializes the entire vector into the existing `character_settings` row, while `Player::_LoadCharacterSettings` restores it. However, there is a critical config gate: `coa.bot_profile` does not begin with `core.`, so both load and save skip it when `CONFIG_PLAYER_SETTINGS_ENABLED` is false. The live server's effective `PlayerSettings.Enabled` setting must be checked before relying on cross-restart persistence. Keep existing slots 0–8 unchanged; append new slots only with a versioned adapter and verify all deployments use the intended setting. If PlayerSettings is disabled, decide explicitly whether to move the profile to a `core.*` source (which changes key semantics and needs compatibility handling) or use a dedicated module persistence path; do not silently duplicate the profile.

The old audit's three-table proposal is superseded as follows:
- persona: existing `coa.bot_profile`, versioned extension preferred;
- relationships: new persistence may be needed;
- episodic events: initially bounded aggregates / compact retained events; decide storage after retention and query patterns are measured.

## Confirmed current human-like behavior

- Six archetypes: Balanced, Quester, Gatherer, Angler, Grinder, Explorer.
- Existing profile traits: questing, gathering, fishing, grinding, patience, sociability.
- Existing intent persistence: a selected solo intent lasts a configurable interval (default 15–35 minutes) and is selected with deterministic per-bot variation.
- WorldBrain config already defines reaction delay bounds (300–1400 ms), staggered planner/scan/presence intervals, session breaks, and gather detours.
- WorldBrain state already tracks a per-bot seed, current task, failure memory, social checks, session start/length and breaks.
- Dialogue selection already has personality weights (aggressive, patient, sociable, loner), localized semantic beats, anti-repeat history and cooldowns.
- Dynamic encounter code already keeps in-memory known personas and a dedicated bounty/nemesis memory store.
- Existing economy has slow batch scanning and dry-run controls.

This is a stronger baseline than a blank-slate personality design. P0-A1 should unify access and extend only missing dimensions, not duplicate existing capabilities.

## Scheduling baseline and known hotspot

`BotMgr::Update`:
- runs global managers including WorldBrain and WorldEncounterDirector;
- iterates online bot sessions;
- default combat/group/BG AI interval is 100 ms;
- default idle interval is 250 ms;
- initial bot offsets are GUID-derived;
- each bot's elapsed wait is passed into BotAI::Update.

The source comment explicitly records that a thousand bots previously made this loop consume most of the world tick. This is a known risk, not a measured current regression. New HumanLike work must use bounded due-time scheduling and must not add a second all-bot loop.

## Build/test discovery

- `tools/run_training_tests.py` requires an MSVC developer environment and runs training-data, spell-resolver, combat-decision, training-report and CI-compare tests.
- `module/tests/world_logic_tests.cpp` documents a standalone g++ C++20 command and covers world utility, task lifecycle, reservations, social rules and related pure logic.
- Other standalone tests include encounter, locomotion, map service and gear policy tests.
- `module/README.md` describes module capabilities and installation, but this repository's `module/` folder does not itself expose a CMakeLists.txt in its root. Codex must inspect the actual CoA core's module registration/build wiring before adding new translation units.
- No migration files currently appear under `module/data` beyond dialogue assets. Do not assume the correct SQL migration location; inspect the target core's established module migration path and deployment packaging.

## Documentation inconsistency

`AGENTS.md` describes a solo-play / handful-of-companions project and says it is not a production multi-thousand-bot realm feature. `module/README.md` claims live operation in the thousands. These statements conflict. Neither is accepted as capacity evidence. The selected project target is now 1,000+ concurrent bots, but it remains unverified until repeatable tests on the target CoA build/hardware pass.

## Environment-dependent baseline checklist for Codex

Run from the actual development checkout and record exact outputs in a separate deployment-local report (do not commit credentials or personal paths):

1. `git status --short --branch`, current HEAD, CoA core commit and module revision.
2. Compiler/version, CMake generator/options, build configuration, OS and CPU/RAM.
3. MySQL/MariaDB version, character DB schema version, and PlayerSettings key/value limits.
4. Existing C++ and Python test suites, including the documented world_logic test command.
5. Full worldserver build against the actual CoA core.
6. Baseline bot population 100/300/500/1,000 where available; record world tick p50/p95/p99, BotMgr iteration, BotAI CPU, RSS, DB writes and queue metrics.
7. 30-minute warm-up plus 2-hour soak only after the realm is stable and the operator approves the test window.

No new runtime code is authorized by P0-A0 alone.
