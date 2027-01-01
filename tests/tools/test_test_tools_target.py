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
printf '%s\\t%s\\t%s\\n' "$#" "${1-}" "${2-}" >>"$TRACE"
[[ "$#" = 2 && "$1" = -B ]] || exit 88
[[ -f "$2" ]] || exit 2
[[ "${FAIL_PATH-}" != "$2" ]] || exit 7
""")
        fake.chmod(0o755)
        self.trace = self.root / "trace"
        self.env = dict(os.environ, PATH=str(fake.parent) + os.pathsep + os.environ["PATH"],
                        TRACE=str(self.trace), FAIL_PATH="", LC_ALL="C")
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

    def test_labels_and_quotes_each_module_in_order(self):
        names = ("test_a.py", "test_b space.py", "test_c.py")
        run = self.run_target((*names, "other.py"))
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(self.calls(), [f"2\t-B\ttests/tools/{name}" for name in names])
        self.assertEqual(run.stdout.splitlines(), [f"==> test-tools: tests/tools/{name}" for name in names])

    def test_failure_is_fatal_and_stops_before_the_next_module(self):
        names = ("test_a.py", "test_b.py", "test_c.py")
        run = self.run_target(names, fail="tests/tools/test_b.py")
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(self.calls(), [f"2\t-B\ttests/tools/{name}" for name in names[:2]])
        self.assertEqual(run.stdout.splitlines(), [f"==> test-tools: tests/tools/{name}" for name in names[:2]])

    def test_empty_glob_fails_without_invoking_python(self):
        run = self.run_target(())
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("test-tools: no test modules found", run.stderr)
        self.assertEqual(self.calls(), [])


if __name__ == "__main__":
    unittest.main()
