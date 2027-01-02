"""Exercise the musl getconf utility's -a listing against its fixed limits."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SOURCE = TOP / "packages/musl/getconf.c"
FIXED = (
    "CHAR_BIT", "CHAR_MAX", "CHAR_MIN", "INT_MAX", "INT_MIN", "LONG_BIT",
    "LONG_MAX", "LONG_MIN", "SCHAR_MAX", "SCHAR_MIN", "SHRT_MAX", "SHRT_MIN",
    "SSIZE_MAX", "UCHAR_MAX", "UINT_MAX", "USHRT_MAX", "WORD_BIT",
    "NL_ARGMAX", "NL_LANGMAX", "NL_MSGMAX", "NL_SETMAX", "NL_TEXTMAX", "NZERO",
    "TMP_MAX", "_POSIX_PATH_MAX", "_POSIX_NAME_MAX", "_POSIX_ARG_MAX",
    "_POSIX_OPEN_MAX", "_POSIX_PIPE_BUF", "_POSIX2_LINE_MAX",
)


class MuslGetconf(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="musl-getconf.")
        cls.addClassCleanup(tmp.cleanup)
        cls.exe = Path(tmp.name) / "getconf"
        cc = os.environ.get("CC", "cc")
        command = [cc, "-std=c11", "-D_GNU_SOURCE", "-O2", str(SOURCE)]
        result = subprocess.run(command + ["-o", str(cls.exe)], capture_output=True, text=True, timeout=30)
        if result.returncode:
            # Host glibc headers omit two confstr ids that musl defines; they
            # only affect unrelated string entries in the -a listing.
            compat = ["-D_CS_POSIX_V7_THREADS_CFLAGS=0", "-D_CS_POSIX_V7_THREADS_LDFLAGS=0"]
            result = subprocess.run(command + compat + ["-o", str(cls.exe)],
                                    capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(result.stderr)

    def run_getconf(self, *args):
        return subprocess.run([str(self.exe), *args], capture_output=True, text=True, timeout=10)

    @staticmethod
    def entries(output):
        result = {}
        for line in output.splitlines():
            parts = line.split(None, 1)
            if parts:
                result[parts[0]] = parts[1].strip() if len(parts) > 1 else ""
        return result

    def test_all_includes_fixed_limits_and_keeps_other_tables(self):
        result = self.run_getconf("-a", "/")
        self.assertEqual(result.returncode, 0, result.stderr)
        entries = self.entries(result.stdout)
        for name in FIXED + ("ULONG_MAX",):
            with self.subTest(name=name):
                self.assertIn(name, entries)
                self.assertEqual(sum(1 for line in result.stdout.splitlines()
                                     if line.split(None, 1)[:1] == [name]), 1)
                direct = self.run_getconf(name)
                self.assertEqual(direct.returncode, 0, direct.stderr)
                self.assertEqual(entries[name], direct.stdout.strip())
        # The existing sysconf, confstr and pathconf tables stay in the listing.
        for name in ("ARG_MAX", "PAGESIZE", "PATH", "PATH_MAX"):
            with self.subTest(name=name):
                self.assertIn(name, entries)

    def test_fixed_values(self):
        self.assertEqual(self.run_getconf("CHAR_BIT").stdout.strip(), "8")
        self.assertEqual(self.run_getconf("INT_MAX").stdout.strip(), "2147483647")
        self.assertEqual(self.run_getconf("LONG_BIT").stdout.strip(), "64")
        self.assertTrue(self.run_getconf("_POSIX_PATH_MAX").stdout.strip().isdigit())


if __name__ == "__main__":
    unittest.main()
