# P0-A6 Linux performance acceptance environment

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

Use `--phase A2-model` or `--phase A3-social` for model phases. A2 requires model enabled, SocialChat disabled and exactly one worker. A3 requires model and SocialChat enabled and exactly one worker. A1 requires model and SocialChat disabled. Model phases also require the configured model to appear in Ollama's installed model list. The preflight output records `live_load_started: false`; it is not a load test and does not constitute performance acceptance.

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
| A1 | 10 | Off | 0 | Off | 10 min |
| A2 | 10 | On | 1 | Off | 10 min |
| A3 | 10 | On | 1 | On, one controlled prompt per 10–15 sec | 10 min |
| L2 | 25, 50, 100 | As separately approved | 1 initially | Controlled | Per approved run |
| L3 | 250, 500 | Tuned from L2 evidence | Bounded | Controlled | Per approved run |
| L4 | 1,000+ | Capacity design | Bounded | Controlled | Per approved run |
| L5 | Stable target | Production-like | Fixed | Production-like | 24–72 hours |

For A2 and A3, pass the A1 JSON report using `--baseline-report`. A1 is valid only when its WorldScript latency windows are present. The model metrics are expected to be absent in A1 and required in A2/A3.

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

## Required evidence

For every phase preserve:
1. Exact Git commit SHA and CoA core SHA.
2. OS/kernel, CPU model, logical CPU count, RAM, storage, and cgroup limits.
3. Actual online Bot count, human player count, model name, worker count and config flags.
4. Server log slice, resource CSV and JSON report.
5. WorldScript callback p50/p95/p99 and (separately) full AzerothCore world-loop/map-update timing if core instrumentation is installed.
6. Provider latency, queue depth, cumulative failures, timeouts, mailbox/advisory drops and handler exceptions for model phases.
7. RSS trend and cgroup memory trend where available.

Do not label module WorldScript callback latency as full world-loop latency. Do not infer 1,000+ Bot capacity from unit tests or the 10-Bot phases.
