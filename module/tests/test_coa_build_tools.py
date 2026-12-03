from __future__ import annotations

from pathlib import Path
import tempfile
import unittest
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.apply_coa_core_bridge import (
    BRIDGE_DEFINITIONS,
    FUNCTION_MARKER,
    HEADER_CONTENT,
    INCLUDE_LINE,
    INCLUDE_ANCHOR,
    prepare,
)
from tools.mirror_coa_module import mirror
from tools.check_coa_core_prereqs import REQUIRED_CORE_TOKENS, inspect_core


class CoABuildToolsTests(unittest.TestCase):
    def test_recursive_mirror_and_check_mode(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            module_src = root / "repo" / "module" / "src"
            core_root = root / "core"
            (core_root / "src" / "server").mkdir(parents=True)
            (core_root / "CMakeLists.txt").write_text("project(core)\n", encoding="utf-8")
            (module_src / "humanlike").mkdir(parents=True)
            (module_src / "BotAI.cpp").write_text("int bot_ai;\n", encoding="utf-8")
            (module_src / "humanlike" / "ModelRuntime.h").write_text("#pragma once\n", encoding="utf-8")
            (module_src / "notes.md").write_text("not a source file\n", encoding="utf-8")

            changed, problems = mirror(module_src, core_root, check=False)
            self.assertEqual(changed, 2)
            self.assertEqual(problems, [])
            self.assertEqual(
                (core_root / "modules/mod-coa-playerbots/src/humanlike/ModelRuntime.h").read_text(encoding="utf-8"),
                "#pragma once\n",
            )

            changed, problems = mirror(module_src, core_root, check=True)
            self.assertEqual(changed, 0)
            self.assertEqual(problems, [])

            (module_src / "humanlike" / "ModelRuntime.h").write_text("#pragma once\n// changed\n", encoding="utf-8")
            changed, problems = mirror(module_src, core_root, check=True)
            self.assertEqual(changed, 1)
            self.assertEqual(len(problems), 1)

            mirror(module_src, core_root, check=False)
            self.assertIn("// changed", (
                core_root / "modules/mod-coa-playerbots/src/humanlike/ModelRuntime.h"
            ).read_text(encoding="utf-8"))

            stale = core_root / "modules/mod-coa-playerbots/src/OldRemoved.cpp"
            stale.write_text("int stale;\\n", encoding="utf-8")
            changed, problems = mirror(module_src, core_root, check=True)
            self.assertEqual(changed, 0)
            self.assertTrue(any("stale destination" in problem for problem in problems))
            self.assertTrue(stale.exists())  # mirror is deliberately non-destructive

    def test_mirror_rejects_non_core_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / "src"
            source.mkdir()
            with self.assertRaises(FileNotFoundError):
                mirror(source, root, check=False)

    def test_core_bridge_dry_run_apply_and_idempotency(self):
        with tempfile.TemporaryDirectory() as temp:
            core_root = Path(temp)
            coa = core_root / "src/server/coa"
            coa.mkdir(parents=True)
            cpp_path = coa / "AscensionCompat.cpp"
            cpp_path.write_text(
                '#include "AscensionCoATalentData.h"\n'
                'class AscensionClassService { public: '
                'bool SetTalentRank(Player* player, AscensionCompatData::CoATalentEntry const& entry, uint32 rank, std::string& error, bool checkBudget = true); '
                'bool SwitchSpecialization(Player* player, uint32 specializationId, std::string* refusal = nullptr, bool restoreStoredBuild = true, bool rememberBar = true); };\n'
                f'{FUNCTION_MARKER} {{}}\n',
                encoding="utf-8",
            )

            already, changes = prepare(core_root, apply=False)
            self.assertFalse(already)
            self.assertEqual(len(changes), 3)
            self.assertFalse((coa / "AscensionClassServiceBridge.h").exists())
            self.assertNotIn(INCLUDE_LINE, cpp_path.read_text(encoding="utf-8"))

            already, changes = prepare(core_root, apply=True)
            self.assertFalse(already)
            self.assertEqual(len(changes), 3)
            self.assertEqual((coa / "AscensionClassServiceBridge.h").read_text(encoding="utf-8"), HEADER_CONTENT)
            patched = cpp_path.read_text(encoding="utf-8")
            self.assertIn(INCLUDE_ANCHOR + "\n" + INCLUDE_LINE, patched)
            self.assertIn("AscensionClassServiceBridge::SwitchSpecialization", patched)
            self.assertIn("AscensionClassServiceBridge::SetTalentRank", patched)
            self.assertLess(patched.index(BRIDGE_DEFINITIONS.splitlines()[0]), patched.index(FUNCTION_MARKER))

            already, changes = prepare(core_root, apply=True)
            self.assertTrue(already)
            self.assertEqual(changes, [])

    def test_core_prerequisite_audit_passes_and_reports_missing_tokens(self):
        with tempfile.TemporaryDirectory() as temp:
            core_root = Path(temp)
            for relative, tokens in REQUIRED_CORE_TOKENS.items():
                path = core_root / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("\\n".join(tokens), encoding="utf-8")
            self.assertEqual(inspect_core(core_root), [])

            missing_path = core_root / "src/server/game/Guilds/Guild.h"
            missing_path.write_text("class Guild {};\\n", encoding="utf-8")
            missing = inspect_core(core_root)
            self.assertEqual(len(missing), 1)
            self.assertIn("friend class BotMgr", missing[0])

    def test_core_bridge_refuses_unrecognized_source(self):
        with tempfile.TemporaryDirectory() as temp:
            core_root = Path(temp)
            coa = core_root / "src/server/coa"
            coa.mkdir(parents=True)
            (coa / "AscensionCompat.cpp").write_text("void AddAscensionCompatScripts() {}\n", encoding="utf-8")
            with self.assertRaises(RuntimeError):
                prepare(core_root, apply=True)


    def test_core_bridge_refuses_partial_forwarders(self):
        with tempfile.TemporaryDirectory() as temp:
            core_root = Path(temp)
            coa = core_root / "src/server/coa"
            coa.mkdir(parents=True)
            (coa / "AscensionCompat.cpp").write_text(
                '#include "AscensionCoATalentData.h"\\n'
                'class AscensionClassService { public: '
                'bool SetTalentRank(Player* player, AscensionCompatData::CoATalentEntry const& entry, uint32 rank, std::string& error, bool checkBudget = true); '
                'bool SwitchSpecialization(Player* player, uint32 specializationId, std::string* refusal = nullptr, bool restoreStoredBuild = true, bool rememberBar = true); };\\n'
                'bool AscensionClassServiceBridge::SwitchSpecialization(Player*, uint32) { return false; }\\n'
                'void AddAscensionCompatScripts() {}\\n',
                encoding="utf-8",
            )
            with self.assertRaises(RuntimeError):
                prepare(core_root, apply=True)


if __name__ == "__main__":
    unittest.main()
