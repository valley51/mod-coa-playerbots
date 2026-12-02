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

Windows uses WinHTTP with `WINHTTP_ACCESS_TYPE_NO_PROXY`; Linux uses non-blocking IPv4 loopback sockets and bounded polling. Both transports now require a bounded Content-Length and reject incomplete or overlong response bodies. The POSIX parser also rejects chunked transfer; the WinHTTP branch uses WinHTTP's decoded body stream and checks the exact byte count against the advertised length.

## Verification

- Linux GitHub Actions run #175 passed all existing HumanLike suites, model worker/runtime tests, local provider tests, local transport boundary tests, world logic tests and Python report tests.
- The provider test uses a fake transport. The transport test checks a closed local port, pre-cancelled requests and rejection of external URLs.
- No real Ollama inference test, Windows MSVC run, full CoA build or live server test is yet claimed.
- A Windows MSVC CI job is now configured to compile and execute the complete standalone test runner, including the WinHTTP transport branch.

## Remaining gates

1. Windows MSVC CI must pass.
2. Add a local mock HTTP-server integration test for request/response exchange, HTTP error status, timeout and malformed/truncated bodies.
3. POSIX mock-server integration currently asserts the 150ms timeout result. Windows integration verifies delayed responses and truncated-body rejection. A strict Windows receive-timeout assertion remains a separate gate because the hosted WinHTTP delayed-response test was nondeterministic.
4. Run a real Ollama smoke test on a developer machine with the model service installed.
5. Full CoA build and staged live load tests remain separate production gates.

## Runtime integration audit (next milestone)

The current module lifecycle already calls:
- `GlobalModelRuntime().Initialize()` from `BotWorldScript::OnStartup`;
- `GlobalModelRuntime().Update(..., 32)` from `BotWorldScript::OnUpdate`;
- `GlobalModelRuntime().Shutdown()` from `BotWorldScript::OnShutdown`;
- `CancelBot` on bot logout, death and map change.

No production call to `ModelRuntime::Start` exists yet. This is intentional at this gate: adding a running provider without a defined, useful completion consumer would spend inference resources while discarding output. The next runtime milestone must introduce a disabled-by-default configuration, an explicit bounded consumer for advisory results, and lifecycle tests before enabling any provider. It must not attach model output to combat, movement, target selection, loot or other authoritative game mutations.

## P0-A6-G — gated runtime integration

- Added `CoaBots.HumanLike.Model.Enable` (default `0`), `Workers` (clamped to 1..4) and `TimeoutMs` (clamped to 250..30000).
- On world startup, when bots are enabled and the explicit model flag is enabled, BotWorldScript starts the fixed worker pool with the loopback local provider. The model name is currently fixed to `llama3.2:3b` and the endpoint to `127.0.0.1:11434`.
- Worker completions are delivered on the world thread into a bounded 1,024-entry text-only advisory inbox. The inbox supports exact bot/context/task/locale retrieval, replacement, expiry, cancellation and metrics.
- Logout, death, map transfer and world shutdown clear pending advisory items. No Player/Map/Session pointers are captured by model callbacks.
- No gameplay subsystem currently submits model requests or consumes inbox items. This integration validates lifecycle and safe result storage only; it intentionally does not enable inference-driven dialogue/combat/movement behavior.
- The local model flag remains off by default. No production model call occurs unless an operator explicitly enables it.

## P0-A6-H1/H2 — privacy-safe social request foundation

- Added `SocialDialogueRequest.h` with a fixed-schema, integer-only context builder for greeting, question, help, party, trade and shared-encounter interaction categories.
- Request context may include map/zone, bot level, sociability, social initiative and bounded relationship scores.
- Raw chat text, player/bot names, GUIDs, account/session data, coordinates and arbitrary strings are never serialized into the model prompt. The counterparty GUID is used only as an opaque local deduplication salt for `contextKey`.
- Requests are bounded to 500–10,000ms lifetime and 240-byte dialogue responses; locale and interaction enums are validated.
- Added standalone tests for privacy, enum validation, numeric clamping, stable context keys and deadline overflow.
- This is a request-construction foundation only. A verified social event producer and a consumer that sends/display approved dialogue are not yet wired. Do not interpret CI success as end-to-end NPC/player dialogue.

### Party-formation event producer

- `WorldParties::TryForm` now emits one advisory request in each direction for every successfully formed companion-bot pair, after the real group and relationship events have been recorded.
- The producer uses the existing `BrainState` persona sociability and relationship scores, plus map/zone/level and the `PartyFormed` event kind.
- Submission only enqueues a bounded DTO through `ModelRuntime::Submit`; it performs no model/network work in the party-formation path.
- This producer only runs when the existing temporary-party feature is enabled (`CoaBots.WorldBrain.TemporaryParties=1`) and the local-model runtime is separately enabled. Both remain independent opt-ins.
- The completion still lands in the advisory inbox. No user-visible chat delivery or autonomous gameplay behavior is implemented by this producer.

### Latest standalone verification

- GitHub Actions run #209 passed on commit `0766a7dc571413501007abae4393ea8902a04032` on both Ubuntu/GCC and Windows/MSVC.
- This run includes the social dialogue request privacy/bounds tests and the provider locale prompt mapping test.
- The workflow compiles the standalone test targets. It does not compile `WorldParties.cpp` or `BotWorldScript.cpp` against the target CoA core; full module compilation remains an explicit gate.

## P0-A6-I1/I2/I6 — social advisory consumption gate

- Added `SocialDialogueConsumer.h`, a world-thread-only consumer gate with a 30-second per-directed-pair cooldown and a 4,096-pair bounded tracking table.
- The consumer rebuilds the privacy-minimized request key from the current bot/counterparty context before taking an Inbox result. Changed map/zone/level/persona/relationship context does not match the old result key.
- Expired old-context candidates are pruned by the Inbox; logout, death, map transfer and world shutdown clear the bot's cooldown state.
- `WorldParties::Update` re-resolves the current leader/member Player and Group objects on the world thread, skips missing/dead/combat/different-map members, and attempts to consume one result in each direction.
- Successfully consumed candidates are currently recorded as a bot brain event, DEBUG log entry and `DialogueInteraction` memory event. They are not yet sent as PARTY chat. The repository snapshot does not expose the exact target-core chat dispatch API/signature, and bot-only temporary parties have no human recipient; do not infer that a visible chat line was delivered.
- Added cross-platform standalone tests for cooldown, stale-context rejection, expiry pruning, independent counterparties and bot cleanup.
- Latest known full cross-platform test before the final include-only cleanup is run #222; the newest branch commit is `fecbbf60b6485ad4f122ee993acfdb601501f323`, which requires its own CI confirmation.

## P0-A6-J1/J2 — validated PARTY chat dispatch

- Verified the target CoA core chat path against `Conquest-of-AzerothCore/azerothcore-wotlk-coa` main: `ChatHandler::BuildChatPacket(WorldPacket&, ChatMsg, Language, WorldObject const*, WorldObject const*, std::string_view, ...)`, `Group::BroadcastPacket(WorldPacket const*, bool, int group, ObjectGuid ignore)`, `Group::GetMemberGroup(ObjectGuid)`, and the group-chat script gates `OnPlayerCanUseChat` / `OnPlayerAfterChat`.
- `WorldParties::ConsumePartyDialogue` now revalidates current group membership, calls the normal group-chat pre-send hook, builds a `CHAT_MSG_PARTY` / `LANG_UNIVERSAL` packet using the bot as sender, broadcasts only to the bot's subgroup, and invokes the normal after-chat hook.
- The existing result validator rejects control characters and markup before delivery; the dispatch also enforces non-empty text and a 240-byte limit.
- The consumer's per-directed-pair cooldown remains 30 seconds. No model/network I/O occurs during dispatch.
- This is a source-level API match, not yet a full CoA module compile or live-client verification. Temporary parties currently contain companion bots only; a human player will not see those party messages unless later grouped into a supported player-facing group flow.
