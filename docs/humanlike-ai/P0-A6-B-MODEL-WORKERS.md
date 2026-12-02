# P0-A6-B — Fixed Model Workers and Result Mailbox

## Status

Implemented additively on `feature/humanlike-ai-p0-a`. The worker pool is a standalone execution primitive and is deliberately not wired into BotAI, WorldBrain, PlayerScript or BotWorldScript yet. No model provider is configured or enabled at runtime.

## Files

- `module/src/humanlike/ModelWorkerPool.h`
- `module/src/humanlike/ModelResultMailbox.h`
- `module/tests/humanlike_model_worker_tests.cpp`

The model queue also gained `CancelAll()` for worker-pool shutdown. Tests are included in `tools/run_training_tests.py` and `.github/workflows/humanlike-tests.yml`.

## Fixed worker topology

- Worker count is fixed at construction from the supplied provider instances.
- Maximum supported worker count: 16.
- One provider instance is moved into each worker; SDK thread safety is not assumed.
- No thread, provider process, HTTP client or model instance is created per bot.
- The pool is one-shot: provider instances are moved into worker ownership; create a new pool to restart.
- Default idle wait is 50 ms; request submission wakes one worker.
- The pool is not instantiated by the module in this milestone.

For a 1,000+ bot population, the design is a small fixed worker set serving a bounded shared request queue, not 1,000 model threads. The default request queue capacity is 1,024; result mailbox capacity defaults to 2,048.

## Worker execution

Each worker:
1. Takes the next request from `ModelRequestQueue`.
2. Calls the provider outside queue/mailbox locks and outside all game/world/map threads.
3. Catches provider exceptions and converts them to a provider error status.
4. Checks cancellation/shutdown after provider completion.
5. Validates the result using `ValidateModelResult`.
6. Posts a compact `ModelCompletion` to the bounded result mailbox.
7. Caches only validated successful results; provider success is not treated as failure if the mailbox is full.
8. Reports provider success/failure to the circuit breaker.
9. Completes the in-flight queue entry on every terminal path.

The worker does not retain Player, Map, WorldSession, Group or Creature pointers. Completions contain bot GUID, context key, request ID, status, result and a shared cancellation token.

## World result mailbox

- Bounded capacity: 2,048 by default.
- Worker posts are non-blocking apart from a short bounded mutex critical section; full mailbox drops the newest completion and increments a metric.
- World thread calls `Drain(limit, nowMs, out)`; at most `limit` queued entries are inspected, including expired/cancelled entries.
- Successful results are discarded after their result expiry.
- Failure statuses expire after five seconds.
- `CancelBot` removes queued results for a bot and cancels their shared tokens.
- `Clear` cancels and removes all queued completions during shutdown.
- World consumers must check the cancellation token again immediately before applying a result, then resolve the bot GUID and revalidate current session/world/context state. Never store raw Player pointers in a mailbox DTO.

## Cancellation and shutdown

- Request ID and bot GUID cancellation reach in-flight provider tokens.
- Pool shutdown sets the stopping flag, cancels all queued/in-flight requests, wakes workers and joins the fixed thread set.
- C++ cannot safely terminate a thread blocked in a third-party SDK. Every real provider adapter MUST enforce the request deadline and cooperate with cancellation. If a provider violates that contract, shutdown join can wait for that provider; this is a provider implementation failure, not something the world thread can safely repair by detaching a thread that still references the pool.
- The worker pool must be stopped before its queue/mailbox are destroyed.
- The world thread must stop draining/applying results before world teardown; clear the mailbox during shutdown.

## Metrics

Worker metrics:
- started/stopped worker counts;
- completed and provider-success counts;
- provider failures and exceptions;
- invalid result count;
- cancellations;
- mailbox drops;
- active and configured worker count.

Mailbox metrics:
- posted/drained;
- dropped full/expired;
- cancelled;
- current/max depth.

Queue metrics continue to expose depth, coalescing, expiry, cancellations and circuit-breaker failures.

## Tests and actual verification

`humanlike_model_worker_tests.cpp` uses cooperative fake providers and verifies:
- mailbox capacity, expiry, bounded drain and cancellation propagation;
- fixed four-worker topology;
- 1,000 unique bot requests completed through four provider instances;
- maximum simultaneous provider calls never exceeds the configured worker count;
- successful completions are validated and drained;
- clean worker stop and worker-count metrics;
- cancellation of an in-flight bot request suppresses its completion.

GitHub Actions run `46793649730` passed after the mailbox cancellation refinements: worker/mailbox suite, all existing HumanLike C++ tests, MemoryLedger stub integration, world logic and Python report tests. The later documentation-only branch-tip run `46793968327` was queued/in progress when this report was prepared.

The 1,000-request test is a synthetic queue/worker concurrency test with a fake 1 ms provider. It is not a 1,000 live-bot server test, a real model inference benchmark, or evidence that the current repository's production bot target is 1,000+. The repository's existing `AGENTS.md` and `docs/architecture.md` still describe a handful-of-companions target; that project-scope document needs explicit reconciliation with the user's newer 1,000+ target before production scale claims.

## Not included

- No WorldScript/MapScript runtime wiring.
- No dialogue delivery integration.
- No local model process/HTTP adapter.
- No GPT or Claude SDK/network adapter.
- No API keys, endpoints, secrets or provider configuration.
- No full CoA module build or live server test.

These remain separate gates. Existing curated dialogue and C++ game behavior remain unchanged.
