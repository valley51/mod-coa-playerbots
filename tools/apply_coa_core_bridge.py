#!/usr/bin/env python3
"""Safely apply the narrow AscensionClassService bridge required by this module.

The patch is opt-in. Without --apply this command only reports what would change.
It refuses unknown source layouts and is idempotent on an already-patched core.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

HEADER_RELATIVE = Path("src/server/coa/AscensionClassServiceBridge.h")
CPP_RELATIVE = Path("src/server/coa/AscensionCompat.cpp")
HEADER_CONTENT = """#pragma once

#include "AscensionCoATalentData.h"

#include <string>

class Player;

// Narrow bridge to AscensionClassService, which is defined in the
// AscensionCompat.cpp translation unit's anonymous namespace.
namespace AscensionClassServiceBridge
{
    bool SwitchSpecialization(Player* player, uint32 specializationId);
    bool SetTalentRank(
        Player* player,
        AscensionCompatData::CoATalentEntry const& entry,
        uint32 rank,
        std::string& error);
}
"""

INCLUDE_LINE = '#include "AscensionClassServiceBridge.h"'
INCLUDE_ANCHOR = '#include "AscensionCoATalentData.h"'
FUNCTION_MARKER = "void AddAscensionCompatScripts()"
BRIDGE_DEFINITIONS = """bool AscensionClassServiceBridge::SwitchSpecialization(Player* player, uint32 specializationId)
{
  return AscensionClassService::Instance().SwitchSpecialization(player, specializationId);
}

bool AscensionClassServiceBridge::SetTalentRank(
    Player* player, AscensionCompatData::CoATalentEntry const& entry,
    uint32 rank, std::string& error)
{
  return AscensionClassService::Instance().SetTalentRank(player, entry, rank, error);
}

"""


def prepare(core_root: Path, apply: bool = False) -> tuple[bool, list[str]]:
    core_root = core_root.resolve()
    cpp_path = core_root / CPP_RELATIVE
    header_path = core_root / HEADER_RELATIVE
    if not cpp_path.is_file():
        raise FileNotFoundError(f"CoA source file not found: {cpp_path}")

    cpp = cpp_path.read_text(encoding="utf-8")
    if "class AscensionClassService" not in cpp:
        raise RuntimeError("AscensionClassService definition not found; refusing to patch unknown core source")
    if "bool SetTalentRank(Player* player" not in cpp:
        raise RuntimeError("expected SetTalentRank signature not found; inspect core API before patching")
    if "bool SwitchSpecialization(Player* player" not in cpp:
        raise RuntimeError("expected SwitchSpecialization signature not found; inspect core API before patching")
    if FUNCTION_MARKER not in cpp:
        raise RuntimeError(f"stable insertion marker not found: {FUNCTION_MARKER}")

    changes: list[str] = []
    header_exists = header_path.exists()
    if header_exists:
        existing = header_path.read_text(encoding="utf-8")
        if existing != HEADER_CONTENT:
            raise RuntimeError(f"{header_path} exists but differs from the expected bridge header; refusing to overwrite")
    else:
        changes.append(f"create {HEADER_RELATIVE.as_posix()}")

    if INCLUDE_LINE not in cpp:
        if INCLUDE_ANCHOR not in cpp:
            raise RuntimeError(f"include insertion anchor not found: {INCLUDE_ANCHOR}")
        cpp = cpp.replace(INCLUDE_ANCHOR, INCLUDE_ANCHOR + "\n" + INCLUDE_LINE, 1)
        changes.append(f"add {INCLUDE_LINE}")

    has_switch_bridge = "bool AscensionClassServiceBridge::SwitchSpecialization(" in cpp
    has_talent_bridge = "bool AscensionClassServiceBridge::SetTalentRank(" in cpp
    if has_switch_bridge != has_talent_bridge:
        raise RuntimeError("partial bridge implementation found; inspect AscensionCompat.cpp manually")
    if not has_switch_bridge:
        cpp = cpp.replace(FUNCTION_MARKER, BRIDGE_DEFINITIONS + FUNCTION_MARKER, 1)
        changes.append("add external bridge forwarders in AscensionCompat.cpp")

    if apply and changes:
        header_path.parent.mkdir(parents=True, exist_ok=True)
        if not header_exists:
            header_path.write_text(HEADER_CONTENT, encoding="utf-8", newline="\n")
        cpp_path.write_text(cpp, encoding="utf-8", newline="\n")

    return not changes, changes


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-root", required=True, type=Path,
                        help="path to the azerothcore-wotlk-coa checkout")
    parser.add_argument("--apply", action="store_true",
                        help="write the bridge header and forwarders; default is dry-run")
    args = parser.parse_args()

    try:
        already_applied, changes = prepare(args.core_root, apply=args.apply)
    except (OSError, RuntimeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    if already_applied:
        print("AscensionClassService bridge is already present.")
        return 0
    if not args.apply:
        print("Core bridge is missing. Dry-run; no files changed:")
        for change in changes:
            print(f"  - {change}")
        print("Re-run with --apply after confirming this is the intended CoA checkout.")
        return 1

    print("Applied the narrow AscensionClassService bridge:")
    for change in changes:
        print(f"  - {change}")
    print("Review the core diff, then mirror module sources and reconfigure CMake.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
