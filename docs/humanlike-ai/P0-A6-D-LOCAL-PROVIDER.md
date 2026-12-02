# P0-A6-D — Local Model Provider Boundary

## Scope and safety

This milestone adds an opt-in Ollama-compatible `/api/generate` provider adapter over an injected HTTP transport interface. It is deliberately not started by `ModelRuntime` and is not wired into WorldScript, BotAI, MapScript or gameplay.

- Disabled by default; callers must explicitly set `LocalModelConfig::enabled`.
- Loopback-only endpoint validation prevents accidental cloud egress.
- The adapter accepts only bounded trusted C++ context JSON and rejects common credential/PII field names before transport.
- The worker-supplied deadline is converted to a bounded transport timeout (maximum 30 seconds).
- Cancellation is passed through to the transport and checked before/after the request.
- Only the Ollama `response` text field is accepted; no action, spell, movement, SQL or command payload exists in the result contract.
- Existing `ValidateModelResult` remains the final output gate.

## Files

- `module/src/humanlike/LocalModelProvider.h`
- `module/tests/humanlike_local_model_provider_tests.cpp`

## Important implementation boundary

This milestone defines and tests the provider adapter contract, request construction, loopback policy, bounds, cancellation mapping, and output validation. The platform HTTP transport is intentionally injected: this avoids adding a new networking dependency or creating sockets on game threads. A concrete Windows/Linux transport implementation and real Ollama smoke test are a separate gate before enabling the provider in a server build.

## Verification

The standalone test uses a fake transport and covers opt-in, loopback-only endpoint, bounded timeout, sensitive-field rejection, cancellation, unavailable/timeout mapping, and invalid/oversized output. This is not a real Ollama inference test, not a full CoA build, and not a 1,000-live-bot capacity test.
