# =============================================================================
# URTC - tools/_profile_paths.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Refuses a repository that versions a path into the home folder of a person (a generated lock file, a spec, an example output).

Such a path ties a file to one computer and tells whose it is. Use a relative path or a neutral placeholder such as `<workspace-root>`.
"""
from __future__ import annotations

import re
import subprocess
from pathlib import Path

# A path into the home folder of a person on Windows (or the same seen from WSL): `<drive>:/Users/<name>` or `/mnt/<drive>/Users/<name>`.
# The placeholder names a document or a test uses instead of a real one are fine.
_PROFILE_PATH = re.compile(
    r"(?:(?<![A-Za-z0-9])[A-Za-z]:|/mnt/[A-Za-z])[\\/]+Users[\\/]+(?!(?:x|y|user|username|name|you|me|public|default|someone)(?![A-Za-z0-9_])|[<%${\[])[^\\/\s'\"`<>:*?|]+",
    re.IGNORECASE,
)
_MAX_BYTES = 2_000_000


def profile_path_hits(root: Path) -> list[str]:
    """`file:line` of every versioned text file that names a folder of a person's profile."""
    listing = subprocess.run(
        ("git", "ls-files", "-z"), cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False
    )
    if listing.returncode != 0:
        return ["could not list the versioned files"]
    hits: list[str] = []
    for name in (item for item in listing.stdout.decode("utf-8", errors="replace").split("\0") if item):
        path = root / name
        try:
            if not path.is_file() or path.stat().st_size > _MAX_BYTES:
                continue
            data = path.read_bytes()
        except OSError:
            continue
        if b"\0" in data[:8192]:
            continue
        for number, line in enumerate(data.decode("utf-8", errors="replace").splitlines(), 1):
            if _PROFILE_PATH.search(line):
                hits.append(f"{name}:{number}")
    return hits


def check_profile_paths(root: Path) -> str | None:
    """An error message when a versioned file names a profile folder, or None. `root` must be a git working tree."""
    found = profile_path_hits(root)
    if found:
        return f"versioned files must not name a folder of a user profile ({len(found)}: {', '.join(found[:3])})"
    return None
