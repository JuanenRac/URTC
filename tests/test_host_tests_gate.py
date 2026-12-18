# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
"""A CI run or a release build that cannot run the host tests fails; the switch that skips them carries the name of this project."""
import os
import re
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SH = (ROOT / "build_firmware.sh").read_text(encoding="utf-8")
BAT = (ROOT / "build_firmware.bat").read_text(encoding="utf-8")
SWITCHES = ("URTC_CI", "URTC_RELEASE", "URTC_SKIP_HOST_TESTS")


def step_1b() -> str:
    """The shell lines that decide whether the host tests run."""
    start = SH.index('if [ "${URTC_SKIP_HOST_TESTS:-0}" = "1" ]; then')
    end = SH.index("\nelse\n", start)
    return SH[start:end] + "\nelse\n    echo RUN\nfi\n"


def decide(env: dict) -> tuple[int, str]:
    """Runs that decision in a shell where no compiler is found."""
    prelude = 'PASS=0; WARN=0; FAIL=0; warn() { echo "WARN $1"; }; fail() { echo "FAIL $1"; }; command() { return 1; }; '
    prelude += "".join(f"export {name}={value}; " for name, value in env.items())
    clean = {name: value for name, value in os.environ.items() if name not in SWITCHES}   # the tests also run inside a build that sets them
    done = subprocess.run([str(shutil.which("bash")), "-c", prelude + "\n" + step_1b()], capture_output=True, text=True, timeout=60, env=clean)
    return done.returncode, done.stdout


class HostTestsGateTests(unittest.TestCase):
    def test_the_old_name_of_the_switch_is_gone(self):
        for path in ("build_firmware.sh", "build_firmware.bat", ".github/workflows/ci.yml"):
            self.assertNotIn("HYDRA_UMC_SKIP_HOST_TESTS", (ROOT / path).read_text(encoding="utf-8"), path)
        self.assertIn("URTC_SKIP_HOST_TESTS", SH)

    def test_the_windows_script_also_fails_when_they_are_required(self):
        self.assertTrue(re.search(r'if "%URTC_CI%"=="1" set "HOST_TESTS_REQUIRED=1"\s+if "%URTC_RELEASE%"=="1" set "HOST_TESTS_REQUIRED=1"', BAT))
        self.assertIn("if defined HOST_TESTS_REQUIRED (", BAT)

    @unittest.skipUnless(shutil.which("bash") and Path(shutil.which("bash")).parent.name.lower() != "system32", "needs a bash that is not the WSL launcher")
    def test_without_a_compiler_a_developer_is_warned_and_a_runner_or_a_release_fails(self):
        code, said = decide({})
        self.assertEqual(code, 0, said)
        self.assertIn("WARN no host C compiler", said)
        for name in ("URTC_CI", "URTC_RELEASE"):
            code, said = decide({name: "1"})
            self.assertEqual(code, 1, said)
            self.assertIn("FAIL no host C compiler", said)
        code, said = decide({"URTC_CI": "1", "URTC_SKIP_HOST_TESTS": "1"})      # asked for in so many words, as the later steps of the CI do
        self.assertEqual(code, 0, said)
        self.assertIn("skipped (URTC_SKIP_HOST_TESTS=1)", said)


if __name__ == "__main__":
    unittest.main()
