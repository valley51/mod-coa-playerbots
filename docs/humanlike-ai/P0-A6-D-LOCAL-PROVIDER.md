# P0-A6-D/E — Local Ollama Provider and HTTP Transport

## Scope and safety

This milestone adds an opt-in Ollama-compatible `/api/generate` provider and a concrete worker-only HTTP transport. It remains deliberately disconnected from `ModelRuntime`, WorldScript, BotAI, MapScript and gameplay.

- Disabled by default; callers must explicitly set `LocalModelConfig::enabled`.
- Endpoint validation and transport parsing permit IPv4 loopback only; the Windows transport disables proxy use.
- Request/response sizes and deadlines are bounded.
- Cancellation is checked before and after WinHTTP operations and between POSIX non-blocking poll/read/write operations.
- Common credential and personal-data field names are rejected before transport.
- Only the Ollama `response` text field is accepted; model output remains advisory text.
- Existing `ValidateModelResult` is the final output gate.

## Implementation

- `module/src/humanlike/LocalModelProvider.h`
- `module/src/humanlike/LocalModelHttpTransport.h`
- `module/tests/humanlike_local_model_provider_tests.cpp`
- `module/tests/humanlike_local_model_http_transport_tests.cpp`

Windows uses WinHTTP with `WINHTTP_ACCESS_TYPE_NO_PROXY`; Linux uses non-blocking IPv4 loopback sockets and bounded polling. The POSIX parser rejects chunked transfer and requires exact Content-Length equality.

## Verification

- Linux GitHub Actions run #175 passed all existing HumanLike suites, model worker/runtime tests, local provider tests, local transport boundary tests, world logic tests and Python report tests.
- The provider test uses a fake transport. The transport test checks a closed local port, pre-cancelled requests and rejection of external URLs.
- No real Ollama inference test, Windows MSVC run, full CoA build or live server test is yet claimed.
- A Windows MSVC CI job is now configured to compile and execute the complete standalone test runner, including the WinHTTP transport branch.

## Remaining gates

1. Windows MSVC CI must pass.
2. Add a local mock HTTP-server integration test for request/response exchange, HTTP error status, timeout and malformed/truncated bodies.
3. POSIX mock-server integration currently asserts the 150ms timeout result. Windows integration verifies delayed responses but does not yet assert a strict receive-timeout result; WinHTTP timeout behavior needs a dedicated deterministic Windows test.
4. Run a real Ollama smoke test on a developer machine with the model service installed.
5. Full CoA build and staged live load tests remain separate production gates.
