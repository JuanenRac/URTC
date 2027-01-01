# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
"""The ST sources of a firmware build are pinned by commit, and a cached or cut download is never taken as good."""
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class PinnedSourcesTests(unittest.TestCase):
    def setUp(self):
        self.pins = json.loads((ROOT / "tools" / "build_plan.json").read_text(encoding="utf-8"))["pins"]
        self.sh = (ROOT / "build_firmware.sh").read_text(encoding="utf-8")
        self.bat = (ROOT / "build_firmware.bat").read_text(encoding="utf-8")

    def test_every_source_is_pinned_by_a_full_commit(self):
        repos = [name[:-len("_REPO")] for name in self.pins if name.endswith("_REPO")]
        self.assertEqual(3, len(repos))
        for name in repos:
            self.assertRegex(self.pins.get(name + "_COMMIT", ""), r"^[0-9a-f]{40}$", name)

    def test_both_scripts_fetch_every_source_through_the_checked_download(self):
        for name in ("HAL", "CMSIS_DEVICE", "CMSIS_CORE"):
            self.assertRegex(self.sh, r'(?m)^fetch_pinned "[^"]+" "\$%s_REPO" "\$%s_COMMIT"' % (name, name))
            self.assertRegex(self.bat, r'(?m)^call :fetch_pinned "[^"]+" "%%%s_REPO%%" %%%s_COMMIT%%' % (name, name))

    def test_no_script_clones_a_source_without_a_commit(self):
        for text in (self.sh, self.bat):
            self.assertIsNone(re.search(r"git [^\n]*\bclone\b[^\n]*_REPO", text))


if __name__ == "__main__":
    unittest.main()
