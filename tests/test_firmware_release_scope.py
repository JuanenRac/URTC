# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
"""Tests for tools/firmware_release_scope.py: a firmware release is not justified by document-only changes."""
import importlib.util
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location("firmware_release_scope", ROOT / "tools" / "firmware_release_scope.py")
frs = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(frs)


class ClassifyTests(unittest.TestCase):
    def test_texts_pictures_and_drawings_are_documents(self):
        for path in ("README.md", "README_spa.md", "CHANGELOG.md", "LICENSE", "docs/CANBUS.TXT", "docs/ESTOP_MASTER_ANNOUNCE.md",
                     "images/TOOL_3D_PRINTER.png", "PCB/board.pdf", "3D/case.svg", "docs\\KEYS.md", "VERSION_CHECKLIST.txt"):
            self.assertTrue(frs.is_document(path), path)

    def test_code_tooling_and_unknown_paths_are_not_documents(self):
        for path in ("src/F303-master/firmware_safety.c", "tests/test_estop_follow.c", "tools/ci_validate.py", "build_firmware.sh",
                     "urtc.project.json", "docs/urtc_common.lock.json", "keys/release.pub", ".github/workflows/ci.yml",
                     "src/readme.md", "tools/NOTES.txt", "something_new/file.dat", ""):
            self.assertFalse(frs.is_document(path), path)

    def test_documents_only_means_no_release(self):
        answer = frs.classify(["README.md", "docs/CANBUS.TXT", "images/a.png", "\n"])
        self.assertFalse(answer["release"])
        self.assertEqual(answer["other"], [])
        self.assertEqual(len(answer["documents"]), 3)

    def test_one_firmware_path_among_documents_means_release(self):
        answer = frs.classify(["README.md", "src/F303-master/firmware_safety.c"])
        self.assertTrue(answer["release"])
        self.assertEqual(answer["other"], ["src/F303-master/firmware_safety.c"])

    def test_no_change_at_all_is_not_a_release(self):
        self.assertFalse(frs.classify([])["release"])


def _git(cwd, *args):
    subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", *args], cwd=cwd, check=True, capture_output=True)


class RepositoryTests(unittest.TestCase):
    def test_exit_status_follows_the_changes_since_the_tag(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            _git(repo, "init", "-q")
            (repo / "src").mkdir()
            (repo / "src" / "main.c").write_text("a\n")
            (repo / "README.md").write_text("a\n")
            _git(repo, "add", ".")
            _git(repo, "commit", "-q", "-m", "first")
            _git(repo, "tag", "v1.0.0")
            (repo / "README.md").write_text("b\n")
            _git(repo, "commit", "-q", "-am", "docs")
            with mock.patch("os.getcwd", return_value=str(repo)), mock.patch.object(
                    frs, "_git", side_effect=lambda *a: subprocess.run(["git", *a], cwd=repo, capture_output=True, text=True, check=True).stdout):
                self.assertEqual(frs.main([]), 1)
                (repo / "src" / "main.c").write_text("b\n")
                _git(repo, "commit", "-q", "-am", "code")
                self.assertEqual(frs.main(["--since", "v1.0.0", "--json"]), 0)

    def test_an_unknown_base_is_an_error_not_a_release(self):
        with mock.patch.object(frs, "_git", side_effect=RuntimeError("bad revision")):
            self.assertEqual(frs.main(["--since", "nope"]), 2)


if __name__ == "__main__":
    unittest.main()
