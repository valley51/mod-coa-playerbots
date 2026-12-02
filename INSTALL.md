# Install & setup

## Install through CoA Server Manager (Windows)

[CoA Server Manager](https://github.com/Corfirean/coa-server-manager) provides
a graphical setup for the server, companion population, and client addon.
Follow its repository's instructions to obtain and run the manager.

1. Choose **Install new server** and select an installation folder, or
   choose **I already have a server** to add your existing CoA repack.
2. For a new installation, complete the server installation wizard. For an
   existing supported server, open **Settings > Server updates** and apply
   the available update. The bot module is delivered with the server
   package and updated through this flow.
3. Start the server, then use **AI companions** to choose a population size
   and add companions. The manager offers sizes based on your hardware;
   companions are created gradually.
4. Under **Game client**, choose your CoA client folder and use the companion
   addon install/update action to install `CoABotUI`.
5. Point the game at this server from the same client section, then launch
   the client and enable `CoABotUI` in the character-selection AddOns menu.

Importing an existing server only registers it with the manager; it does
not install the bot module by itself. Unrecognised custom builds may have
install/update features disabled — use the manual or source instructions
below if your build is not supported.

## Quick install (precompiled, for a CoA-Repack user — no building required)

1. Download the latest `dist/` release package (zip) from this repo's
   Releases page.
2. Stop the server (`worldserver.exe` must not be running).
3. Extract the zip anywhere.
4. Run `Install-CoaBots.bat` (double-click, or `Install-CoaBots.ps1
   -RepackPath "<path to your CoA-Repack folder>"` if it's not at the
   default `C:\games\CoA-Repack`).
5. It checks your repack's `RELEASE.json` against the release the patch was
   built for, backs up your original `worldserver.exe` to
   `worldserver.exe.orig`, installs the patched `worldserver.exe`, the
   module config, the talent-build data, the client addon (if a `Client\`
   folder exists next to `Core\`), and any pending core DB migration the
   binary needs.
6. Start the server.
7. From GM chat or RA: `.botcmd spawnleveled 500` to create a bot
   population. Set `CoaBots.AutoLoginOnStartup = 1` in
   `Core\configs\modules\mod_coa_playerbots.conf` so they log back in
   automatically on future restarts.

To uninstall: stop the server, run `Uninstall-CoaBots.bat` (restores
`worldserver.exe.orig`), delete the extracted files.

If step 5 refuses with a repack-version mismatch, your repack doesn't match
this patch release — wait for a matching one, or re-run with `-Force` at
your own risk (bots may not work correctly).

## Building from source (for development)

This is a module for a private `azerothcore-wotlk-coa` core checkout, not a
standalone distributable — these steps assume you already have that core
built and a working CoA repack (auth DB, characters DB, world DB, a
`worldserver.conf`) up and running without bots first.

### 1. Register the module with the core

The module source lives at `mod-coa-playerbots/module/src` in this repo. The
core build expects it under
`azerothcore-wotlk-coa/modules/mod-coa-playerbots/src`. The source tree
contains nested directories (`humanlike/`, `world/`, `engine/`, etc.), so
a root-only `cp *.h/*.cpp` command silently omits required files.

Use the repository's recursive, non-destructive mirror utility after every
module source edit:

```bash
python mod-coa-playerbots/tools/mirror_coa_module.py --core-root azerothcore-wotlk-coa
# Verify the mirror without changing it:
python mod-coa-playerbots/tools/mirror_coa_module.py --core-root azerothcore-wotlk-coa --check
```

The utility preserves subdirectories, copies C++ source/header files, never
deletes destination files, and reports whether the mirror is stale. CMake
auto-discovers files under `modules/<name>/src`, but you must re-run CMake
configure after adding a new source file.

Before compiling, check the target core's required API patches:

```bash
# Dry-run the narrow AscensionClassService bridge patch:
python mod-coa-playerbots/tools/apply_coa_core_bridge.py --core-root azerothcore-wotlk-coa
# Apply only after reviewing the target checkout:
python mod-coa-playerbots/tools/apply_coa_core_bridge.py --core-root azerothcore-wotlk-coa --apply

# Verify all required core APIs and the recursive module mirror:
python mod-coa-playerbots/tools/check_coa_core_prereqs.py --core-root azerothcore-wotlk-coa
```

The preflight intentionally fails when historical module-specific core changes
(such as Guild/LFG/petition hooks) are absent. Reconcile those against the
exact core checkout's existing diff; do not blindly replay the historical
patch table in `docs/core-patches.md`.

### 2. Build on macOS

macOS is the primary development environment for this project. Use Apple
Clang with CMake and Ninja; Windows is only a separate CI compatibility
target and is not required for the development workflow.

Install the build tools:

```bash
xcode-select --install
brew install cmake ninja pkg-config openssl readline
```

From the CoA core checkout, first confirm the module mirror and core APIs:

```bash
python3 ../mod-coa-playerbots/tools/mirror_coa_module.py --core-root .
python3 ../mod-coa-playerbots/tools/mirror_coa_module.py --core-root . --check
python3 ../mod-coa-playerbots/tools/check_coa_core_prereqs.py --core-root .
```

If the preflight reports missing core APIs, reconcile those changes against
the exact core checkout before building. Do not blindly apply historical
patches or overwrite existing local changes. The Ascension bridge helper is
available as a dry-run first:

```bash
python3 ../mod-coa-playerbots/tools/apply_coa_core_bridge.py --core-root .
# Only after reviewing the dry-run and the core working tree:
python3 ../mod-coa-playerbots/tools/apply_coa_core_bridge.py --core-root . --apply
```

Configure and build with Apple Clang:

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++

cmake --build build --target worldserver --parallel 8
```

For an incremental rebuild after a module edit:

```bash
python3 ../mod-coa-playerbots/tools/mirror_coa_module.py --core-root .
python3 ../mod-coa-playerbots/tools/mirror_coa_module.py --core-root . --check
cmake --build build --target worldserver --parallel 8
```

If a new source file was added, rerun the CMake configure command before
building. For an Apple Silicon Mac, CMake normally selects the native
architecture automatically; do not mix arm64 and x86_64 dependencies in the
same build tree. Keep separate build directories if you intentionally need
both architectures.

The build output is normally `build/bin/worldserver` (without the Windows
`.exe` suffix). Use LLDB for local debugging. Record the exact CoA core
HEAD, core working-tree diff, `clang++ --version`, CMake cache options,
and the first compiler/linker diagnostic when reporting a failure.

The module requires several small core patches because bots use real
`Player`/`WorldSession` objects with null sockets. See
[`docs/core-patches.md`](docs/core-patches.md) and the P0-A6-M build gate.
Do not assume that passing standalone tests proves the full worldserver
build is successful.

### 3. Deploy the binary and config

The PowerShell examples below are specifically for deploying to a Windows
CoA repack. They are not part of the macOS development/build workflow above.
For a macOS-hosted server, use the generated `build/bin/worldserver` and
the config/database paths from that macOS core checkout instead.

```powershell
Copy-Item -Path "<core-checkout>\build\bin\worldserver.exe" `
          -Destination "<repack>\Core\worldserver.exe" -Force
```

Copy the module's config template into the repack's modules config
directory on first install, then edit the real file (never the `.dist`) to
set your own values:

```powershell
Copy-Item "mod-coa-playerbots\module\conf\mod_coa_playerbots.conf.dist" `
          "<repack>\Core\configs\modules\mod_coa_playerbots.conf.dist"
# first time only -- creates the real config from the template:
Copy-Item "<repack>\Core\configs\modules\mod_coa_playerbots.conf.dist" `
          "<repack>\Core\configs\modules\mod_coa_playerbots.conf"
```

On every later update, re-copy the `.dist` file (it's always safe to
overwrite — it's just documentation of defaults) but **never overwrite the
real `.conf`** — instead diff the two and manually add any new keys the
`.dist` gained. See [Configuration](#configuration) below for what every key
does.

The module also needs `reference/ascensionsidekick-level-builds.json` (this
repo's own community talent-build data, keyed by classId:specId) to be
reachable at runtime for talent allocation to work. `CoaBots.TalentBuildsPath`
in the config can point at it explicitly; left blank, the module searches a
few relative paths and a hardcoded absolute dev-machine path as a last
resort — set the config value explicitly if you're not running from the
same machine/path this project was developed on.

### 4. Database

The module adds no new database *server* (no separate `acore_playerbots` DB
the way upstream mod-playerbots uses) — bots are real characters in the
existing `acore_characters` database, on their own dedicated accounts (never
the human operator's own account — see `CoaBots.RandomSpawn.AccountPrefix`).
No bot-specific SQL migrations are needed to start.

If `worldserver.exe` fails to start with `Could not prepare statements of
the Character/World database, see log for details`, check the *core's* own
pending SQL migrations under `modules/*/data/sql/db-*/` — automatic DB
updates are typically disabled in this project's config
(`AUTOUPDATER: Automatic database updates are disabled`), so anything not
manually applied stays missing and only surfaces as a startup crash the
first time a code path that needs it actually runs. Run the specific `.sql`
file directly against the named database with the `mysql` client if this
happens; it's not usually a bot-module problem even when a bot-adjacent
feature (like talent allocation) is what triggers it.

### 5. First start

Start `worldserver.exe` as usual. With `CoaBots.AutoLoginOnStartup = 0`
(the template default), zero bots come online automatically — useful for a
clean dev boot. To get a population going:

```
.botcmd spawnleveled 500
```

from the in-game GM chat or the RA console (`.botcmd` commands work from
either). This creates 500 new bot characters spanning level 1-80 (weighted
mostly low-level — see `RollWeightedLevel` in `BotSpawnRandom.cpp`), each
with profession skills, starting bags/food/water, level-appropriate gear,
and (once it reaches level 10) a real talent spec from the community build
data. Creation and login are both throttled (`CoaBots.RandomSpawn.BatchSize`
etc. — see [Configuration](#configuration)) specifically because a
synchronous bulk spawn has crashed this server before; don't lower those
intervals aggressively without re-testing at scale.

Once you have bots, set `CoaBots.AutoLoginOnStartup = 1` so they come back
online automatically on every future restart without needing this step
again.

### 6. Client addon (optional but recommended)

Copy `mod-coa-playerbots/addon/CoABotUI` into your WotLK client's
`Interface/AddOns/` folder. See
[`docs/addon-client.md`](docs/addon-client.md) for what it does and
[`docs/addon-protocol.md`](docs/addon-protocol.md) for the wire protocol, if
you're extending it.

## Configuration

Every setting lives in `mod_coa_playerbots.conf` under `[worldserver]`. The
`.conf.dist` in this repo is the authoritative reference — every key has a
comment there explaining what it does, its default, and (for the throttle
and threshold values in particular) *why* that default was chosen, often
citing a specific incident from this project's development history. Skim
that file rather than this one for the full, current list; the categories
are:

- **Bulk creation** (`CoaBots.RandomSpawn.*`) — how many bots
  `.botcmd spawnrandom`/`spawnleveled` create, the safety cap, and the
  creation throttle pace.
- **Auto-login** (`CoaBots.AutoLoginOnStartup`, `CoaBots.AutoLogin.*`) —
  whether existing bots log themselves back in on every restart, and how
  fast.
- **Talent builds** (`CoaBots.TalentBuildsPath`) — where to find the
  community build data.
- **Role balance** (`CoaBots.SpecBalance.*`) — target Tank/Healer
  percentages the auto-spec-assignment logic aims for.
- **Combat/AI tuning** (`CoaBots.Healer.CriticalHealPct`,
  `CoaBots.Grind.*`) — when a solo healer breaks formation to heal, and how
  solo/idle bots pick a grinding target.
- **Group fill** (`CoaBots.BGFill.*`, `CoaBots.LfgFill.*`) — automatic
  Battleground/Dungeon Finder population.

See [`docs/capabilities.md`](docs/capabilities.md) for what all of this adds
up to in terms of actual bot behavior.
