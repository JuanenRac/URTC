# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
"""Edge cases, failures and cut-short inputs of the build tooling: size gate, header version reader and the notes of a release.

Every test is deterministic: the random inputs come from a generator with a fixed seed, and nothing needs a compiler, the network or a board.
"""
import contextlib
import importlib.util
import io
import json
import re
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tools"))


def _load(name: str, relative: str):
    spec = importlib.util.spec_from_file_location(name, ROOT / relative)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


size = _load("urtc_edge_bootloader_size", "tools/bootloader_size.py")
header_version = _load("urtc_edge_read_header_version", "tools/read_header_version.py")
changelog = _load("urtc_edge_changelog_section", "tools/changelog_section.py")
release_set = _load("urtc_edge_verify_release_set", "tools/verify_release_set.py")

LINKER = "MEMORY\n{\n  FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 16K\n  RAM (xrw) : ORIGIN = 0x20000000, LENGTH = 8K\n}\n"


def _run(function, *args):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = function(*args)
    return code, out.getvalue(), err.getvalue()


class SizeToolFixture(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        (self.root / "boot.ld").write_text(LINKER, encoding="utf-8")
        (self.root / "out").mkdir()
        (self.root / "out" / "boot.elf").write_bytes(b"\x7fELF")
        patcher = mock.patch.object(size, "ROOT", self.root)
        patcher.start()
        self.addCleanup(patcher.stop)

    def entry(self, **extra):
        entry = {"elf_glob": "out/*.elf", "linker": "boot.ld", "flash_margin_bytes": 100, "ram_margin_bytes": 100}
        entry.update(extra)
        return entry

    @staticmethod
    def fake_size(text, data, bss):
        completed = subprocess.CompletedProcess([], 0, stdout=f"text data bss dec hex filename\n{text} {data} {bss} 0 0 boot.elf\n")
        return mock.patch.object(size.subprocess, "run", return_value=completed)


class MeasureTests(SizeToolFixture):
    def test_flash_and_ram_are_worked_out_from_text_data_and_bss(self):
        with self.fake_size(1000, 24, 200):
            row = size.measure(self.entry())
        self.assertEqual((row["flash_used"], row["flash_free"]), (1024, 16384 - 1024))
        self.assertEqual((row["ram_used"], row["ram_free"]), (224, 8192 - 224))
        self.assertEqual(row["elf"], "boot.elf")

    def test_no_elf_is_a_failure_and_so_are_two(self):
        (self.root / "out" / "boot.elf").unlink()
        with self.assertRaises(FileNotFoundError):
            size.measure(self.entry())
        (self.root / "out" / "a.elf").write_bytes(b"1")
        (self.root / "out" / "b.elf").write_bytes(b"2")
        with self.assertRaisesRegex(FileNotFoundError, "found 2"):
            size.measure(self.entry())

    def test_a_region_the_linker_does_not_have_is_named(self):
        with self.assertRaises(KeyError) as caught:
            size.measure(self.entry(flash_region="ROM"))
        self.assertIn("ROM", str(caught.exception))

    def test_a_custom_region_name_is_used(self):
        (self.root / "boot.ld").write_text(LINKER.replace("FLASH", "BOOT"), encoding="utf-8")
        with self.fake_size(10, 0, 0):
            self.assertEqual(size.measure(self.entry(flash_region="BOOT"))["flash_region"], 16384)

    def test_a_bad_tool_output_is_a_value_error(self):
        with mock.patch.object(size.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, stdout="text data bss\nx y z\n")):
            with self.assertRaises(ValueError):
                size.measure(self.entry())

    def test_a_missing_size_tool_is_reported_and_not_raised_by_evaluate(self):
        with mock.patch.object(size.subprocess, "run", side_effect=FileNotFoundError("arm-none-eabi-size")):
            results, problems = size.evaluate({"bootloaders": {"main": self.entry()}})
        self.assertEqual(results, [])
        self.assertEqual(len(problems), 1)
        self.assertTrue(problems[0].startswith("main: "))

    def test_a_failing_size_tool_is_reported(self):
        failure = subprocess.CalledProcessError(2, "arm-none-eabi-size")
        with mock.patch.object(size.subprocess, "run", side_effect=failure):
            _, problems = size.evaluate({"bootloaders": {"main": self.entry()}})
        self.assertEqual(len(problems), 1)


class EvaluateTests(SizeToolFixture):
    def test_exactly_the_margin_passes_and_one_byte_less_fails(self):
        with self.fake_size(16384 - 100, 0, 0):
            _, problems = size.evaluate({"bootloaders": {"main": self.entry()}})
        self.assertEqual(problems, [])
        with self.fake_size(16384 - 99, 0, 0):
            _, problems = size.evaluate({"bootloaders": {"main": self.entry()}})
        self.assertEqual(len(problems), 1)
        self.assertIn("flash", problems[0])

    def test_ram_is_judged_apart_from_flash(self):
        with self.fake_size(10, 0, 8192 - 99):
            _, problems = size.evaluate({"bootloaders": {"main": self.entry()}})
        self.assertEqual(len(problems), 1)
        self.assertIn("RAM", problems[0])

    def test_both_limits_broken_gives_two_problems(self):
        with self.fake_size(16384, 0, 8192):
            _, problems = size.evaluate({"bootloaders": {"main": self.entry()}})
        self.assertEqual(len(problems), 2)

    def test_every_bootloader_is_measured_even_after_one_fails(self):
        config = {"bootloaders": {"first": self.entry(elf_glob="none/*.elf"), "second": self.entry()}}
        with self.fake_size(10, 0, 0):
            results, problems = size.evaluate(config)
        self.assertEqual([name for name, _ in results], ["second"])
        self.assertEqual(len(problems), 1)

    def test_the_table_without_problems_has_no_warning_block(self):
        with self.fake_size(10, 0, 0):
            results, problems = size.evaluate({"bootloaders": {"main": self.entry()}})
        text = size.markdown(results, problems)
        self.assertNotIn("Too big", text)
        self.assertTrue(text.endswith("\n"))


class MainTests(SizeToolFixture):
    def write_config(self, **extra):
        path = self.root / "config.json"
        path.write_text(json.dumps({"bootloaders": {"main": self.entry(**extra)}}), encoding="utf-8")
        return str(path)

    def test_a_bootloader_that_fits_exits_zero_and_appends_the_summary(self):
        summary = self.root / "summary.md"
        summary.write_text("before\n", encoding="utf-8")
        with self.fake_size(10, 0, 0):
            code, out, err = _run(size.main, ["--config", self.write_config(), "--summary", str(summary)])
        self.assertEqual((code, err), (0, ""))
        self.assertIn("| main |", out)
        text = summary.read_text(encoding="utf-8")
        self.assertTrue(text.startswith("before\n"))
        self.assertIn("### Bootloader size", text)

    def test_one_that_does_not_fit_exits_one_with_an_error_annotation(self):
        with self.fake_size(16384, 0, 0):
            code, _, err = _run(size.main, ["--config", self.write_config()])
        self.assertEqual(code, 1)
        self.assertIn("::error::main:", err)

    def test_a_config_that_is_not_json_fails_loudly(self):
        path = self.root / "broken.json"
        path.write_text("{ not json", encoding="utf-8")
        with self.assertRaises(json.JSONDecodeError):
            size.main(["--config", str(path)])

    def test_a_missing_config_fails_loudly(self):
        with self.assertRaises(FileNotFoundError):
            size.main(["--config", str(self.root / "absent.json")])


class RegionParsingTests(unittest.TestCase):
    def test_units_and_hexadecimal_origins(self):
        text = "FLASH (rx) : ORIGIN = 0x0, LENGTH = 1M\nRAM (rwx): ORIGIN=0x20000000,LENGTH=512\nCCM (rw) : ORIGIN = 1, LENGTH = 2K"
        self.assertEqual(size.regions(text), {"FLASH": 1048576, "RAM": 512, "CCM": 2048})

    def test_no_regions_gives_an_empty_map(self):
        self.assertEqual(size.regions(""), {})
        self.assertEqual(size.regions("/* FLASH : ORIGIN = , LENGTH = */"), {})

    def test_random_text_never_raises_and_never_invents_a_region(self):
        rng = random.Random(20260101)
        alphabet = "FLASHRAM():=, \n0x19KMrwx;{}"
        for _ in range(300):
            text = "".join(rng.choice(alphabet) for _ in range(rng.randint(0, 80)))
            found = size.regions(text)
            self.assertTrue(all(isinstance(v, int) and v >= 0 for v in found.values()))

    def test_size_output_with_a_single_line_is_a_failure(self):
        with self.assertRaises(IndexError):
            size.parse_size("")
        with self.assertRaises(ValueError):
            size.parse_size("text data bss dec hex filename")

    def test_only_the_last_line_counts(self):
        self.assertEqual(size.parse_size("1 2 3 6 6 a.elf\n4 5 6 15 f b.elf\n"), (4, 5, 6))


class HeaderVersionTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.dir = Path(self._tmp.name)

    def header(self, text):
        path = self.dir / "version.h"
        path.write_text(text, encoding="utf-8")
        return str(path)

    def test_the_version_is_printed_as_three_numbers(self):
        path = self.header("#define URTC_VERSION_MAJOR 1\n#define URTC_VERSION_MINOR 22\n#define URTC_VERSION_PATCH 333\n")
        code, out, _ = _run(header_version.main, ["read_header_version.py", path, "URTC_VERSION"])
        self.assertEqual((code, out), (0, "1.22.333\n"))

    def test_wrong_number_of_arguments_prints_the_usage(self):
        for argv in (["x"], ["x", "a"], ["x", "a", "b", "c"]):
            code, _, err = _run(header_version.main, argv)
            self.assertEqual(code, 1)
            self.assertIn("usage", err)

    def test_a_macro_that_is_not_there_stops_the_tool_without_a_version(self):
        path = self.header("#define URTC_VERSION_MAJOR 1\n#define URTC_VERSION_MINOR 2\n")
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()) as out:
            with self.assertRaises(SystemExit) as stop:
                header_version.main(["x", path, "URTC_VERSION"])
        self.assertEqual(stop.exception.code, 1)
        self.assertEqual(out.getvalue(), "")
        self.assertIn("URTC_VERSION_PATCH", err.getvalue())

    def test_a_prefix_that_is_not_in_the_file_is_refused(self):
        path = self.header("#define OTHER_MAJOR 1\n#define OTHER_MINOR 2\n#define OTHER_PATCH 3\n")
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            header_version.main(["x", path, "URTC_VERSION"])

    def test_a_file_that_is_not_there_raises(self):
        with self.assertRaises(FileNotFoundError):
            header_version.main(["x", str(self.dir / "nothing.h"), "URTC_VERSION"])

    def test_the_real_headers_of_the_repository_give_a_three_part_version(self):
        manifest = json.loads((ROOT / "urtc.project.json").read_text(encoding="utf-8"))
        declares = re.compile(r"^#define (\w+_VERSION)_MAJOR[ \t]+\d", re.M)
        headers = sorted(p for p in ROOT.glob("src/**/*.h") if declares.search(p.read_text(encoding="utf-8", errors="replace")))
        self.assertTrue(manifest)
        self.assertTrue(headers, "no version header was found: the loop below would check nothing")
        checked = 0
        for path in headers:
            text = path.read_text(encoding="utf-8")
            for prefix in sorted(set(declares.findall(text))):
                code, out, _ = _run(header_version.main, ["x", str(path), prefix])
                self.assertEqual(code, 0)
                self.assertRegex(out, r"^\d+\.\d+\.\d+\n$")
                checked += 1
        self.assertGreater(checked, 0, "no version macro was found in any header")


class ChangelogEdgeTests(unittest.TestCase):
    def test_a_version_that_only_looks_like_another_is_not_matched(self):
        text = "## [0.3.10]\n\nten\n\n## [0.3.1]\n\none\n"
        self.assertEqual(changelog.section(text, "0.3.1"), "one\n")
        self.assertEqual(changelog.section(text, "0.3.10"), "ten\n")
        self.assertIsNone(changelog.section(text, "0.3"))

    def test_regex_characters_in_a_version_are_taken_literally(self):
        self.assertIsNone(changelog.section("## [0x3x1]\n\nbody\n", "0.3.1"))

    def test_an_empty_section_counts_as_missing(self):
        self.assertIsNone(changelog.section("## [1.0.0]\n\n\n## [0.9.0]\n\nold\n", "1.0.0"))
        self.assertIsNone(changelog.section("## [1.0.0]", "1.0.0"))

    def test_the_last_section_runs_to_the_end_and_crlf_is_understood(self):
        self.assertEqual(changelog.section("## [1.0.0]\r\n\r\nline\r\n", "1.0.0"), "line\n")

    def test_the_heading_can_be_kept(self):
        self.assertEqual(changelog.section("## [1.0.0] - Name\n\nbody\n", "1.0.0", True), "## [1.0.0] - Name\n\nbody\n")

    def test_subheadings_of_three_hashes_stay_inside_the_section(self):
        text = "## [1.0.0]\n\n### Added\n\n- x\n\n## [0.9.0]\n\nold\n"
        self.assertEqual(changelog.section(text, "1.0.0"), "### Added\n\n- x\n")

    def test_random_changelogs_never_raise_and_never_leak_the_next_section(self):
        rng = random.Random(7)
        pieces = ["## [1.0.0]\n", "## [0.9.0]\n", "text\n", "\n", "### Added\n", "- item\n", "## [Unreleased]\n"]
        for _ in range(300):
            text = "".join(rng.choice(pieces) for _ in range(rng.randint(0, 12)))
            found = changelog.section(text, "1.0.0")
            if found is not None:
                self.assertFalse(any(line.startswith("## ") for line in found.splitlines()))

    def test_row_version_reads_only_the_row_of_the_repository(self):
        table = "| Tool (`URTC-X`) | a | 0.3.9 |\n| Other (`URTC-XY`) | a | 1.0.0 |\n"
        self.assertEqual(changelog.row_version(table, "URTC-X"), "0.3.9")
        self.assertEqual(changelog.row_version(table, "URTC-XY"), "1.0.0")
        self.assertIsNone(changelog.row_version(table, "URTC-Z"))
        self.assertIsNone(changelog.row_version("| Tool (`URTC-X`) | a | 0.3 |\n", "URTC-X"))
        self.assertIsNone(changelog.row_version("| Tool (`URTC-X`) | a | 0.3.9.1.2 |\n", "URTC-X"))

    def test_four_part_versions_are_read(self):
        self.assertEqual(changelog.row_version("| T (`URTC-X`) | a | 0.8.0.1 |\n", "URTC-X"), "0.8.0.1")


class TableProblemTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)

    def manifest(self, text):
        (self.root / "urtc.project.json").write_text(text, encoding="utf-8")

    def test_a_missing_manifest_or_one_without_fields_is_a_problem(self):
        self.assertIn("urtc.project.json", changelog.table_problem("", "1.0.0", self.root))
        for text in ("{}", '{"name": "URTC-X"}', "[]", "not json", '{"name": "A", "version": "x.y.z"}'):
            self.manifest(text)
            self.assertIn("urtc.project.json", changelog.table_problem("", "1.0.0", self.root), text)

    def test_a_version_older_than_the_manifest_is_not_checked(self):
        self.manifest('{"name": "URTC-X", "version": "1.2.0"}')
        self.assertIsNone(changelog.table_problem("", "1.1.9", self.root))

    def test_the_row_must_name_the_version_of_the_notes(self):
        self.manifest('{"name": "URTC-X", "version": "1.2.0"}')
        good = "| T (`URTC-X`) | a | 1.2.0 |\n"
        self.assertIsNone(changelog.table_problem(good, "1.2.0", self.root))
        self.assertIn("names 1.1.0", changelog.table_problem("| T (`URTC-X`) | a | 1.1.0 |\n", "1.2.0", self.root))
        self.assertIn("no version", changelog.table_problem("", "1.2.0", self.root))

    def test_a_newer_version_than_the_manifest_is_still_checked(self):
        self.manifest('{"name": "URTC-X", "version": "1.2.0"}')
        self.assertIsNotNone(changelog.table_problem("| T (`URTC-X`) | a | 1.2.0 |\n", "1.3.0", self.root))

    def test_the_compatibility_table_drops_its_generator_comment_and_is_missing_when_absent(self):
        self.assertIsNone(changelog.compatibility_table(self.root))
        (self.root / "docs").mkdir()
        (self.root / "docs" / "COMPATIBILITY.md").write_text("<!-- GENERATED by x -->\n| a | b |\n", encoding="utf-8")
        self.assertEqual(changelog.compatibility_table(self.root), "| a | b |\n")


class ChangelogMainTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        (self.root / "CHANGELOG.md").write_text("## [1.2.0] - Name\n\n- note\n\n## [1.1.0]\n\nold\n", encoding="utf-8")
        # the defaults of these two are bound to the real folder when the module loads, so main() is pointed at the temporary folder here
        real_table, real_problem = changelog.compatibility_table, changelog.table_problem
        for name, patched in (("ROOT", self.root),
                              ("compatibility_table", lambda root=self.root: real_table(root)),
                              ("table_problem", lambda table, version, root=self.root: real_problem(table, version, root))):
            patcher = mock.patch.object(changelog, name, patched)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_the_arguments_must_be_one_version(self):
        for argv in ([], ["1.2.0", "1.1.0"], ["v1.2.0"], ["1.2"], ["1.2.0.1.1"], ["--heading"]):
            code, _, err = _run(changelog.main, argv)
            self.assertEqual(code, 2, argv)
            self.assertIn("usage", err)

    def test_the_notes_are_printed_and_the_heading_is_optional(self):
        code, out, _ = _run(changelog.main, ["1.2.0"])
        self.assertEqual((code, out), (0, "- note\n"))
        code, out, _ = _run(changelog.main, ["1.2.0", "--heading"])
        self.assertTrue(out.startswith("## [1.2.0] - Name"))

    def test_a_version_without_notes_is_a_failure(self):
        code, out, err = _run(changelog.main, ["9.9.9"])
        self.assertEqual((code, out), (1, ""))
        self.assertIn("no section", err)

    def test_compat_needs_the_table_and_a_row_for_this_version(self):
        code, _, err = _run(changelog.main, ["1.2.0", "--compat"])
        self.assertEqual(code, 1)
        self.assertIn("COMPATIBILITY.md is missing", err)
        (self.root / "docs").mkdir()
        (self.root / "docs" / "COMPATIBILITY.md").write_text("| T (`URTC-X`) | a | 1.1.0 |\n", encoding="utf-8")
        (self.root / "urtc.project.json").write_text('{"name": "URTC-X", "version": "1.2.0"}', encoding="utf-8")
        code, out, err = _run(changelog.main, ["1.2.0", "--compat"])
        self.assertEqual((code, out), (1, ""))
        self.assertIn("names 1.1.0", err)
        (self.root / "docs" / "COMPATIBILITY.md").write_text("| T (`URTC-X`) | a | 1.2.0 |\n", encoding="utf-8")
        code, out, _ = _run(changelog.main, ["1.2.0", "--compat"])
        self.assertEqual(code, 0)
        self.assertIn("- note", out)
        self.assertIn("| T (`URTC-X`) | a | 1.2.0 |", out)


class ReleaseSetEdgeTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.folder = Path(self._tmp.name)

    def test_a_folder_that_does_not_exist_is_one_problem_and_no_files(self):
        problems, names = release_set.verify_set(self.folder / "absent", "v0.0.1", records=False)
        self.assertEqual(names, [])
        self.assertEqual(len(problems), 1)
        self.assertIn("is not a folder", problems[0])

    def test_a_public_key_that_is_not_the_pinned_one_is_refused(self):
        problems, _ = release_set.verify_set(self.folder, "v0.0.1", public_hex="00" * 32, records=False)
        self.assertTrue(any("not the one pinned" in problem for problem in problems))

    def test_a_tag_that_is_not_the_manifest_version_is_refused(self):
        problems, _ = release_set.verify_set(self.folder, "v0.0.1", records=False)
        self.assertTrue(any("is not v" in problem for problem in problems))

    def test_a_stray_file_belongs_to_no_component(self):
        (self.folder / "stray.txt").write_text("x", encoding="utf-8")
        problems, names = release_set.verify_set(self.folder, "v0.0.1", records=False)
        self.assertNotIn("stray.txt", names)
        self.assertTrue(any("stray.txt is in the folder" in problem for problem in problems))

    def test_a_registry_without_the_release_key_stops_the_tool(self):
        with self.assertRaises(SystemExit):
            release_set.registry_public_key({"keys": [{"id": "another", "public": "AA"}]})
        self.assertEqual(release_set.registry_public_key({"keys": [{"id": release_set.KEY_ID, "public": "AbCd"}]}), "abcd")

    def test_main_prints_fail_and_exits_one_with_problems_and_writes_no_list(self):
        listing = self.folder / "list.txt"
        with mock.patch.object(release_set, "verify_set", return_value=(["broken"], ["a.bin"])):
            code, out, _ = _run(release_set.main, [str(self.folder), "--tag", "v1", "--list-file", str(listing)])
        self.assertEqual(code, 1)
        self.assertIn("PROBLEM broken", out)
        self.assertIn("VERIFY_RELEASE_SET=FAIL", out)
        self.assertFalse(listing.exists())

    def test_main_prints_pass_and_lists_the_files_when_clean(self):
        listing = self.folder / "list.txt"
        with mock.patch.object(release_set, "verify_set", return_value=([], ["a.bin", "b.bin"])):
            code, out, _ = _run(release_set.main, [str(self.folder), "--tag", "v1", "--list-file", str(listing)])
        self.assertEqual(code, 0)
        self.assertIn("VERIFY_RELEASE_SET=PASS", out)
        self.assertEqual(listing.read_text(encoding="utf-8"), "a.bin\nb.bin\n")

    def test_main_needs_a_tag(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as stop:
            release_set.main([str(self.folder)])
        self.assertEqual(stop.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
