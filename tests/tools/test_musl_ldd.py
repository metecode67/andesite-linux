"""Exercise the musl ldd wrapper's loader selection and CLI status."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SOURCE = TOP / "packages/musl/ldd"

LOADER = """#!/bin/sh
name=${0##*/}
line="${name} $*"
printf '%s\\n' "$line" >>"$LDD_LOG"
if [ "${LDD_FAIL_LOADER-}" = "$name" ]; then
    echo "ldd stub: $name failed" >&2
    exit 7
fi
printf '%s\\n' "$line"
"""

LOADERS = (
    "lib/ld-musl-x86_64.so.1",
    "lib64/ld-linux-x86-64.so.2",
    "lib/ld-linux.so.2",
)


class MuslLdd(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="musl-ldd.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.log = self.root / "loader.log"
        self.script = self.root / "ldd"

        text = SOURCE.read_text()
        replacements = {
            "/lib/ld-mus*.so.1": str(self.root / "lib/ld-mus*.so.1"),
            "/lib64/ld-linux-x86-64.so.2": str(self.root / "lib64/ld-linux-x86-64.so.2"),
            "/lib/ld-linux.so.2": str(self.root / "lib/ld-linux.so.2"),
        }
        for old, new in replacements.items():
            self.assertIn(old, text)
            text = text.replace(old, new)
        self.script.write_text(text)
        self.script.chmod(0o755)

        for relative in LOADERS:
            loader = self.root / relative
            loader.parent.mkdir(parents=True, exist_ok=True)
            loader.write_text(LOADER)
            loader.chmod(0o755)

    def make_elf(self, name, ei_class=2, glibc=None):
        path = self.root / name
        data = b"\x7fELF" + bytes([ei_class]) + b"\x01\x01\x01" + b"\x00" * 57
        if glibc is not None:
            data += b"\x00GLIBC_" + glibc.encode() + b"\x00"
        path.write_bytes(data)
        return path

    def run_ldd(self, *args, env=None, cwd=None):
        environment = dict(os.environ, LDD_LOG=str(self.log))
        environment.update(env or {})
        return subprocess.run([str(self.script), *map(str, args)], cwd=cwd or self.root,
                              env=environment, text=True, capture_output=True, timeout=10)

    def log_lines(self):
        return self.log.read_text().splitlines() if self.log.exists() else []

    def test_usage_without_arguments(self):
        result = self.run_ldd()
        self.assertEqual(result.returncode, 1)
        self.assertIn("usage: ldd FILE...", result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertEqual(self.log_lines(), [])

    def test_musl_program_uses_musl_loader(self):
        program = self.make_elf("program", ei_class=2)
        result = self.run_ldd(program)
        expected = f"ld-musl-x86_64.so.1 --list {program}"
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [expected])
        self.assertEqual(self.log_lines(), [expected])

    def test_musl_program_with_relative_path(self):
        program = self.make_elf("program", ei_class=2)
        result = self.run_ldd("program")
        expected = "ld-musl-x86_64.so.1 --list ./program"
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [expected])
        self.assertEqual(self.log_lines(), [expected])

    def test_glibc_64_bit_program_uses_64_bit_loader(self):
        program = self.make_elf("program", ei_class=2, glibc="2.34")
        result = self.run_ldd(program)
        expected = f"ld-linux-x86-64.so.2 --list {program}"
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [expected])
        self.assertEqual(self.log_lines(), [expected])

    def test_glibc_32_bit_program_uses_32_bit_loader(self):
        program = self.make_elf("program", ei_class=1, glibc="2.0")
        result = self.run_ldd(program)
        expected = f"ld-linux.so.2 --list {program}"
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [expected])
        self.assertEqual(self.log_lines(), [expected])

    def test_multiple_operands_print_headers_and_use_each_loader(self):
        musl = self.make_elf("musl-program", ei_class=2)
        glibc64 = self.make_elf("glibc64-program", ei_class=2, glibc="2.34")
        glibc32 = self.make_elf("glibc32-program", ei_class=1, glibc="2.0")
        result = self.run_ldd(musl, glibc64, glibc32)
        calls = [
            f"ld-musl-x86_64.so.1 --list {musl}",
            f"ld-linux-x86-64.so.2 --list {glibc64}",
            f"ld-linux.so.2 --list {glibc32}",
        ]
        expected = []
        for path, call in zip((musl, glibc64, glibc32), calls):
            expected.extend([f"{path}:", call])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), expected)
        self.assertEqual(self.log_lines(), calls)

    def test_missing_file_fails_without_loading(self):
        missing = self.root / "missing"
        result = self.run_ldd(missing)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, "")
        self.assertIn(f"ldd: {missing}: no such file", result.stderr)
        self.assertEqual(self.log_lines(), [])

    def test_missing_operand_does_not_stop_later_operands(self):
        missing = self.root / "missing"
        program = self.make_elf("program", ei_class=2)
        result = self.run_ldd(missing, program)
        call = f"ld-musl-x86_64.so.1 --list {program}"
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout.splitlines(), [f"{missing}:", f"{program}:", call])
        self.assertIn(f"ldd: {missing}: no such file", result.stderr)
        self.assertEqual(self.log_lines(), [call])

    def test_missing_glibc_loaders_report_hint_and_fail(self):
        for relative, klass in (("lib64/ld-linux-x86-64.so.2", 2), ("lib/ld-linux.so.2", 1)):
            with self.subTest(loader=relative):
                (self.root / relative).unlink()
                program = self.make_elf(f"glibc-{klass}", ei_class=klass, glibc="2.0")
                result = self.run_ldd(program)
                self.assertEqual(result.returncode, 1)
                self.assertEqual(result.stdout, "")
                self.assertIn("is for glibc, which is not installed (quarry install debian-runtime)", result.stderr)
                self.assertEqual(self.log_lines(), [])

    def test_missing_musl_loader_fails(self):
        (self.root / "lib/ld-musl-x86_64.so.1").unlink()
        program = self.make_elf("program", ei_class=2)
        result = self.run_ldd(program)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.log_lines(), [])

    def test_loader_failure_returns_nonzero(self):
        musl = self.make_elf("musl-program", ei_class=2)
        result = self.run_ldd(musl, env={"LDD_FAIL_LOADER": "ld-musl-x86_64.so.1"})
        self.assertEqual(result.returncode, 1)
        self.assertIn("ldd stub: ld-musl-x86_64.so.1 failed", result.stderr)
        self.assertEqual(self.log_lines(), [f"ld-musl-x86_64.so.1 --list {musl}"])

        glibc = self.make_elf("glibc-program", ei_class=2, glibc="2.34")
        result = self.run_ldd(glibc, env={"LDD_FAIL_LOADER": "ld-linux-x86-64.so.2"})
        self.assertEqual(result.returncode, 1)
        self.assertIn("ldd stub: ld-linux-x86-64.so.2 failed", result.stderr)
        self.assertEqual(self.log_lines(), [
            f"ld-musl-x86_64.so.1 --list {musl}",
            f"ld-linux-x86-64.so.2 --list {glibc}",
        ])


if __name__ == "__main__":
    unittest.main()
