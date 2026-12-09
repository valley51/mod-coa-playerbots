# P0-A6-M — CoA full-build gate

## Primary development environment

macOS is the primary development and full-build environment. The project now
has an Apple Clang CI job covering the standalone HumanLike, social dialogue,
POSIX HTTP transport/integration, world logic and Python regression suites.
Windows/MSVC remains a compatibility CI job only; no Windows development
machine or Visual Studio workflow is required.

## Current result

**Full CoA module/worldserver build: NOT RUN.** The GitHub Actions workflow in
this repository compiles standalone policy/contract tests. It does not compile
`module/src/BotWorldScript.cpp`, `WorldParties.cpp`, or the complete module
against the target CoA core.

The core checkout inspected for this gate was
`Conquest-of-AzerothCore/azerothcore-wotlk-coa`, `main`, commit
`538faa963fa7cc1b1bfd468cbf15bcbd191e77a4`. This is a public reference
snapshot, not proof that it matches the user's local macOS development
checkout.

## Core API audit

Verified present in that public snapshot:

- `WorldSession.h`: public `LoginQueryHolder` declaration
- `IWorld.h` and `World.h`: `AddQueryHolderCallback`
- `Group.h`: `GetRolls()` and group packet broadcast API
- `PlayerScript.h`: `PLAYERHOOK_ON_AFTER_GROUP_CHAT`
- Chat packet builder and player chat script hooks

Not present in that public snapshot, but referenced by the module or required
by the documented module integration:

- `Guild.h`: `friend class BotMgr`
- `LFGMgr.h`: `GetProposalIdForPlayer`
- `PlayerScript.h`: `PLAYERHOOK_ON_PETITION_OFFERED`
- `ScriptMgr.h` and `PetitionsHandler.cpp`: `OnPetitionOffered` hook wiring
- `src/server/coa/AscensionClassServiceBridge.h` and its two forwarding
  definitions in `AscensionCompat.cpp`

The bridge helper in this repository handles only the final Ascension bridge
patch. It does not invent or reapply the other historical core working-tree
changes. Those must be reconciled against the exact target core checkout.

## New build tools

### Recursive module mirror

```bash
python tools/mirror_coa_module.py --core-root <core-checkout>
python tools/mirror_coa_module.py --core-root <core-checkout> --check
```

Copies all nested `.h/.hpp/.cpp/.cc/.cxx` files while preserving paths.
It is additive/update-only and never deletes destination files.

### Ascension bridge patch

```bash
python tools/apply_coa_core_bridge.py --core-root <core-checkout>
python tools/apply_coa_core_bridge.py --core-root <core-checkout> --apply
```

The first command is a dry-run. The second applies only after validating the
expected Ascension service signatures and insertion point. Review the core
checkout's `git diff` after applying.

### Full preflight

```bash
python tools/check_coa_core_prereqs.py --core-root <core-checkout>
```

This checks the required core API surface and the recursive module mirror.
It must pass before attempting the full build.

## Required macOS build gate

macOS is the primary development environment. Windows is retained only as
a cross-platform CI target; no Windows development machine is required.

Install Apple command-line tools and build dependencies:

```bash
xcode-select --install
brew install cmake ninja pkg-config openssl readline
```

From the CoA core checkout, with the module repository adjacent at
`../mod-coa-playerbots`:

1. Record `git rev-parse HEAD` and `git status --short` in the core checkout.
2. Reconcile missing core APIs against the exact local checkout; do not
   overwrite unrelated working-tree changes.
3. Run the recursive mirror:
   `python3 ../mod-coa-playerbots/tools/mirror_coa_module.py --core-root .`
4. Run the preflight:
   `python3 ../mod-coa-playerbots/tools/check_coa_core_prereqs.py --core-root .`
5. Re-run CMake configure after adding any new module source file.
6. Configure using Apple Clang and Ninja:

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++
```

7. Build the server:

```bash
cmake --build build --target worldserver --parallel 8
```

8. Record `clang++ --version`, CMake cache options, exact core HEAD,
   core working-tree diff, and the first compiler/linker diagnostic.

The expected binary is `build/bin/worldserver`. On Apple Silicon, use native
arm64 dependencies consistently; use a separate build directory if an
x86_64 compatibility build is intentionally required.

No inference is made here about live server behavior, Ollama connectivity,
or 1,000+ Bot capacity. Those are later staged gates after a clean full build.

## P0-A6-M2 — configurable local Ollama provider hardening

The local provider is now configurable without a source edit:

- `CoaBots.HumanLike.Model.Endpoint` (default `http://127.0.0.1:11434/api/generate`)
- `CoaBots.HumanLike.Model.Name` (default `llama3.2:3b`)
- `CoaBots.HumanLike.Model.Workers` (1–4)
- `CoaBots.HumanLike.Model.TimeoutMs` (250–30,000 ms)
- `CoaBots.HumanLike.Model.MaxRequestBytes` (1,024–32,768)
- `CoaBots.HumanLike.Model.MaxResponseBytes` (256–16,384)

The provider and transport remain loopback-only. Do not set an external host;
the transport resolves only IPv4 loopback and does not follow redirects.
The model prompt now uses the serialized `conversation_stage` field rather
than the raw conversation count.

Transport hardening in this pass:

- Suppress SIGPIPE on failed local socket writes (Linux `MSG_NOSIGNAL`,
  platforms exposing `SO_NOSIGPIPE` use the socket option).
- Parse HTTP status codes numerically and accept only 2xx.
- Parse response header names case-insensitively.
- Reject duplicate/missing Content-Length, transfer encoding, oversized,
  truncated and non-2xx responses.

CI adds a lowercase-header integration case and redirect rejection. These
remain mock-server tests, not a claim of real Ollama model inference.

### Local model smoke-test utility

After installing Ollama and pulling the configured model on the macOS development host,
run a synthetic-only smoke test from the module repository:

```bash
ollama pull llama3.2:3b
python3 tools/smoke_test_ollama.py --endpoint http://127.0.0.1:11434/api/generate --model llama3.2:3b
```

To test another local model, change `--model` and use the same tag in
`CoaBots.HumanLike.Model.Name`. The script:

1. Refuses non-loopback endpoints and disables proxy discovery.
2. Calls `/api/tags` to confirm the model tag is installed.
3. Sends only a fixed synthetic prompt (no player, account, character or chat data).
4. Requires the model to echo `COA_LOCAL_MODEL_OK`.
5. Reports the selected model and inference latency.

A successful smoke test verifies that the local Ollama service can answer a
small request. It does not prove that the worldserver C++ transport, worker
pool, game-thread delivery or real player chat integration works; those remain
separate acceptance gates.

- The Python smoke-test utility also installs an explicit no-redirect handler; proxy discovery and HTTP redirects are both disabled so a local endpoint cannot redirect the diagnostic request to a remote host.

## P0-A6-M6 — telemetry and online Bot count compile gate

The Linux acceptance branch adds core-module C++ changes that must be compiled against the exact target CoA checkout before any Linux L0 deployment preflight:

- `module/src/BotMgr.h`: declares allocation-free `GetOnlineBotCount()`.
- `module/src/BotMgr.cpp`: counts tracked bot sessions with a live Player.
- `module/src/BotWorldScript.cpp`: adds `online_bots` to the 60-second tick diagnostic and emits model queue/provider/end-to-end latency percentiles.
- `module/src/humanlike/ModelWorkerPool.h`: maintains bounded latency windows for queue wait, provider execution and end-to-end completion.

The standalone GitHub Actions suite compiles the model worker header/tests, but does **not** compile the full `BotMgr.cpp` or `BotWorldScript.cpp` against the target CoA headers. Do not treat that CI as a full module build.

After PR #3 and the stacked Linux changes have been incorporated into the intended local development checkout, on the Mac development host:

1. Record the exact CoA core and module HEADs and `git status --short`.
2. Run the recursive module mirror and `check_coa_core_prereqs.py`.
3. Re-run CMake configure if module source/header files or CMake inputs changed.
4. Build `worldserver` with the Apple Clang/Ninja command above.
5. Confirm the resulting `build/bin/worldserver` contains the new `online_bots` and model latency diagnostics, and record the compiler output and binary SHA-256.

This is a compile/function validation step, not a pressure test. Do not run Bot load tests on the Mac. Only after this full build is clean should the same source/core SHAs be built or deployed to the designated Linux test server for L0.

## P0-A6-M4 — runtime health observability

- `WorldScript::OnUpdate` now emits one HumanLike model health summary every 60 seconds while the local runtime is enabled.
- The summary includes worker count/active workers/running state, request queue depth and cumulative queued/coalesced/cache-hit counts, completed/success/failure/invalid/cancelled counts, mailbox depth/drops, delivered/invalidated completions and handler exceptions.
- Diagnostics are disabled automatically when the model runtime is disabled and do not print prompt content, player identifiers, generated text, endpoint credentials or account data.
- This gives the macOS server log a way to distinguish runtime startup from actual provider success/failure during a local Ollama smoke/integration session.

## P0-A6-M4 — player reply deadline alignment

A runtime-path review found that the player-facing pending response was being
expired after a fixed 4 seconds even though the model request could legitimately
run for up to 10 seconds (and the provider timeout is configurable). That could
discard a valid Ollama response before the world-thread consumer had a chance to
read it.

Corrected behavior:

- Social dialogue request lifetime now follows the configured model timeout,
  clamped to the request builder's supported 500–10,000 ms range.
- The pending player reply remains alive until the exact request deadline plus
  a 1-second world-thread delivery grace period (with saturating arithmetic).
- Initial player-chat events receive a 15-second bounded intake lifetime so a
  short queue backlog does not prematurely discard the event.
- Added request-builder tests for minimum, configured and maximum request
  lifetimes.

This fixes a real lifecycle mismatch found during the code review. It does not
yet prove real Ollama inference or live PARTY chat; those still require the
local smoke test and controlled server session.

- Runtime diagnostics now report both worker-result mailbox and the separate
  world-thread advisory inbox (stored, consumed, replaced, full/expired drops,
  rejected, and current depth). A successful provider completion that cannot
  be retained by the advisory inbox emits a content-free warning. This avoids
  treating "completion handler invoked" as proof that a social consumer can
  actually read the result.

## P0-A6-M4 — live C++ Ollama Worker -> World Runtime -> Advisory Inbox smoke test

The user confirmed the Python Ollama smoke test passed on macOS with
`llama3.2:3b` and measured `latency_ms=4979`. This proves the local Ollama
HTTP service can answer a synthetic prompt, but it does not exercise the
module's C++ transport, worker pool, runtime completion handler, or advisory
inbox.

Added `module/tests/humanlike_local_model_runtime_live_smoke.cpp` and
`tools/run_live_ollama_cpp_smoke.sh`. This test constructs only synthetic
GUIDs and allow-listed social context, then exercises the actual path:

1. Build a bounded `SocialDialogueContext` request.
2. Start `ModelRuntime` with `LocalModelProvider` and
   `LoopbackLocalModelHttpTransport`.
3. Submit the request to the real worker pool.
4. Perform the real loopback HTTP request to the configured Ollama endpoint.
5. Drain the worker result mailbox through `ModelRuntime::Update`.
6. Store the completion in `ModelAdvisoryInbox`.
7. Consume the result using bot/context/task/locale keys.
8. Report provider success, runtime delivery, inbox store/consume, queue depths
   and handler exceptions.

Run on the Mac from the module repository:

```bash
ollama serve
# In another terminal, ensure the model is available:
ollama pull llama3.2:3b

# From mod-coa-playerbots:
bash tools/run_live_ollama_cpp_smoke.sh
# Optional explicit endpoint/model/timeout:
bash tools/run_live_ollama_cpp_smoke.sh http://127.0.0.1:11434/api/generate llama3.2:3b 10000
```

Expected success marker: `LIVE_CPP_OLLAMA_SMOKE=PASS`. This is a real local
model call through the C++ worker/runtime/inbox path, but still uses synthetic
context and no live game server or player data.

The macOS CI job compiles this live-smoke executable without running it, so
normal CI does not require an Ollama daemon or download model weights. The
actual live run remains a local Mac acceptance test.

The live C++ smoke test accepts a 1,000–10,000 ms deadline because
`BuildSocialDialogueRequest` intentionally caps dialogue request lifetimes
at 10 seconds. A PASS requires exactly one provider success, one runtime
delivery, one advisory store and one advisory consume, with zero handler
exceptions and empty request/result queues after consumption.

## P0-A6-M4 — user-confirmed live C++ inference result

The user ran `bash tools/run_live_ollama_cpp_smoke.sh` on macOS against
Ollama `llama3.2:3b` and reported:

```text
LIVE_CPP_OLLAMA_SMOKE=PASS
provider_success=1
runtime_delivered=1
inbox_stored=1
inbox_consumed=1
queue_depth=0
result_mailbox_depth=0
handler_exceptions=0
privacy=synthetic_context_only
```

This confirms the actual C++ loopback transport, local provider, worker pool,
runtime world-thread drain, advisory inbox storage and consumption path using
synthetic context. It does not yet prove the live CoA WorldScript + PlayerScript
path with a real party or bot character.

## P0-A6-M5 — world-thread social chat integration hardening

Code review after the live C++ pass found and fixed two integration issues in
`BotWorldScript.cpp`:

- Pending queue GUIDs are stored as numeric `uint64_t`; one logout/error cleanup
  path still called `.GetCounter()` on that numeric value. It now passes the
  numeric GUID directly to the request gate.
- The world update loop could pop and requeue the same not-yet-ready pending
  reply repeatedly up to 16 times in one tick. It now snapshots the queue size
  at tick entry and processes at most the first 16 existing events once each;
  requeued waiters are deferred to the next World update.

The measured Python local inference latency was 4,979ms. To avoid a 5-second
default timeout being too close to the observed single-run latency, the default
local model timeout and fallback were raised to 10,000ms. The dialogue request
builder still caps each request at 10 seconds; runtime and social-chat features
remain disabled by default.

Added `module/tests/test_bot_world_social_chat_integration.py` to guard:
numeric GUID usage, one-pass-per-tick pending processing, completion store /
world-thread consume ordering, raw-chat privacy boundaries, and the 10-second
default timeout. The test is registered in Linux, macOS and Windows CI.

## M5 controlled realm acceptance

After syncing and rebuilding the latest branch on macOS:

1. Keep `CoaBots.HumanLike.Model.Enable=1` and
   `CoaBots.HumanLike.SocialChat.Enable=0`; start worldserver and verify the
   runtime startup message and 60-second worker/inbox metrics.
2. Use a private test realm with one human and one companion bot in the same
   party/subgroup. Enable `CoaBots.HumanLike.SocialChat.Enable=1` only there.
3. Send one simple PARTY greeting (for example, `hello`) and verify one bot
   reply appears in the correct subgroup.
4. Repeat with thanks, help and a simple question; verify classification,
   locale, relationship tone and cooldown behavior.
5. Verify no reply if the player logs out, leaves the group, changes map,
   enters combat, or if the model result arrives after the pending request
   expires. Confirm no bot response contains raw hidden prompt/context fields.
6. Verify server logs show provider success, advisory stored/consumed, empty or
   bounded queues, and zero handler exceptions.

Do not enable social chat on a production realm before this controlled test.

### Dialogue grounding follow-up from live smoke output

The first live C++ smoke response included invented proper nouns
(`Elara`, `Silverleaf Inn`) that were not present in the synthetic context.
This is a quality issue rather than a transport/runtime failure. The local
provider prompt now explicitly forbids inventing character identities, venue
or location names, NPCs, quests, items and lore absent from the supplied
context. A regression assertion checks that this grounding instruction is
present in the serialized prompt. This is a model instruction, not a formal
guarantee; controlled in-game evaluation must still check for hallucinated
lore and unsupported claims.

## P0-A6-M5 — user-confirmed in-game social chat test

The user confirmed that the controlled in-game test is normal. Record M5 as
user-confirmed PASS for the tested setup. This confirms the tested live
WorldScript/PlayerScript party-chat path, but does not by itself establish
large-scale concurrency capacity or cover every disconnect/combat/map-change
edge case unless those cases were explicitly exercised.

## P0-A6-M6 — bounded social intake burst regression

- Extended `humanlike_social_chat_pending_queue_tests.cpp` to fill the
  1,024-item pending chat queue, verify the next item is rejected, confirm
  `DroppedFull()==1`, and verify Forget/Clear reduce the queue without
  exceeding capacity.
- This is a deterministic queue-capacity regression test, not a live 1,024
  player or 1,024 Bot server stress test.
- Existing `humanlike_model_worker_tests.cpp` separately submits 1,000
  unique synthetic Bot requests to a fixed four-worker pool and verifies
  concurrency never exceeds four. This uses a fast fake provider, not Ollama.

## P0-A6-M6 — staged Bot load test instrumentation

### Bot WorldScript update latency

- Added `TickLatencyWindow`, a fixed 8,192-sample, allocation-free ring buffer (about 64 KiB).
- `WorldScript::OnUpdate` measures its own elapsed wall time with
  `steady_clock` and records microseconds after the update work completes.
- This measures the `mod-coa-playerbots` WorldScript callback body only (BotMgr update, model runtime drain, pending social-chat processing and memory-ledger update). It is **not** the full AzerothCore world-loop tick or map-update duration. The log is deliberately named `Bot WorldScript update latency`; a future full-core performance gate must instrument the core world loop separately.
- Once per 60 seconds, the server logs sample count, overwritten-sample count and min/p50/p95/p99/max
  tick duration in microseconds, then resets the window.
- Percentile sorting occurs only once per diagnostics interval; each tick
  performs one fixed-buffer write. The metrics continue to log even when the
  model runtime is disabled.
- The sample window is bounded and does not grow with online Bot count. At a 60-second reporting interval it retains up to 8,192 ticks; if the server exceeds that rate, the log exposes the number of overwritten older samples rather than implying complete coverage.

### macOS CPU/RSS capture

Added `tools/capture_worldserver_resources.py` to sample the actual
worldserver process using macOS `ps`, write CSV and report CPU/RSS average,
p95 and max. Example for a 10-minute run:

```bash
WORLD_PID="$(pgrep -n -x worldserver)"
python3 tools/capture_worldserver_resources.py \
  --pid "$WORLD_PID" --duration 600 --interval 1 \
  --output artifacts/m6-10bots-worldserver.csv
```

Run the capture while the test realm is stable at the target Bot count.
Record the online Bot count, number of human players, model worker count,
social-chat setting, test duration and whether model prompts were generated.
Keep Ollama inference event rate low and controlled; do not trigger one
simultaneous model request per Bot.

### M6-A: 10 Bot acceptance protocol

1. Start with model runtime disabled and 10 Bots online for 10 minutes.
   Capture CPU/RSS and world tick p50/p95/p99.
2. Enable model runtime with one Worker and keep social chat disabled.
   Repeat the 10-minute baseline; verify provider queue remains bounded.
3. Enable social chat in the private test realm. Generate one controlled
   interaction every 10–15 seconds, not a burst. Repeat for 10 minutes.
4. Record provider latency, queue max depth, provider failures, result mailbox
   drops, advisory inbox full/expired drops, and handler exceptions.
5. Repeat once with two Workers only if one Worker shows a sustained backlog.

### Provisional M6 progression guardrails

These are initial project acceptance targets, not universal CoA engine limits;
establish the no-Bot baseline on the same Mac first:

- World tick p95 should remain below 50ms and p99 below 100ms, and should not
  regress by more than 20% versus the same-host no-Bot baseline.
- No sustained queue growth across consecutive 60-second windows.
- Zero handler exceptions and zero unexpected mailbox drops.
- CPU should not remain above 80% of the host's total normalized capacity
  for the entire test; report macOS process CPU percentage as returned by
  `ps` (which can exceed 100% on multi-core systems).
- RSS should reach a stable plateau; compare start/end and p95 rather than
  relying on one sample.
- Any failed guardrail stops progression to the next Bot tier until profiled.

M6-A is not marked passed until the user runs the 10-Bot live realm protocol
and shares the actual server diagnostics plus the resource CSV summary.
CI percentile-window and sampler tests are synthetic only.

### Unified M6 load report

Added `tools/analyze_worldserver_load.py` to combine the worldserver log's
60-second tick/model metric windows with the CPU/RSS CSV. It produces one
JSON artifact per phase and flags the provisional p95/p99, provider failure
and handler-exception checks. It does not invent missing log metrics: absent
tick/model windows are explicitly marked false.

Example after each 10-minute phase:

```bash
python3 tools/capture_worldserver_resources.py \
  --pid "$WORLD_PID" --duration 600 --interval 1 \
  --output artifacts/m6-a1-resources.csv

python3 tools/analyze_worldserver_load.py \
  --log /path/to/worldserver.log \
  --resources artifacts/m6-a1-resources.csv \
  --bots 10 --phase A1-no-model \
  --output artifacts/m6-a1-report.json
```

For A2 and A3, pass the A1 JSON report as the same-host baseline:

```bash
python3 tools/analyze_worldserver_load.py \\
  --log /path/to/worldserver.log \\
  --resources artifacts/m6-a2-resources.csv \\
  --bots 10 --phase A2-model \\
  --baseline-report artifacts/m6-a1-report.json \\
  --output artifacts/m6-a2-report.json

python3 tools/analyze_worldserver_load.py \\
  --log /path/to/worldserver.log \\
  --resources artifacts/m6-a3-resources.csv \\
  --bots 10 --phase A3-social \\
  --baseline-report artifacts/m6-a1-report.json \\
  --output artifacts/m6-a3-report.json
```

Preserve all three CSV and JSON files so the same-host baseline can be
compared against model/runtime and social-chat overhead. The report calculates
WorldScript callback P95 regression percentage plus CPU P95 and RSS P95
deltas. It checks the 20% callback P95 regression guardrail and keeps raw
deltas in JSON. The report parser is deterministic and covered by
Linux, macOS and Windows CI; actual process/server measurements still come
only from the user's Mac test realm.

The report utility prints `LOAD_REPORT=CREATED` to mean parsing and JSON
artifact generation succeeded. This is deliberately not called PASS: the
individual `checks` in the JSON must be reviewed for each phase, and A1
(model disabled) is expected not to contain model-runtime metric windows.
