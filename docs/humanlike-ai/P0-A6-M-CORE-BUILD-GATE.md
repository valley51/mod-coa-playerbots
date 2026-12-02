# P0-A6-M — CoA full-build gate

## Current result

**Full CoA module/worldserver build: NOT RUN.** The GitHub Actions workflow in
this repository compiles standalone policy/contract tests. It does not compile
`module/src/BotWorldScript.cpp`, `WorldParties.cpp`, or the complete module
against the target CoA core.

The core checkout inspected for this gate was
`Conquest-of-AzerothCore/azerothcore-wotlk-coa`, `main`, commit
`538faa963fa7cc1b1bfd468cbf15bcbd191e77a4`. This is a public reference
snapshot, not proof that it matches the user's private/local Windows build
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

## Required local build gate

On the Windows CoA development checkout:

1. Reconcile the missing core APIs listed above; do not overwrite unrelated
   working-tree changes.
2. Run the recursive module mirror.
3. Apply the Ascension bridge patch if the local checkout lacks it.
4. Run the full preflight and keep its output with the build log.
5. Re-run CMake configure after new module source files are mirrored.
6. From the configured Visual Studio x64 environment, run
   `ninja worldserver`.
7. Record the exact CoA core HEAD, core working-tree diff, compiler version,
   CMake cache options, and first failing compiler/linker diagnostic.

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

After installing Ollama and pulling the configured model on the Windows host,
run a synthetic-only smoke test from the module repository:

```powershell
ollama pull llama3.2:3b
python tools/smoke_test_ollama.py --endpoint http://127.0.0.1:11434/api/generate --model llama3.2:3b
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
