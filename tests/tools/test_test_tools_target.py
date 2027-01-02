"""Run the actual test-tools target against a fake interpreter in scratch."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]


class TestToolsTarget(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        shutil.copy2(TOP / "Makefile", self.root / "Makefile")
        self.tests = self.root / "tests/tools"
        self.tests.mkdir(parents=True)
        fake = self.root / "bin/python3"
        fake.parent.mkdir()
        fake.write_text("""#!/bin/bash
[[ -v LC_ALL ]] && locale_present=1 || locale_present=0
printf '%s\\t%s\\t%s\\t%s\\t%s\\n' "$#" "${1-}" "${2-}" "$locale_present" "${LC_ALL-}" >>"$TRACE"
[[ "$#" = 2 && "$1" = -B ]] || exit 88
[[ -f "$2" ]] || exit 2
[[ "${FAIL_PATH-}" != "$2" ]] || exit 7
""")
        fake.chmod(0o755)
        self.trace = self.root / "trace"
        self.env = dict(os.environ, PATH=str(fake.parent) + os.pathsep + os.environ["PATH"],
                        TRACE=str(self.trace), FAIL_PATH="", LC_ALL="en_US.UTF-8")
        for key in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
            self.env.pop(key, None)

    def run_target(self, names, fail=""):
        for name in names:
            (self.tests / name).touch()
        return subprocess.run(["make", "--no-print-directory", "test-tools"], cwd=self.root,
                              env=dict(self.env, FAIL_PATH=fail),
                              capture_output=True, text=True, timeout=10)

    def calls(self):
        return self.trace.read_text().splitlines() if self.trace.exists() else []

    def expected_calls(self, names):
        return [f"2\t-B\ttests/tools/{name}\t{int('LC_ALL' in self.env)}\t{self.env.get('LC_ALL', '')}"
                for name in names]

    def expected_labels(self, names):
        return [f"==> test-tools: tests/tools/{name}" for name in names]

    def test_labels_and_quotes_each_module_in_c_order(self):
        names = ("test_Z.py", "test_aa.py", "test_b space.py", "test_c.py")
        run = self.run_target((*reversed(names), "other.py", "test_notes.txt"))
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(self.calls(), self.expected_calls(names))
        self.assertEqual(run.stdout.splitlines(), self.expected_labels(names))

    def test_failure_is_fatal_and_stops_before_the_next_module(self):
        names = ("test_a.py", "test_b.py", "test_c.py")
        run = self.run_target(names, fail="tests/tools/test_b.py")
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(self.calls(), self.expected_calls(names[:2]))
        self.assertEqual(run.stdout.splitlines(), self.expected_labels(names[:2]))

    def test_empty_glob_fails_without_invoking_python(self):
        run = self.run_target(())
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("test-tools: no test modules found", run.stderr)
        self.assertEqual(self.calls(), [])

    def test_nonregular_matches_fail_closed_without_execution(self):
        (self.tests / "test_beside.py").mkdir()
        run = self.run_target(())
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("not a regular test file", run.stderr)
        self.assertEqual(self.calls(), [])

    def test_symlink_is_not_executed(self):
        (self.tests / "inert.py").touch()
        (self.tests / "test_beside.py").symlink_to("inert.py")
        run = self.run_target(())
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("not a regular test file", run.stderr)
        self.assertEqual(self.calls(), [])

    def test_symlinked_test_directory_is_not_traversed(self):
        (self.tests / "test_a.py").touch()
        other = self.root / "other-tools"
        self.tests.rename(other)
        self.tests.symlink_to(other, target_is_directory=True)
        run = self.run_target(())
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("expected regular tests/tools directory", run.stderr)
        self.assertEqual(self.calls(), [])

    def test_symlinked_tests_parent_is_not_traversed(self):
        (self.tests / "test_a.py").touch()
        parent = self.tests.parent
        other = self.root / "other-tests"
        parent.rename(other)
        parent.symlink_to(other, target_is_directory=True)
        run = self.run_target(())
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("expected regular tests/tools directory", run.stderr)
        self.assertEqual(self.calls(), [])

    def test_unset_locale_stays_unset_for_tests(self):
        self.env.pop("LC_ALL")
        run = self.run_target(("test_Z.py", "test_aa.py"))
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(self.calls(), self.expected_calls(("test_Z.py", "test_aa.py")))


if __name__ == "__main__":
    unittest.main()
