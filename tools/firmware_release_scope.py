#!/usr/bin/env python3
# =============================================================================
# URTC - tools/firmware_release_scope.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Says whether the changes since the last release justify a new firmware release.

    python tools/firmware_release_scope.py                  last tag .. HEAD
    python tools/firmware_release_scope.py --since v0.5.5   a given base
    python tools/firmware_release_scope.py --json           machine readable answer

A firmware release is not published for changes that touch documents only (texts, pictures, hardware
drawings, licences). A path counts as a document only when it matches a known document pattern; any other
path, a path nobody has classified included, counts as a change of the firmware, so the tool never skips a
release by mistake.

Exit status: 0 = something that is not a document changed (a release is justified), 1 = documents only
(no release), 2 = the base or the repository could not be read.
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import PurePosixPath
from typing import Any

DOC_SUFFIXES = {".md", ".txt", ".jpg", ".jpeg", ".png", ".svg", ".gif", ".pdf"}
DOC_ROOT_FOLDERS = {"images", "ani", "3D", "PCB", "BOM"}
DOC_ROOT_NAMES = {"LICENSE", "LICENSE.md", "VERSION_CHECKLIST.txt"}
# Folders whose text files are never documents, whatever their suffix.
CODE_FOLDERS = {"src", "tests", "tools", "keys", ".github"}


def is_document(path: str) -> bool:
    """True when `path` (relative, any separator) is a document and not part of the firmware or its tooling."""
    parts = PurePosixPath(path.replace("\\", "/")).parts
    if not parts:
        return False
    if parts[0] in CODE_FOLDERS:
        return False
    if len(parts) == 1:
        return parts[0] in DOC_ROOT_NAMES or PurePosixPath(parts[0]).suffix.lower() in DOC_SUFFIXES
    if parts[0] in DOC_ROOT_FOLDERS:
        return True
    if parts[0] == "docs":
        return PurePosixPath(parts[-1]).suffix.lower() in DOC_SUFFIXES
    return False


def classify(paths: list[str]) -> dict[str, Any]:
    """Splits `paths` into documents and the rest; `release` is True when the rest is not empty."""
    clean = [p.strip() for p in paths if p.strip()]
    docs = [p for p in clean if is_document(p)]
    other = [p for p in clean if not is_document(p)]
    return {"documents": docs, "other": other, "release": bool(other)}


def _git(*args: str) -> str:
    result = subprocess.run(["git", *args], capture_output=True, text=True, check=False, timeout=120)
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or f"git {' '.join(args)} failed")
    return result.stdout


def changed_paths(since: str, head: str) -> list[str]:
    return _git("diff", "--name-only", f"{since}..{head}").splitlines()


def last_tag() -> str:
    return _git("describe", "--tags", "--abbrev=0").strip()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--since", help="base ref (default: the latest tag)")
    parser.add_argument("--head", default="HEAD", help="head ref (default: HEAD)")
    parser.add_argument("--json", action="store_true", help="print the answer as JSON")
    args = parser.parse_args(argv)
    try:
        since = args.since or last_tag()
        answer = classify(changed_paths(since, args.head))
    except (RuntimeError, OSError, subprocess.SubprocessError) as error:
        print(f"firmware_release_scope: {error}", file=sys.stderr)
        return 2
    answer["since"] = since
    if args.json:
        print(json.dumps(answer, indent=2))
    elif answer["release"]:
        print(f"{len(answer['other'])} changed path(s) since {since} are not documents: a firmware release is justified.")
    else:
        print(f"Only documents changed since {since} ({len(answer['documents'])} path(s)): no firmware release.")
    return 0 if answer["release"] else 1


if __name__ == "__main__":
    sys.exit(main())
