#!/usr/bin/env python3
# =============================================================================
# URTC - tools/changelog_section.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Prints the CHANGELOG.md section of one version: the text of a release.

    python tools/changelog_section.py 0.3.9            the section "## [0.3.9] - ..." without its heading line
    python tools/changelog_section.py 0.3.9 --heading  with the heading line
    python tools/changelog_section.py 0.3.9 --compat   followed by the compatibility table of docs/COMPATIBILITY.md

With --compat the table must name the version in the row of this repository (raise the row before the version).

Exit status 1 when the version has no section or its section is empty, so a release job stops instead of
publishing a release with no notes.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def section(text: str, version: str, with_heading: bool = False) -> str | None:
    """The body of the `## [version]` section, or None when the version has none or the section is empty."""
    lines = text.replace("\r\n", "\n").split("\n")
    start = None
    for index, line in enumerate(lines):
        if re.match(rf"^## \[{re.escape(version)}\](\s|$)", line):
            start = index
            break
    if start is None:
        return None
    end = len(lines)
    for index in range(start + 1, len(lines)):
        if lines[index].startswith("## "):
            end = index
            break
    body = "\n".join(lines[start + 1:end]).strip()
    if not body:
        return None
    return (lines[start] + "\n\n" + body if with_heading else body) + "\n"


def compatibility_table(root: Path = ROOT) -> str | None:
    """The generated compatibility table (protocol, firmware, programs) without its generator comment, or None when the file is missing."""
    path = root / "docs" / "COMPATIBILITY.md"
    if not path.is_file():
        return None
    lines = [ln for ln in path.read_text(encoding="utf-8").splitlines() if not ln.startswith("<!-- GENERATED")]
    return "\n".join(lines).strip() + "\n"


def row_version(table: str, repo: str) -> str | None:
    """The version the row of `repo` names in the compatibility table, or None when the table has no such row."""
    found = re.search(rf"(?m)^\|[^|\n]*\(`{re.escape(repo)}`\)[^|\n]*\|[^|\n]*\|\s*(\d+(?:\.\d+){{2,3}})(?![\d.])", table)
    return found.group(1) if found else None


def table_problem(table: str, version: str, root: Path = ROOT) -> str | None:
    """Why the table cannot go with the notes of `version`, or None. The row of this repository (the name in urtc.project.json) must name the version.
    A version older than the one of the manifest is not checked: the table of a later checkout names the later version."""
    try:
        manifest = json.loads((root / "urtc.project.json").read_text(encoding="utf-8"))
        name, current = str(manifest["name"]), str(manifest["version"])
        older = tuple(map(int, version.split("."))) < tuple(map(int, current.split(".")))
    except (OSError, ValueError, KeyError, TypeError):
        return "urtc.project.json is missing or has no name and version: the row of this repository cannot be checked"
    if older:
        return None
    named = row_version(table, name)
    if named == version:
        return None
    return (f"docs/COMPATIBILITY.md names {named or 'no version'} for {name}, not {version}: write the row first "
            f"(in URTC-COMMON: python tools/compat_table.py --set {name}={version}) and copy the table here")


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith("--")]
    if len(args) != 1 or not re.fullmatch(r"\d+(\.\d+){2,3}", args[0]):
        print("usage: changelog_section.py VERSION [--heading] [--compat]", file=sys.stderr)
        return 2
    text = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    found = section(text, args[0], "--heading" in argv)
    if found is None:
        print(f"CHANGELOG.md has no section for {args[0]}", file=sys.stderr)
        return 1
    if "--compat" in argv:
        table = compatibility_table()
        if table is None:
            print("docs/COMPATIBILITY.md is missing: copy it from URTC-COMMON (tools/vendor_copy.py sync --set compat)", file=sys.stderr)
            return 1
        problem = table_problem(table, args[0])
        if problem is not None:
            print(problem, file=sys.stderr)
            return 1
        found = found + "\n" + table
    sys.stdout.write(found)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
