"""Exercise the kernel configuration verifier with generated files, not a kernel build."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
MKCONFIG = TOP / "packages/linux/mkconfig"


class LinuxMkconfig(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-mkconfig.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.recipe = self.root / "recipe files"
        self.config = self.recipe / "config"
        self.work = self.root / "kernel source"
        self.config.mkdir(parents=True)
        (self.work / "scripts/kconfig").mkdir(parents=True)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.resolved = self.root / "resolved"
        self.trace = self.root / "trace"
        self.stub(self.bin / "make", """#!/usr/bin/env python3
import json, os, pathlib, shutil, sys
with open(os.environ["TRACE"], "a") as f:
    print(json.dumps(["make", *sys.argv[1:]]), file=f)
target = sys.argv[-1]
if os.environ.get("FAIL_STEP") == target:
    sys.exit(7)
if target == "x86_64_defconfig" and os.environ.get("MISSING_CONFIG") != "1":
    shutil.copyfile(os.environ["RESOLVED"], ".config")
    if os.environ.get("UNREADABLE_CONFIG") == "1":
        pathlib.Path(".config").chmod(0)
""")
        self.stub(self.work / "scripts/kconfig/merge_config.sh", """#!/usr/bin/env python3
import json, os, sys
assert os.environ["KCONFIG_CONFIG"] == ".config"
with open(os.environ["TRACE"], "a") as f:
    print(json.dumps(["merge", *sys.argv[1:]]), file=f)
if os.environ.get("FAIL_STEP") == "merge":
    sys.exit(9)
""")
        self.env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}",
                        TRACE=str(self.trace), RESOLVED=str(self.resolved), LC_ALL="C")

    @staticmethod
    def stub(path, text):
        path.write_text(text)
        path.chmod(0o755)

    def fragment(self, name, content):
        (self.config / name).write_text(content)

    def verify(self, content, **env):
        self.resolved.write_text(content)
        self.trace.unlink(missing_ok=True)
        (self.work / ".config").unlink(missing_ok=True)
        return subprocess.run(["sh", MKCONFIG, self.recipe, "ARCH=x86", "HOSTCC=cc"],
                              cwd=self.work, env=dict(self.env, **env),
                              capture_output=True, text=True, timeout=10)

    def steps(self):
        return [json.loads(line) for line in self.trace.read_text().splitlines()]

    def test_resolved_values_and_arguments(self):
        self.fragment("10-base.config", 'CONFIG_MODULE=m\nCONFIG_EMPTY=n\n'
                     'CONFIG_STRING="with spaces = more"\nCONFIG_ZERO=0\n')
        self.fragment("20-next.config", "# CONFIG_ABSENT is not set\nCONFIG_PRESENT=y\n")
        r = self.verify('CONFIG_MODULE=y\nCONFIG_EMPTY=\nCONFIG_STRING="with spaces = more"\n'
                        'CONFIG_ZERO=0\n# CONFIG_ABSENT is not set\nCONFIG_PRESENT=y\n')
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, "", ""))
        self.assertEqual(self.steps(), [
            ["make", "ARCH=x86", "HOSTCC=cc", "x86_64_defconfig"],
            ["merge", "-m", ".config", str(self.config / "10-base.config"),
             str(self.config / "20-next.config")],
            ["make", "ARCH=x86", "HOSTCC=cc", "olddefconfig"],
        ])

    def test_mismatches_are_reported_in_fragment_order(self):
        self.fragment("10-first.config", "CONFIG_NUM=03\nCONFIG_NEEDS=y\n"
                     "# CONFIG_DISABLED is not set\nCONFIG_OVERRIDDEN=y\n")
        self.fragment("20-next.config", "CONFIG_OVERRIDDEN=m\nCONFIG_DUP=y\n")
        r = self.verify("CONFIG_NUM=3\nCONFIG_DISABLED=y\nCONFIG_OVERRIDDEN=m\n"
                        "CONFIG_DUP=y\nCONFIG_DUP=y\n")
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stdout, "")
        self.assertEqual(r.stderr,
                         "kernel config: CONFIG_NUM wanted 03, got 3 (10-first.config)\n"
                         "kernel config: CONFIG_NEEDS wanted y, got n (10-first.config)\n"
                         "kernel config: CONFIG_DISABLED wanted n, got y (10-first.config)\n"
                         "kernel config: CONFIG_OVERRIDDEN wanted y, got m (10-first.config)\n"
                         "kernel config: CONFIG_DUP wanted y, got y\ny (20-next.config)\n")

    def test_ignored_options_are_exact_and_optional(self):
        self.fragment("10-base.config", "CONFIG_ABSENT=y\nCONFIG_EXTRA=y\n")
        ignored = self.config / "ignored"
        r = self.verify("")
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stderr.count("kernel config:"), 2)
        ignored.write_text("CONFIG_ABSENT\nCONFIG_EXTRA \n")
        r = self.verify("")
        self.assertEqual((r.returncode, r.stderr),
                         (1, "kernel config: CONFIG_EXTRA wanted y, got n (10-base.config)\n"))
        ignored.write_text("CONFIG_ABSENT\nCONFIG_EXTRA\n")
        r = self.verify("")
        self.assertEqual((r.returncode, r.stderr), (0, ""))

    def test_empty_and_duplicate_values_match_the_previous_reader(self):
        self.fragment("10-base.config", "CONFIG_YES=y\nCONFIG_EMPTY=n\nCONFIG_MISSING=n\n")
        r = self.verify("CONFIG_YES=y\nCONFIG_YES=\nCONFIG_EMPTY=\nCONFIG_EMPTY=\n")
        self.assertEqual((r.returncode, r.stderr), (0, ""))

    def test_missing_generated_config_fails(self):
        self.fragment("10-base.config", "CONFIG_REQUIRED=y\n")
        r = self.verify("", MISSING_CONFIG="1")
        self.assertNotEqual(r.returncode, 0)
        self.assertFalse((self.work / ".config").exists())

    def test_unterminated_final_request_is_not_skipped(self):
        self.fragment("10-base.config", "CONFIG_PRESENT=y\nCONFIG_REQUIRED=y")
        r = self.verify("CONFIG_PRESENT=y\n")
        self.assertEqual((r.returncode, r.stderr),
                         (1, "kernel config: CONFIG_REQUIRED wanted y, got n (10-base.config)\n"))

    @unittest.skipIf(os.geteuid() == 0, "permissions fixture needs an unprivileged process")
    def test_unreadable_config_or_ignore_never_masks_a_mismatch(self):
        self.fragment("10-base.config", "CONFIG_REQUIRED=y\n")
        r = self.verify("", UNREADABLE_CONFIG="1")
        self.assertNotEqual(r.returncode, 0)
        ignored = self.config / "ignored"
        ignored.write_text("CONFIG_REQUIRED\n")
        ignored.chmod(0)
        r = self.verify("")
        self.assertEqual((r.returncode, r.stderr),
                         (1, "kernel config: CONFIG_REQUIRED wanted y, got n (10-base.config)\n"))

    def test_failed_config_generation_keeps_the_original_status(self):
        self.fragment("10-base.config", "CONFIG_REQUIRED=y\n")
        for step, status, calls in (("x86_64_defconfig", 7, 1), ("merge", 9, 2),
                                    ("olddefconfig", 7, 3)):
            with self.subTest(step=step):
                r = self.verify("CONFIG_REQUIRED=m\n", FAIL_STEP=step)
                self.assertEqual(r.returncode, status, r.stderr)
                self.assertEqual(len(self.steps()), calls)


if __name__ == "__main__":
    unittest.main()
