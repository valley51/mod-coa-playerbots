#!/usr/bin/env python3
"""Preflight a CoA core checkout before attempting a full mod-coa-playerbots build."""
from __future__ import annotations

import argparse
from pathlib import Path
try:
    from .mirror_coa_module import mirror
except ImportError:  # direct script execution
    from mirror_coa_module import mirror

REQUIRED_CORE_TOKENS = {
    "src/server/game/Server/WorldSession.h": ("class LoginQueryHolder",),
    "src/server/game/World/IWorld.h": ("AddQueryHolderCallback",),
    "src/server/game/World/World.h": ("AddQueryHolderCallback",),
    "src/server/game/Groups/Group.h": ("GetRolls() const", "BroadcastPacket"),
    "src/server/game/Scripting/ScriptDefines/PlayerScript.h": (
        "PLAYERHOOK_ON_AFTER_GROUP_CHAT",
        "PLAYERHOOK_ON_PETITION_OFFERED",
    ),
    "src/server/game/Scripting/ScriptDefines/PlayerScript.cpp": ("PLAYERHOOK_ON_PETITION_OFFERED",),
    "src/server/game/Scripting/ScriptMgr.h": (
        "OnPlayerAfterChat",
        "OnPlayerCanUseChat",
        "OnPetitionOffered",
    ),
    "src/server/game/Scripting/ScriptMgr.cpp": ("OnPetitionOffered",),
    "src/server/game/Chat/Chat.h": ("BuildChatPacket",),
    "src/server/game/Guilds/Guild.h": ("friend class BotMgr",),
    "src/server/game/DungeonFinding/LFGMgr.h": ("GetProposalIdForPlayer",),
    "src/server/game/DungeonFinding/LFGMgr.cpp": ("GetProposalIdForPlayer",),
    "src/server/game/Handlers/PetitionsHandler.cpp": ("OnPetitionOffered",),
    "src/server/coa/AscensionClassServiceBridge.h": (
        "SwitchSpecialization",
        "SetTalentRank",
    ),
    "src/server/coa/AscensionCompat.cpp": (
        "AscensionClassServiceBridge::SwitchSpecialization",
        "AscensionClassServiceBridge::SetTalentRank",
    ),
}


def inspect_core(core_root: Path) -> list[str]:
    core_root = core_root.resolve()
    missing: list[str] = []
    for relative, tokens in REQUIRED_CORE_TOKENS.items():
        path = core_root / relative
        if not path.is_file():
            missing.append(f"{relative}: file missing")
            continue
        content = path.read_text(encoding="utf-8", errors="replace")
        for token in tokens:
            if token not in content:
                missing.append(f"{relative}: missing `{token}`")
    return missing


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-root", required=True, type=Path)
    parser.add_argument("--module-src", type=Path,
                        default=Path(__file__).resolve().parents[1] / "module" / "src")
    parser.add_argument("--skip-mirror-check", action="store_true",
                        help="check core APIs only; do not require module sources to be mirrored")
    args = parser.parse_args()

    missing = inspect_core(args.core_root)
    if not args.skip_mirror_check:
        try:
            _, mirror_problems = mirror(args.module_src, args.core_root, check=True)
        except (OSError, RuntimeError) as exc:
            missing.append(f"module mirror check failed: {exc}")
        else:
            missing.extend(f"module mirror: {problem}" for problem in mirror_problems)

    if missing:
        print("CoA build preflight FAILED. Missing prerequisites:")
        for item in missing:
            print(f"  - {item}")
        print("Do not start a full build until these core patches and the recursive module mirror are present.")
        return 1

    print("CoA build preflight PASSED: required core APIs and module mirror are present.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
