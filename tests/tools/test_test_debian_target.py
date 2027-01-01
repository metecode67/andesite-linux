"""Run the actual test-debian target using only inert scratch Python stubs."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("test_debian.py", "test_appimage.py")


class TestDebianTarget(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        shutil.copy2(TOP / "Makefile", self.root / "Makefile")
        self.tests = self.root / "tests/debian"
        self.tests.mkdir(parents=True)
        fake = self.root / "bin/python3"
        fake.parent.mkdir()
        fake.write_text("""#!/bin/bash
[[ -v LC_ALL ]] && locale_present=1 || locale_present=0
printf '%s\\t%s\\t%s\\t%s\\t%s\\t%s\\n' "$#" "$1" "$2" "$QUARRY" "$locale_present" "$LC_ALL" >>"$TRACE"
[[ "$#" = 2 && "$1" = -B ]] || exit 88
[[ -f "$2" ]] || exit 2
[[ "$FAIL_PATH" != "$2" ]] || exit 7
""")
        fake.chmod(0o755)
        self.trace = self.root / "trace"
        self.quarry = str(self.root / "not a real quarry")
        self.env = dict(os.environ, PATH=str(fake.parent) + os.pathsep + os.environ["PATH"],
                        TRACE=str(self.trace), FAIL_PATH="", LC_ALL="C.UTF-8")
        for key in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL", "QUARRY"):
            self.env.pop(key, None)

    def run_target(self, names, fail=""):
        for name in names:
            (self.tests / name).touch()
        return subprocess.run(["make", "--no-print-directory", "test-debian", "QUARRY=" + self.quarry],
                              cwd=self.root, env=dict(self.env, FAIL_PATH=fail),
                              capture_output=True, text=True, timeout=10)

    def calls(self):
        return self.trace.read_text().splitlines() if self.trace.exists() else []

    def expected_calls(self, names):
        return [f"2\t-B\ttests/debian/{name}\t{self.quarry}\t{int('LC_ALL' in self.env)}\t{self.env.get('LC_ALL', '')}" for name in names]

    def expected_labels(self, names):
        return [f"==> test-debian: tests/debian/{name}" for name in names]

    def test_original_suites_first_and_additional_modules_once(self):
        names = (*REQUIRED, "test_Z.py", "test_aa.py", "test_b name.py", "test_sonames.py")
        result = self.run_target((*reversed(names), "survey.py", "test_notes.txt"))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls(names))
        self.assertEqual(result.stdout.splitlines(), self.expected_labels(names))

    def test_no_extra_modules_keeps_both_mandatory_suites(self):
        result = self.run_target(REQUIRED)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls(REQUIRED))
        self.assertEqual(result.stdout.splitlines(), self.expected_labels(REQUIRED))

    def test_error_in_new_module_still_fails_gate_and_stops(self):
        names = (*REQUIRED, "test_beside.py", "test_places.py")
        result = self.run_target(names, fail="tests/debian/test_beside.py")
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls(names[:-1]))
        self.assertEqual(result.stdout.splitlines(), self.expected_labels(names[:-1]))

    def test_required_suite_missing_still_fails_before_extras(self):
        result = self.run_target(("test_debian.py", "test_beside.py"))
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls(REQUIRED[:1]))

    def test_required_failure_stops_before_appimage_and_extras(self):
        result = self.run_target((*REQUIRED, "test_beside.py"), fail="tests/debian/test_debian.py")
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls(REQUIRED[:1]))

    def test_nonregular_matches_fail_closed_without_execution(self):
        (self.tests / "test_beside.py").mkdir()
        result = self.run_target(REQUIRED)
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls(REQUIRED))

    def test_symlink_is_not_executed(self):
        (self.tests / "inert.py").touch()
        (self.tests / "test_beside.py").symlink_to("inert.py")
        result = self.run_target(REQUIRED)
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls(REQUIRED))

    def test_symlinked_test_directory_is_not_traversed(self):
        for name in REQUIRED:
            (self.tests / name).touch()
        other = self.root / "other-debian"
        self.tests.rename(other)
        self.tests.symlink_to(other, target_is_directory=True)
        result = self.run_target(())
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), [])

    def test_symlinked_tests_parent_is_not_traversed(self):
        for name in REQUIRED:
            (self.tests / name).touch()
        parent = self.tests.parent
        other = self.root / "other-tests"
        parent.rename(other)
        parent.symlink_to(other, target_is_directory=True)
        result = self.run_target(())
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), [])

    def test_unset_locale_stays_unset_for_tests(self):
        self.env.pop("LC_ALL")
        result = self.run_target((*REQUIRED, "test_extra.py"))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), self.expected_calls((*REQUIRED, "test_extra.py")))


if __name__ == "__main__":
    unittest.main()
