#!/usr/bin/env python3
"""Mirror every module C++ source/header into a CoA core checkout.

This is intentionally additive/update-only: it never deletes destination files.
Use --check to verify the build tree is byte-for-byte synchronized.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import shutil
import sys

SOURCE_SUFFIXES = {".h", ".hpp", ".cpp", ".cc", ".cxx"}


def source_files(source_root: Path):
    for path in sorted(source_root.rglob("*")):
        if path.is_symlink():
            raise RuntimeError(f"refusing to mirror symlink: {path}")
        if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES:
            yield path


def mirror(module_src: Path, core_root: Path, check: bool = False) -> tuple[int, list[str]]:
    module_src = module_src.resolve()
    core_root = core_root.resolve()
    if not module_src.is_dir():
        raise FileNotFoundError(f"module source directory not found: {module_src}")
    if not (core_root / "CMakeLists.txt").is_file() or not (core_root / "src/server").is_dir():
        raise FileNotFoundError(f"not an AzerothCore/CoA checkout: {core_root}")

    destination_root = core_root / "modules" / "mod-coa-playerbots" / "src"
    changed = 0
    problems: list[str] = []
    sources = list(source_files(module_src))
    source_relatives = {source.relative_to(module_src) for source in sources}
    for source in sources:
        relative = source.relative_to(module_src)
        destination = destination_root / relative
        if destination.is_file() and destination.read_bytes() == source.read_bytes():
            continue
        changed += 1
        if check:
            problems.append(f"missing or out of date: {relative.as_posix()}")
            continue
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)

    if destination_root.exists():
        for destination in sorted(destination_root.rglob("*")):
            if destination.is_symlink():
                problems.append(f"destination symlink (manual review required): {destination.relative_to(destination_root).as_posix()}")
            elif destination.is_file() and destination.suffix.lower() in SOURCE_SUFFIXES:
                relative = destination.relative_to(destination_root)
                if relative not in source_relatives:
                    problems.append(f"stale destination (not deleted): {relative.as_posix()}")

    if check and problems:
        return changed, problems
    return changed, problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-root", required=True, type=Path,
                        help="path to the azerothcore-wotlk-coa checkout")
    parser.add_argument("--module-src", type=Path,
                        default=Path(__file__).resolve().parents[1] / "module" / "src")
    parser.add_argument("--check", action="store_true",
                        help="verify mirror without changing the core checkout")
    args = parser.parse_args()

    try:
        changed, problems = mirror(args.module_src, args.core_root, check=args.check)
    except (OSError, RuntimeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    if args.check:
        if problems:
            print("Module mirror is NOT synchronized:")
            for problem in problems:
                print(f"  - {problem}")
            return 1
        print("Module mirror is synchronized.")
        return 0

    print(f"Mirrored/updated {changed} C++ source/header file(s).")
    if problems:\n        print("WARNING: stale destination files or symlinks need manual review:")\n        for problem in problems:\n            print(f"  - {problem}")\n    print("No destination files were deleted.")
    print("Re-run CMake configure before building if any new source file was added.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
