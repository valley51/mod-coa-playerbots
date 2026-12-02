# P0-A6 — Asynchronous Model Provider Contract

## Status

P0-A6 is implemented as a provider-neutral, header-only contract and pure regression suite. It introduces no runtime provider, no network dependency, no API key/configuration, and no change to BotAI or world/map hot paths. It is safe to merge only after the actual CoA module build and remaining P0-A4/A5 database validation gates are completed.

## Files

- `module/src/humanlike/ModelProvider.h`
- `module/src/humanlike/ModelRequestQueue.h`
- `module/src/humanlike/ModelResultValidator.h`
- `module/tests/humanlike_model_contract_tests.cpp`

The headers are standard-library-only and do not need CMake source registration. The test is included in `tools/run_training_tests.py` and `.github/workflows/humanlike-tests.yml`.

## Provider-neutral contract

`IModelProvider::Generate(request, result)` is intentionally synchronous at the adapter boundary because many SDKs are blocking. Its contract explicitly requires invocation only from a dedicated worker thread. Local model, GPT and Claude adapters can implement this interface independently; no vendor SDK is included or linked into the module.

The result is text-only:
- request ID;
- allow-listed task enum;
- allow-listed locale enum;
- generation/expiry timestamps;
- confidence 0..100;
- bounded text.

There are no model-result fields for spell casts, target selection, movement, trade, loot, SQL, commands, guild actions or permission changes. The model cannot directly execute a game action through this API.

## Request queue

- Global queue capacity: 1,024 requests by default.
- Context payload: maximum 4,096 bytes, built by trusted C++ code from allow-listed game state.
- Request lifetime: maximum 120 seconds.
- Response cap: maximum 2,048 bytes at the queue contract; validator applies lower task-specific limits.
- Dedupe key: bot GUID + context key + task + locale.
- Priority: Background, Normal, Interactive; priority only changes worker dequeue order.
- Cancellation: request ID and bot GUID; cancellation propagates through a shared atomic token to in-flight providers.
- In-flight requests remain deduplicated until the worker calls `Complete(requestId)`.
- Expired and cancelled queued requests are removed before dispatch.
- No queue worker or thread is created by the module in this milestone.

## Cache

- Bounded cache capacity: 2,048 entries by default.
- Cache key includes bot GUID, immutable context key, task and locale; one bot cannot receive another bot's cached private dialogue context.
- Cache writes require `ValidateModelResult` to pass.
- Cache TTL is bounded to one hour and also capped by the provider result expiry.
- Expired entries are removed on lookup; FIFO eviction is bounded.

Callers must construct a stable context key from the canonical allow-listed context snapshot. Do not use raw chat text, names, account identifiers or secrets as cache keys.

## Circuit breaker

- Default opens after 3 consecutive provider failures.
- Cooldown: 30 seconds by default.
- After cooldown, only one half-open worker dequeue is allowed.
- A successful provider call resets the breaker.
- A failed half-open probe reopens the breaker.
- Queue producers can continue enqueueing while the provider is unavailable; requests expire naturally and remain bounded. The worker must use `TakeNext` to reserve the half-open probe and report every provider result.

## Output validation

`ValidateModelResult` rejects:
- request ID mismatch;
- task/locale mismatch;
- cancelled or expired requests;
- result timestamps outside request lifetime;
- empty text;
- output over task-specific byte limits (dialogue/encounter 240; summaries 1,024);
- control characters;
- markup delimiters (`<`, `>`, backtick);
- confidence outside 0..100.

The validator treats model output as untrusted text. Even a valid result is advisory, short-lived and must be revalidated against current world state before display. Dialogue must still pass existing dialogue cooldown, anti-repeat, locale and channel rules. Summary text is not executable and must not be fed back as privileged instructions.

## Allowed first use cases

1. Optional dialogue candidate generation with curated DialoguePool fallback.
2. Offline persona summaries.
3. Offline encounter flavor text.
4. Batch/offline analysis of anonymized aggregate outcomes.

Forbidden in this milestone and subsequent P0-A6 adapters:
- combat, target, movement or rotation decisions;
- spell/item use or any world mutation;
- trading, auction, loot, guild or group actions;
- SQL generation/execution, GM commands or permissions;
- synchronous model/network calls from World, Map, PlayerScript, BotAI or WorldBrain threads.

## Worker integration contract for the next milestone

A future worker owner must:
1. own a fixed number of worker threads independent of bot count;
2. call `TakeNext`, then invoke the provider outside all world/map locks;
3. enforce the request deadline in the provider adapter and honor cancellation;
4. validate the returned result before caching or publishing;
5. call `Complete` on every terminal path;
6. report success/failure to the circuit breaker;
7. publish only a compact result DTO back to a world-thread mailbox;
8. revalidate current bot/session/world state on the world thread before using the result;
9. use curated dialogue and deterministic C++ fallbacks on disabled, timeout, invalid output, queue-full or provider outage.

Do not add one thread, model process or HTTP client per bot.

## Test coverage

`humanlike_model_contract_tests.cpp` uses a fake provider and covers:
- successful provider contract;
- timeout and provider unavailable statuses;
- malformed request/task/locale/lifetime/output;
- control characters and markup;
- request deduplication while queued and in-flight;
- queue capacity and priority;
- queued and in-flight cancellation, including cancel-by-bot;
- expired requests and maximum lifetime;
- bot-scoped validated cache and TTL;
- provider outage, open circuit and single half-open probe.

CI run `46790123359` passed at commit `d27c3471fa0fad99421d6d72650867caa7cb50cb`. It compiles with C++20, `-Wall -Wextra -Werror`, then runs the test binary, the other HumanLike suites, world logic and Python report tests. This verifies the provider contract and pure queue/validator code only. It does not validate a real local model, cloud SDK, worker thread integration, real-time dialogue delivery or full CoA module compilation.

## Activation

No provider is enabled by this milestone. No model endpoint, secret, API key, SDK, network call or new runtime configuration is added. Existing curated dialogue and all current behavior remain unchanged.
