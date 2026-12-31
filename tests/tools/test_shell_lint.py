"""Exercise make lint's shell script discovery and failure propagation."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
INIT = "packages/andesite-initramfs/init"


class ShellLint(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-shell-lint.")
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.repo = root / "repo"
        self.repo.mkdir()
        self.bin = root / "bin"
        self.bin.mkdir()
        self.log = root / "shellcheck.jsonl"
        shutil.copyfile(TOP / "Makefile", self.repo / "Makefile")
        # Isolate package lint from this test; the real entry point still
        # selects tracked scripts and invokes ShellCheck with its normal flags.
        self.write("tools/lint", "#!/usr/bin/env python3\n", executable=True)
        self.write(INIT, "fixture without a shebang\n")
        shim = self.bin / "shellcheck"
        shim.write_text('''#!/usr/bin/env python3
import json, os, sys
with open(os.environ["CHECK_LOG"], "a") as log:
    log.write(json.dumps(sys.argv[1:]) + "\\n")
sys.exit(1 if os.environ.get("FAIL_SCRIPT") in [a.removeprefix("./") for a in sys.argv[1:]] else 0)
''')
        shim.chmod(0o755)
        self.env = dict(os.environ, PATH=str(self.bin) + os.pathsep + os.environ["PATH"],
                        CHECK_LOG=str(self.log))
        self.git("init", "-q")
        self.git("add", "--", "Makefile", "tools/lint", INIT)

    def write(self, name, content, executable=False):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        if executable:
            path.chmod(0o755)

    def git(self, *args):
        subprocess.run(["git", "-C", self.repo, *args], check=True,
                       text=True, capture_output=True, timeout=10)

    def lint(self, **extra_env):
        return subprocess.run(["make", "lint"], cwd=self.repo,
                              env=dict(self.env, **extra_env), capture_output=True,
                              text=True, timeout=10)

    def checks(self):
        return [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []

    def test_no_matches_is_not_an_error(self):
        result = self.lint()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.checks(), [["-S", "warning", INIT]])

    def test_shellcheck_receives_tracked_scripts_and_original_flags(self):
        scripts = ["a shell script", "-a-shell-script", "bash-example", "-"]
        self.write(scripts[0], "#!/bin/sh\ntrue\n")
        self.write(scripts[1], "#!/usr/bin/env bash\ntrue\n")
        # Keep the existing selector's treatment of shell snippets.
        self.write(scripts[2], "example:\n#!/bin/bash\n")
        self.write(scripts[3], "#!/bin/sh\ntrue\n")
        self.write("plain", "not a shell script\n")
        self.write("untracked", "#!/bin/sh\ntrue\n")
        self.git("add", "--", *scripts, "plain")
        result = self.lint()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        calls = self.checks()
        self.assertEqual(len(calls), 2, result.stdout + result.stderr)
        args, explicit = calls
        self.assertEqual(args[:5], ["-S", "warning", "-e", "SC1090", "--"])
        self.assertCountEqual(args[5:], ["./" + script for script in scripts])
        self.assertEqual(explicit, ["-S", "warning", INIT])

    def test_failed_file_listing_is_fatal(self):
        stub = self.bin / "git"
        stub.write_text("#!/bin/sh\necho 'fixture: git listing failed' >&2\nexit 42\n")
        stub.chmod(0o755)
        result = self.lint()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("git listing failed", result.stderr)

    def test_missing_tracked_file_is_fatal(self):
        self.write("missing.sh", "#!/bin/sh\ntrue\n")
        self.git("add", "--", "missing.sh")
        (self.repo / "missing.sh").unlink()
        result = self.lint()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("missing.sh", result.stderr)

    def test_shellcheck_failure_is_still_fatal(self):
        self.write("bad.sh", "#!/bin/sh\ntrue\n")
        self.git("add", "--", "bad.sh")
        result = self.lint(FAIL_SCRIPT="bad.sh")
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("bad.sh", [a.removeprefix("./") for a in self.checks()[0]])


if __name__ == "__main__":
    unittest.main()
