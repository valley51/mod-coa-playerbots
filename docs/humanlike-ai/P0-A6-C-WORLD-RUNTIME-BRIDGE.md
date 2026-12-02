# P0-A6-C — World Thread Model Runtime Bridge

## Status

Implemented additively on `feature/humanlike-ai-p0-a`. The runtime lifecycle and mailbox drain are connected to the existing `BotWorldScript` world hooks. No provider adapter is registered, no worker is started at server boot, and no BotAI/WorldBrain model request producer or dialogue consumer is enabled.

## Runtime integration

New file: `module/src/humanlike/ModelRuntime.h`.

The singleton `GlobalModelRuntime()` owns:
- bounded `ModelRequestQueue` (1,024);
- bounded `ModelResultMailbox` (2,048);
- optional fixed `ModelWorkerPool`;
- a world-thread completion callback;
- lifecycle and delivery metrics.

Lifecycle in `BotWorldScript.cpp`:
- `OnStartup`: initialize the runtime even when bots are disabled, so shutdown remains symmetric.
- `OnUpdate`: after `sBotMgr->Update(diff)`, call `ModelRuntime::Update(steady_clock_ms, 32)`. The runtime enforces a hard maximum of 32 inspected completions per update and invokes handlers only after releasing mailbox/lifecycle locks.
- `OnShutdown`: stop/join the model runtime before bot logout and before the mailbox/queue are destroyed.

The completion callback is deliberately registered only when a provider is explicitly supplied to `ModelRuntime::Start`. No provider is supplied by this module yet; therefore the singleton remains disabled, `Update` is a no-op and no worker thread is created. Existing curated dialogue and all game behavior remain unchanged.

## Stale-request cancellation

`BotWorldScript.cpp` PlayerScript hooks call `CancelBot(guid)` for bot:
- logout;
- death;
- map transfer.

Cancellation reaches queued requests, in-flight provider tokens and completions already posted to the mailbox. A world consumer must still re-check the shared cancellation token immediately before consuming the result because cancellation can race with a callback already being dispatched.

## World-thread validation

Each completion carries request ID, bot GUID, context key, creation/deadline timestamps, task, locale, response byte cap, status and cancellation token.

Before invoking the registered handler, `ModelRuntime::Update`:
1. discards cancelled completions;
2. re-runs `ValidateModelResult` against the immutable request metadata and current monotonic time;
3. invokes the callback on the calling thread (the WorldScript thread);
4. catches callback exceptions so they do not unwind through the world loop.

The handler contract requires the eventual consumer to:
- resolve bot GUID again through the current bot/session manager;
- verify the bot is still online and in the expected map/session;
- compare the completion context key with the current canonical context key;
- check cancellation again immediately before using the text;
- apply normal dialogue cooldown, locale, anti-repeat, channel and content policy checks;
- use C++/curated fallback for all failure or stale-result cases.

No Player/Map/WorldSession pointer is captured by a worker or stored in a completion DTO.

## Per-update budget and metrics

- Hard maximum: 32 completion entries inspected per world update, including expired/cancelled entries.
- The BotWorldScript caller currently requests a budget of 32.
- Callback execution is bounded by that same count; callback implementations must remain short and non-blocking.
- Runtime metrics include delivered callbacks, invalidated completions and callback exceptions, in addition to queue/mailbox/worker metrics.

## Tests and verification

`humanlike_model_runtime_tests.cpp` uses fake providers and verifies:
- runtime stays disabled without providers;
- fixed worker providers can be started explicitly;
- 100 model requests are completed and callbacks execute on the caller/world thread;
- result metadata is revalidated before callback;
- delivery metrics match callback count;
- bot cancellation removes posted completions;
- shutdown stops workers and clears the mailbox.

GitHub Actions run `46796211795` passed the runtime test, fixed-worker 1,000-request test, all other HumanLike suites, MemoryLedger stub integration, world logic and Python report tests.

This CI does not compile `BotWorldScript.cpp` against the full CoA core. Actual core/module build, a live server startup/shutdown test, provider adapter, request producer and dialogue consumer remain outstanding. This milestone is the world-thread bridge and lifecycle integration, not live model-powered dialogue.

## Safety boundary

- No synchronous network or model call on World/Map/BotAI threads.
- No worker startup without an explicitly supplied provider.
- No model-generated combat, movement, spell, loot, trade, SQL or permission action.
- Provider adapters must enforce deadlines and cooperative cancellation; C++ cannot safely terminate a blocked third-party SDK call.
- If the provider is disabled, unavailable, full, timed out, cancelled or invalid, the game continues with existing deterministic C++ and curated dialogue behavior.
