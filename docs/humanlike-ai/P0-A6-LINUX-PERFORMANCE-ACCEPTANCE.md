# P0-A6 Linux performance acceptance environment

## Approved execution route: L3 first

The project decision is to skip the 10-Bot A1/A2/A3 phases and the 25–100 Bot L2 phases. The next live capacity test is L3 on the designated Linux test server. The old A1/A2/A3 procedures below remain available as diagnostic tooling reference only; they are not prerequisites for this approved L3-first route.

Mandatory sequence:
1. L0: Linux deployment artifact preflight must pass.
2. L3-250: test exactly 250 online Bots for 15 minutes.
3. Review the L3-250 report and all hard-stop conditions before increasing population.
4. L3-500: test exactly 500 online Bots for 15 minutes, using the L3-250 report as the same-host scaling reference.
5. Only after L3-500 passes, prepare a separate L4 1,000+ capacity plan.

For L3, both the local model runtime and SocialChat must be enabled. Start with a fixed `CoaBots.HumanLike.Model.Workers = 2` (within the implementation's supported 1–4 range) and keep the same model tag, endpoint and worker count for both L3 stages. If the 250-Bot stage shows provider queue growth or excessive latency, do not advance to 500; tune and repeat L3-250 first. Do not change worker count between L3-250 and L3-500 without rerunning L3-250.

L3-250 is not compared against a 10-Bot baseline. L3-500 must reference the passing L3-250 JSON report; the report displays scaling deltas for WorldScript P95, CPU P95, RSS P95 and provider P95 without pretending that different Bot populations are an apples-to-apples latency baseline.


## Environment policy

- macOS is the primary development and functional-validation environment.
- Do not run Bot-count load tests, prolonged resource captures, or capacity tests on the Mac development host.
- All live load and capacity acceptance (10/25/50/100/250/500/1,000+ Bots and 24–72 hour soak) runs on the designated Linux test server.
- CI unit tests are not live load tests and remain enabled on macOS/Linux/Windows runners.
- Keep the existing PR draft; this work does not authorize production deployment or merging.

## Linux prerequisites

- Linux kernel exposing procfs at `/proc`.
- Python 3.10+ (standard library only).
- Access to the worldserver PID and its log file.
- For cgroup-v2 memory observations, the process must be in a visible cgroup-v2 hierarchy under `/sys/fs/cgroup`. Missing cgroup data is reported as unavailable, not zero.
- Run the sampler as the same user or a user permitted to read `/proc/<pid>/stat` and `/proc/<pid>/status`.

## Resource sampler semantics

`tools/capture_worldserver_resources_linux.py` samples the target process without creating workload.

CSV columns:
- `elapsed_s`: monotonic elapsed time from capture start.
- `cpu_pct`: process CPU as percent of one logical CPU; 100 means one fully occupied logical CPU. Values can exceed 100 for multithreaded work.
- `cpu_cores`: equivalent logical CPU cores consumed.
- `cpu_host_pct`: process CPU normalized by host logical CPU count.
- `rss_mb`: process resident set size from `/proc/<pid>/status`.
- `cgroup_memory_current_mb`, `cgroup_memory_limit_mb`: cgroup-v2 memory usage/limit when visible; blank if unavailable or unlimited.

The CSV retains the `elapsed_s,cpu_pct,rss_mb` columns required by the existing cross-platform report analyzer. Do not compare Linux CPU percentages directly with macOS `ps %CPU` unless the measurement semantics are normalized first.

## L0 deployment artifact preflight

Before any L1 Bot test, run the read-only deployment preflight on the designated Linux test host. It verifies:
- Linux platform and Python version.
- The exact CoA core and module Git HEADs supplied by the operator.
- Required CoA API surface and byte-for-byte module source mirror.
- A runnable 64-bit ELF `worldserver` binary matching the host architecture.
- Dynamic library dependencies (no unresolved `not found` entries).
- Safe initial config: `CoaBots.Enable=1`, model runtime disabled, SocialChat disabled.
- Core/module worktree status and the resolved artifact paths.

It does not start or stop worldserver, restart services, change config, create Bots, or generate traffic. It records the worldserver binary SHA-256 plus tracked-diff and untracked-file fingerprints for both core and module worktrees. This preserves provenance when required CoA API patches exist locally but have not been committed, instead of silently treating the Git HEAD as the entire source state. A PASS means the deployment artifacts are structurally ready for a controlled server start; it is not a full-build proof or a performance result.

Example:

```bash
python3 tools/linux_deployment_preflight.py \
  --core-root /srv/coa/azerothcore-wotlk-coa \
  --module-root /srv/coa/mod-coa-playerbots \
  --worldserver /srv/coa/azerothcore-wotlk-coa/build/bin/worldserver \
  --config /srv/coa/azerothcore-wotlk-coa/etc/worldserver.conf \
  --expected-core-sha "$(git -C /srv/coa/azerothcore-wotlk-coa rev-parse HEAD)" \
  --expected-module-sha "$(git -C /srv/coa/mod-coa-playerbots rev-parse HEAD)" \
  --output artifacts/linux-m6/l0-preflight.json
```

The module source mirror must be synchronized before this check. If the core working tree contains required local API patches, preserve its status/diff as part of the build evidence rather than silently discarding them.

## Read-only phase preflight

Before each live phase, run the preflight on the designated Linux test server. It refuses to run on macOS/Windows and does not start load, change config, restart services, or issue model generation requests.

The preflight checks:
- Linux platform, Python version, target PID and executable name (`worldserver`).
- For L3, Bot master switch and spawn auto-login enabled, spawn cap 500–1,000, batch size 1–5 and batch interval 500–60,000 ms.
- Readable worldserver log and selected config file.
- Phase-specific model/social toggles and worker count.
- For A2/A3 only, loopback Ollama `/api/tags` reachability and configured model presence; the port is derived from `CoaBots.HumanLike.Model.Endpoint` unless an explicit loopback override is supplied.
- Host CPU, RAM, kernel, process RSS and cgroup-v2 visibility.

Example for A1:

```bash
PID="$(pgrep -n -x worldserver)"
python3 tools/linux_load_preflight.py \
  --pid "$PID" \
  --log /absolute/path/to/worldserver.log \
  --config /absolute/path/to/worldserver.conf \
  --phase A1-no-model \
  --output artifacts/linux-m6/m6-a1-preflight.json
```

Use `--phase L3-250` or `--phase L3-500` for the approved L3-first capacity route. Both require model and SocialChat enabled, a configured worker count from 1 to 4, and the configured model to appear in Ollama's installed model list. L3-500 additionally requires the prior L3-250 report in the phase runner. A1/A2/A3 remain legacy diagnostic modes and are not prerequisites. The preflight output records `live_load_started: false`; it is not a load test and does not constitute performance acceptance.

## Automated phase runner

Use `tools/run_linux_load_phase.py` for the controlled evidence capture. It:
1. Enforces Linux-only execution.
2. Runs the read-only phase preflight.
3. Opens the existing worldserver log and records its current byte offset.
4. Samples process CPU/RSS/cgroup memory for the requested interval.
5. Saves only log bytes appended during that capture.
6. Produces phase JSON and Markdown reports.
7. Requires a matching A1 baseline for A2/A3 (same Bot count, CPU model and logical CPU count).

The runner does not create Bots, generate chat traffic, restart services, edit configuration, or send model prompts. Configure the selected phase manually before running it; for A3, start the separately approved controlled chat workload yourself.

A1 example:

```bash
PID="$(pgrep -n -x worldserver)"
python3 tools/run_linux_load_phase.py \
  --pid "$PID" \
  --log /absolute/path/to/worldserver.log \
  --config /absolute/path/to/worldserver.conf \
  --phase A1-no-model \
  --bots 10 \
  --duration 600 \
  --interval 1 \
  --output-dir artifacts/linux-m6 \
  --commit-sha "$(git -C /path/to/mod-coa-playerbots rev-parse HEAD)" \
  --core-sha "$(git -C /path/to/CoA rev-parse HEAD)"
```

A2 example (requires the A1 JSON produced above):

```bash
PID="$(pgrep -n -x worldserver)"
python3 tools/run_linux_load_phase.py \
  --pid "$PID" \
  --log /absolute/path/to/worldserver.log \
  --config /absolute/path/to/worldserver.conf \
  --phase A2-model \
  --bots 10 \
  --duration 600 \
  --interval 1 \
  --baseline-report artifacts/linux-m6/A1-no-model-report.json \
  --output-dir artifacts/linux-m6
```

A3 uses `--phase A3-social` and the same A1 baseline. It does not create the controlled chat traffic; use the approved test harness separately and document its rate. Each phase creates `<phase>-preflight.json`, `<phase>-resources.csv`, `<phase>-worldserver.log`, `<phase>-report.json`, and `<phase>-report.md`.

The process returns exit code 0 for a passing report, 2 for a completed but failing acceptance report, and 1 for an execution/preflight error. A report is PASS only if all required checks pass, including at least three WorldScript metric windows and (for A2/A3) at least three model metric windows. A1 intentionally has no model metrics; their absence is expected and is not a failure. A1/A2/A3 remain 10-Bot validation phases; do not use these results to claim larger capacity.

## Single phase capture

Create a distinct artifact set for each phase. Confirm the actual Bot count and config before starting. The runner records `--bots` as the operator's expected count and cross-checks it against the authoritative `online_bots` field emitted by `BotMgr::GetOnlineBotCount()` in every WorldScript diagnostics window. The report fails if the field is absent, changes during the phase, or differs from `--bots`. Preserve the server log slice as the evidence source. Do not change Bot count or unrelated server settings during a phase.

```bash
mkdir -p artifacts/linux-m6
PID="$(pgrep -n -x worldserver)"
test -n "$PID" || { echo "worldserver not found" >&2; exit 1; }

LOG="/absolute/path/to/worldserver.log"
START_LINE="$(wc -l < "$LOG")"

python3 tools/capture_worldserver_resources_linux.py \
  --pid "$PID" --duration 600 --interval 1 \
  --output artifacts/linux-m6/m6-a1-resources.csv

tail -n +$((START_LINE + 1)) "$LOG" \
  > artifacts/linux-m6/m6-a1-worldserver.log

python3 tools/analyze_worldserver_load.py \
  --log artifacts/linux-m6/m6-a1-worldserver.log \
  --resources artifacts/linux-m6/m6-a1-resources.csv \
  --bots 10 --phase A1-no-model \
  --output artifacts/linux-m6/m6-a1-report.json
```

The sampler prints `LINUX_LOAD_CAPTURE=CREATED`; this means only that a CSV was created. Review every report check. The report analyzer's `LOAD_REPORT=CREATED` is likewise not an acceptance PASS.

## Planned live phases

| Phase | Bot count | Model runtime | Workers | Social chat | Duration |
|---|---:|---|---:|---|---:|
| L0 | 0 | Off | 0 | Off | Preflight only |
| L3-250 | 250 | On | 2 (fixed) | On, controlled human stimulus | 15 min |
| L3-500 | 500 | On | Same as L3-250 | On, same stimulus rate | 15 min |
| L4 | 1,000+ | Capacity plan based on L3 evidence | Bounded | Controlled | Separate approval |
| L5 | Validated target | Production-like | Fixed | Production-like | 24–72 hours |

A1/A2/A3 and L2 are skipped in the approved route. L3-250 runs without a 10-Bot baseline. L3-500 requires the L3-250 JSON report with the same host identity, module SHA, CoA core SHA, worldserver config SHA-256, model tag, endpoint and worker count. Do not infer L4 capacity from L3 results.

## Online Bot count evidence

The WorldScript tick diagnostic appends `online_bots=<count>`, sourced from `BotMgr::GetOnlineBotCount()`. The method counts tracked bot sessions with a live Player and does not allocate a temporary vector. The report records every observed count and requires:
- a count on every WorldScript diagnostics window;
- one stable count across the captured phase;
- exact equality with the operator-supplied `--bots` expected value.

A missing field (including logs produced by older binaries), a count change during the sample, or an argument mismatch fails acceptance. The runner does not spawn or despawn Bots; operators must hold the target population steady for each phase.

## Model inference latency telemetry

The HumanLike model worker diagnostics now emit bounded-window latency percentiles, in microseconds:
- `queue_wait_*_us`: time from request enqueue timestamp to worker pickup.
- `provider_latency_*_us`: time spent inside the provider `Generate()` call (including HTTP transport and local inference wait).
- `end_to_end_*_us`: enqueue-to-provider-completion time.

Each metric family includes sample count and P50/P95/P99. The windows are fixed-memory and are summarized only during the diagnostics interval. They contain aggregate timings only: prompts, generated text, request context and Bot GUIDs are not written to these diagnostics.

For A2/A3, a passing phase requires at least one measured provider-latency sample and at least three model diagnostics windows. The report records percentiles but does not impose an arbitrary absolute inference-latency ceiling; establish a suitable target from the selected Linux hardware/model and observed service quality before capacity claims.

## L3 operator procedure

Run these commands only on the isolated Linux test realm after L0 passes. Keep unrelated players, scheduled jobs and external load generators out of the test environment unless they are part of the explicitly recorded workload.

Before the 250-Bot phase:
- Confirm `CoaBots.Enable = 1`.
- Set `CoaBots.HumanLike.Model.Enable = 1`.
- Set `CoaBots.HumanLike.SocialChat.Enable = 1`.
- Set `CoaBots.HumanLike.Model.Workers = 2`.
- Confirm the Ollama model is installed and reachable on the configured loopback endpoint.
- Keep the existing gradual spawn safety settings: `CoaBots.RandomSpawn.MaxCount = 1000`, `CoaBots.RandomSpawn.AutoLogin = 1`, `CoaBots.RandomSpawn.BatchSize = 5`, `CoaBots.RandomSpawn.BatchIntervalMs = 500`; L3 preflight rejects a batch size above 5 or interval below 500 ms. Do not accelerate batches to force the population online.

Use the existing admin command `.botcmd spawnrandom 250` on the test realm, then wait until the authoritative WorldScript diagnostics report exactly 250 online Bots. The phase runner does not create Bots. Keep the population stable throughout the capture.

L3-250:

```bash
PID="$(pgrep -n -x worldserver)"
python3 tools/run_linux_load_phase.py \
  --pid "$PID" \
  --log /absolute/path/to/worldserver.log \
  --config /absolute/path/to/worldserver.conf \
  --phase L3-250 \
  --bots 250 \
  --duration 900 \
  --interval 1 \
  --output-dir artifacts/linux-m6/l3-250 \
  --commit-sha "$(git -C /srv/coa/mod-coa-playerbots rev-parse HEAD)" \
  --core-sha "$(git -C /srv/coa/azerothcore-wotlk-coa rev-parse HEAD)"
```

Only if L3-250 passes and the operator reviews its CPU, RSS, WorldScript, provider latency, queue and exception metrics, add another 250 Bots using the same gradual spawn policy. Wait for exactly 500 online Bots and repeat the same controlled workload and config.

L3-500:

```bash
PID="$(pgrep -n -x worldserver)"
python3 tools/run_linux_load_phase.py \
  --pid "$PID" \
  --log /absolute/path/to/worldserver.log \
  --config /absolute/path/to/worldserver.conf \
  --phase L3-500 \
  --bots 500 \
  --duration 900 \
  --interval 1 \
  --baseline-report artifacts/linux-m6/l3-250/L3-250-report.json \
  --output-dir artifacts/linux-m6/l3-500 \
  --commit-sha "$(git -C /srv/coa/mod-coa-playerbots rev-parse HEAD)" \
  --core-sha "$(git -C /srv/coa/azerothcore-wotlk-coa rev-parse HEAD)"
```

The runner verifies the authoritative Bot count in every diagnostics window. For L3 it requires at least five WorldScript windows, five model windows, at least one provider latency sample, zero handler/provider exceptions, queue-full rejections, expired requests and mailbox/advisory drops, no sample overwrites, peak request queue depth within its configured capacity, the existing tick P95/P99 ceilings, and an empty model request queue/advisory inbox at the last sample. L3-500 also requires the passing L3-250 report and unchanged host/model/worker settings.

Stop the test and do not advance if worldserver crashes/restarts, the Bot count becomes unstable, memory approaches the cgroup/host limit, the model queue keeps growing, provider failures/exceptions occur, mailbox/advisory drops appear, or the WorldScript P95/P99 ceilings are exceeded. Preserve the partial artifacts and logs; do not restart and silently continue the same phase.

For SocialChat stimulus, use a controlled test account and a documented low-rate cadence (start at one eligible message every 10–15 seconds). Record the number of human players and stimulus rate in the test notes. The runner does not send messages or fabricate Bot traffic.

## Required evidence

For every phase preserve:
1. Exact Git commit SHA and CoA core SHA.
2. OS/kernel, CPU model, logical CPU count, RAM, storage, and cgroup limits.
3. Actual online Bot count, human player count, model name, worker count and config flags.
4. Server log slice, resource CSV and JSON report.
5. WorldScript callback p50/p95/p99 and (separately) full AzerothCore world-loop/map-update timing if core instrumentation is installed.
6. Provider latency, queue depth, cumulative failures, timeouts, mailbox/advisory drops and handler exceptions for model phases.
7. RSS trend and cgroup memory trend where available.

Do not label module WorldScript callback latency as full world-loop latency. Do not infer 1,000+ Bot capacity from unit tests or the 250/500-Bot L3 phases alone.
