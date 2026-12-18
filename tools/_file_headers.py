# =============================================================================
# URTC - tools/_file_headers.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Every source file of a repository names its author and the address to write to in its header.

    python tools/_file_headers.py          # list the files that do not
    python tools/_file_headers.py --fix    # write the line (only the copyright line: no other byte of the file changes)

Left alone: code of other people (``third_party``, ``vendor``, the Melexis drivers, any header with another copyright), generated files, and the
copies of URTC-COMMON that a lock file lists (their header is written where they come from).
"""
from __future__ import annotations

import json
import re
import subprocess
import sys
from pathlib import Path

AUTHOR = "JuanenRac (Electro Hobby 3D)"
EMAIL = "<electrohobby3d@gmail.com>"
LINE = f"Copyright (C) 2026 {AUTHOR} {EMAIL}"
# the comment that wraps the line, by the suffix of the file
_STYLES = {
    **dict.fromkeys((".py", ".sh", ".ps1", ".yml", ".yaml"), ("# ", "")),
    **dict.fromkeys((".c", ".h", ".cpp", ".hpp", ".ts", ".tsx", ".js", ".jsx", ".mjs", ".cjs", ".qml"), ("// ", "")),
    **dict.fromkeys((".css", ".ld", ".s"), ("/* ", " */")),
    **dict.fromkeys((".bat", ".cmd"), ("REM ", "")),
    ".html": ("<!-- ", " -->"),
}
_THIRD_PARTY = re.compile(r"(^|/)(third_party|vendor|node_modules|melexis_[^/]+)/", re.IGNORECASE)
_GENERATED = re.compile(r"\bGENERATED\b|[Gg]enerated (by|from|file)|AUTO-GENERATED|@generated|DO NOT EDIT|[Dd]o not edit (by hand|manually|-)")
_HEAD_LINES = 40


def _head(text: str) -> list[str]:
    return text.splitlines()[:_HEAD_LINES]


def vendored(root: Path, tracked: list[str]) -> set[str]:
    """The files that a lock of copied code lists: their header belongs to the repository they are copied from."""
    found: set[str] = set()
    for name in tracked:
        if not name.endswith(("urtc_common.lock.json", "urtc_i18n.lock.json", "melexis.lock.json")):
            continue
        folder = name.rsplit("/", 1)[0] + "/" if "/" in name else ""
        try:
            listed = json.loads((root / name).read_text(encoding="utf-8")).get("files", {})
        except (OSError, ValueError, AttributeError):
            continue
        found.update(folder + str(item) for item in listed)
    return found


def needs_line(text: str) -> str | None:
    """"missing" or "no address" when a file of ours lacks the line, else None."""
    head = _head(text)
    if any(_GENERATED.search(line) for line in head[:8]):
        return None
    lines = [line for line in head if "Copyright" in line and ("(C)" in line or "(c)" in line or "\u00a9" in line)]
    if not lines:
        return "missing"
    ours = [line for line in lines if "JuanenRac" in line]
    if not ours:
        return None
    return None if any(EMAIL in line for line in ours) else "no address"


def with_line(text: str, suffix: str) -> str:
    """The text with the line written: added to the copyright line it already has, or as a new comment at the top."""
    newline = "\r\n" if "\r\n" in text else "\n"
    lines = text.split("\n")
    if needs_line(text) == "no address":
        for index, line in enumerate(lines[:_HEAD_LINES]):
            if "Copyright" in line and "JuanenRac" in line:
                lines[index] = re.sub(r"JuanenRac( \(Electro Hobby 3D\))?", f"{AUTHOR} {EMAIL}", line, count=1)
                return "\n".join(lines)
        return text
    opening, closing = _STYLES[suffix]
    mark = "\ufeff" if text.startswith("\ufeff") else ""
    lines[0] = lines[0][len(mark):]
    at = 0
    # what has to stay first: a shebang, the coding line, "@echo off", a document type, a charset rule
    while at < len(lines) and re.match(r"#!|#.*coding[:=]|@echo off|<!DOCTYPE|<\?xml|@charset", lines[at], re.IGNORECASE):
        at += 1
    lines.insert(at, f"{opening}{LINE}{closing}" + ("\r" if newline == "\r\n" else ""))
    return mark + "\n".join(lines)


def missing_headers(root: Path) -> list[tuple[str, str]]:
    """(file, what is wrong) for every versioned source file of ours without the line."""
    listing = subprocess.run(("git", "ls-files", "-z"), cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False)
    if listing.returncode != 0:
        return [("", "could not list the versioned files")]
    tracked = [item for item in listing.stdout.decode("utf-8", errors="replace").split("\0") if item]
    copies = vendored(root, tracked)
    hits: list[tuple[str, str]] = []
    for name in tracked:
        if Path(name).suffix.lower() not in _STYLES or name in copies or _THIRD_PARTY.search(name):
            continue
        try:
            text = (root / name).read_bytes().decode("utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        problem = needs_line(text) if text else None
        if problem:
            hits.append((name, problem))
    return hits


def check_file_headers(root: Path) -> str | None:
    """An error message when a source file does not name its author and address, or None. `root` must be a git working tree."""
    found = missing_headers(root)
    if found:
        return f"source files must carry '{LINE}' in their header ({len(found)}: {', '.join(name for name, _ in found[:3])}); run tools/_file_headers.py --fix"
    return None


def main(argv: list[str]) -> int:
    root = Path(__file__).resolve().parents[1]
    hits = missing_headers(root)
    for name, problem in hits:
        if "--fix" in argv:
            path = root / name
            path.write_bytes(with_line(path.read_bytes().decode("utf-8"), path.suffix.lower()).encode("utf-8"))
        print(f"{problem}: {name}")
    print(f"{len(hits)} file(s) {'written' if '--fix' in argv else 'without the line'}")
    return 1 if hits and "--fix" not in argv else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
