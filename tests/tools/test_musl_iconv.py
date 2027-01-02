"""Exercise the musl iconv CLI's option exit status and output-file handling."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SOURCE = TOP / "packages/musl/iconv.c"


class MuslIconv(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="musl-iconv.")
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        cls.exe = cls.root / "iconv"
        cc = os.environ.get("CC", "cc")
        result = subprocess.run(
            [cc, "-std=c11", "-D_GNU_SOURCE", "-O2", str(SOURCE), "-o", str(cls.exe)],
            capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(result.stderr)

    def run_iconv(self, args, data=None):
        return subprocess.run([str(self.exe), *args], input=data, capture_output=True, timeout=10)

    def test_skip_invalid_input_returns_success(self):
        result = self.run_iconv(["-c", "-f", "UTF-8", "-t", "UTF-8"], b"a\xffb")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"ab")
        self.assertEqual(result.stderr, b"")

    def test_missing_input_does_not_create_or_change_output(self):
        missing = self.root / "missing"
        created = self.root / "new-output"
        result = self.run_iconv(["-f", "UTF-8", "-t", "UTF-8", "-o", str(created), str(missing)])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"missing", result.stderr)
        self.assertFalse(created.exists())

        saved = self.root / "saved"
        saved.write_bytes(b"old\n")
        result = self.run_iconv(["-f", "UTF-8", "-t", "UTF-8", "-o", str(saved), str(missing)])
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(saved.read_bytes(), b"old\n")

    def test_valid_output_paths_work(self):
        source = self.root / "input"
        source.write_bytes("naïve\n".encode())
        expected = b"na\xefve\n"

        out = self.root / "out"
        result = self.run_iconv(["-f", "UTF-8", "-t", "ISO-8859-1", "-o", str(out), str(source)])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(out.read_bytes(), expected)

        link = self.root / "dangling"
        target = self.root / "target"
        link.symlink_to(target.name)
        result = self.run_iconv(["-f", "UTF-8", "-t", "ISO-8859-1", "-o", str(link), str(source)])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(link.is_symlink())
        self.assertEqual(target.read_bytes(), expected)


if __name__ == "__main__":
    unittest.main()
