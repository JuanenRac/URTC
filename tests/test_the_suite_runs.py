# =============================================================================
# URTC - tests/test_the_suite_runs.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Nothing here is skipped without anybody noticing: every test file gives unittest discovery at least one case (a file of plain functions gives none and
never runs), and where CI asks for the cryptography package, its tests cannot be skipped for want of it."""
from __future__ import annotations

import importlib.util
import os
import unittest
from pathlib import Path

TESTS = Path(__file__).resolve().parent


class TheSuiteRunsTests(unittest.TestCase):
    def test_every_test_file_gives_discovery_at_least_one_case(self) -> None:
        empty = [path.name for path in sorted(TESTS.glob("test_*.py"))
                 if unittest.TestLoader().discover(str(TESTS), pattern=path.name).countTestCases() == 0]
        self.assertEqual(empty, [])

    def test_the_cryptography_package_is_there_where_it_is_required(self) -> None:
        if os.environ.get("URTC_REQUIRE_CRYPTOGRAPHY") == "1":
            self.assertIsNotNone(importlib.util.find_spec("cryptography"), "the signing tests would be skipped: install the cryptography package")


if __name__ == "__main__":
    unittest.main()
