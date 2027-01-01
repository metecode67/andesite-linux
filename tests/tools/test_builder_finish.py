"""Exercise post-build license copying and strip command generation."""
import errno
import io
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


class LicenseCopy(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-licenses.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.work = self.root / "work"
        self.src = self.work / "src" / "source-1.0"
        self.src.mkdir(parents=True)
        self.pkg = self.root / "pkg"
        self.pkg.mkdir()
        self.builder = a.Builder.__new__(a.Builder)
        self.builder.w = self.work
        self.builder.srcdir = "source-1.0"
        self.builder.r = SimpleNamespace(name="demo")

    def write(self, name, content):
        path = self.src / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        return path

    def test_copies_only_top_level_license_files_with_safe_size_and_type(self):
        for name, content in (
            ("COPYING", b"license text\n"),
            ("LICENSE.md", b"mit text\n"),
            ("COPYRIGHT", b"copyright text\n"),
            ("NOTICE", b"notice text\n"),
            ("license.txt", b"lowercase license\n"),
        ):
            self.write(name, content)
        outside = self.root / "outside"
        outside.write_bytes(b"linked license\n")
        (self.src / "LICENSE.link").symlink_to(outside)
        self.write("COPYING.py", b"import sys\n")
        self.write("LICENSE.c", b"int x;\n")
        self.write("NOTICE.sh", b"echo hi\n")
        self.write("COPYING.big", b"x" * 300000)
        self.write("README", b"not a license\n")
        self.write("nested/COPYING", b"nested license\n")

        a.Builder.licenses(self.builder, self.pkg)

        dest = self.pkg / "usr/share/licenses/demo"
        got = sorted(p.name for p in dest.iterdir())
        self.assertEqual(got, ["COPYING", "COPYRIGHT", "LICENSE.md", "NOTICE", "license.txt"])
        for name in got:
            path = dest / name
            self.assertEqual(path.read_bytes(), (self.src / name).read_bytes())
            self.assertEqual(path.stat().st_mode & 0o777, 0o644)
        self.assertFalse((self.pkg / "usr/share/licenses/demo/README").exists())

    def test_existing_license_directory_or_flat_source_is_left_alone(self):
        self.write("COPYING", b"source license\n")
        dest = self.pkg / "usr/share/licenses/demo"
        dest.mkdir(parents=True)
        (dest / "existing").write_text("keep")
        a.Builder.licenses(self.builder, self.pkg)
        self.assertEqual(sorted(p.name for p in dest.iterdir()), ["existing"])

        # A source directory of "." is used for local-only recipes/metapackages;
        # the method must not try to copy licenses from the build root itself.
        self.builder.srcdir = "."
        other = self.root / "other"
        other.mkdir()
        a.Builder.licenses(self.builder, other)
        self.assertFalse((other / "usr/share/licenses/demo").exists())


class PackageTidy(unittest.TestCase):
    def test_removes_only_unshipped_files_without_checking_unrelated_paths(self):
        with tempfile.TemporaryDirectory(prefix="andesite-tidy.") as tmp:
            tree = Path(tmp)
            remove = ("usr/lib/libdiscard.la", "usr/lib/charset.alias", "usr/share/info/dir",
                      "usr/share/doc/.packlist", "usr/lib/perllocal.pod")
            keep = ("usr/include/usr.h", "usr/bin/tool", "usr/share/doc/dir", "usr/share/doc/charset.alias",
                    "usr/share/info/dir.txt", "usr/lib/charset.alias.save", "usr/lib/libkeep.la.txt",
                    "usr/share/doc/not.packlist", "usr/lib/perllocal.pod.txt")
            for rel in (*remove, *keep):
                path = tree / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(rel)
            (tree / "usr/lib/link.la").symlink_to("absent")
            (tree / "usr/lib/keep-link").symlink_to("absent")
            (tree / "usr/lib/dir.la").mkdir()
            builder = a.Builder.__new__(a.Builder)
            builder.r = SimpleNamespace(name="fixture")
            builder.log = lambda _message: None
            checked = []
            relative = Path.relative_to

            def track_relative(path, *args, **kwargs):
                checked.append(path.name)
                return relative(path, *args, **kwargs)

            with mock.patch.object(Path, "relative_to", track_relative):
                builder.tidy("fixture", tree)

            for rel in remove:
                self.assertFalse((tree / rel).exists(), rel)
            for rel in keep:
                self.assertEqual((tree / rel).read_text(), rel)
            self.assertFalse((tree / "usr/lib/link.la").is_symlink())
            self.assertEqual((tree / "usr/lib/keep-link").readlink(), Path("absent"))
            self.assertTrue((tree / "usr/lib/dir.la").is_dir())
            self.assertCountEqual(checked, ["dir", "charset.alias", "dir", "charset.alias"])


class PackageScan(unittest.TestCase):
    def test_regular_file_stat_is_reused_without_following_links(self):
        with tempfile.TemporaryDirectory(prefix="andesite-scan.") as tmp:
            tree = Path(tmp)
            archive = tree / "a.a"
            archive.write_bytes(b"!<arch>\n")
            os.link(archive, tree / "b.a")
            (tree / "c.a").symlink_to("a.a")
            (tree / "d.a").symlink_to("missing")
            os.mkfifo(tree / "e.a")
            (tree / "f").write_text("not ELF")
            (tree / "g").mkdir()
            other = tree / "h.a"
            other.write_bytes(b"!<arch>\n")
            self.assertTrue(archive.samefile(tree / "b.a"))
            self.assertFalse(archive.samefile(other))
            builder = a.Builder.__new__(a.Builder)
            seen, follow = [], []
            lstat, stat = os.lstat, os.stat
            watched = {p for p in tree.iterdir() if p.name != "g"}

            def note(path, follows):
                if isinstance(path, (str, Path)) and Path(path) in watched:
                    (follow if follows else seen).append(Path(path).name)

            def track_lstat(path, *args, **kwargs):
                note(path, False)
                return lstat(path, *args, **kwargs)

            def track_stat(path, *args, **kwargs):
                note(path, kwargs.get("follow_symlinks", True))
                return stat(path, *args, **kwargs)

            with mock.patch.object(os, "lstat", track_lstat), \
                    mock.patch.object(os, "stat", track_stat):
                entries = builder.scan("fixture", tree)
            self.assertEqual([(n, p, i["type"]) for n, p, i in entries],
                             [("fixture", archive, "ar"), ("fixture", other, "ar")])
            self.assertCountEqual(seen, [p.name for p in watched])
            self.assertEqual(follow, [])

    def test_scan_keeps_host_path_error_policy(self):
        with tempfile.TemporaryDirectory(prefix="andesite-scan-error.") as tmp:
            tree = Path(tmp)
            file = tree / "vanished"
            file.touch()
            builder = a.Builder.__new__(a.Builder)
            real_lstat, real_stat = os.lstat, os.stat
            errors = [FileNotFoundError(errno.ENOENT, "missing"),
                      NotADirectoryError(errno.ENOTDIR, "not a directory"),
                      OSError(errno.EBADF, "bad descriptor"),
                      OSError(errno.ELOOP, "symlink loop"),
                      PermissionError(errno.EACCES, "denied"),
                      OSError(errno.EIO, "I/O error"),
                      ValueError("path cannot be encoded")]
            for error in errors:
                with self.subTest(error=error):
                    def fail_lstat(path, *args, **kwargs):
                        if path in (file, str(file)):
                            raise error
                        return real_lstat(path, *args, **kwargs)

                    def fail_stat(path, *args, **kwargs):
                        if path in (file, str(file)):
                            raise error
                        return real_stat(path, *args, **kwargs)

                    with mock.patch.object(os, "lstat", fail_lstat), \
                            mock.patch.object(os, "stat", fail_stat):
                        # Determine how this host's public pathlib predicates
                        # treat the same error, rather than assuming a version.
                        try:
                            self.assertFalse(file.is_symlink() or file.is_file())
                        except OSError as expected:
                            with self.assertRaises(OSError) as got:
                                builder.scan("fixture", tree)
                            self.assertEqual(got.exception.errno, expected.errno)
                        else:
                            self.assertEqual(builder.scan("fixture", tree), [])

    def test_file_removed_after_listing_is_skipped(self):
        with tempfile.TemporaryDirectory(prefix="andesite-scan-vanished.") as tmp:
            tree = Path(tmp)
            gone = tree / "gone.a"
            gone.write_bytes(b"!<arch>\n")
            walk = os.walk

            def disappearing_walk(*args, **kwargs):
                for path, dirs, files in walk(*args, **kwargs):
                    if "gone.a" in files:
                        gone.unlink()
                    yield path, dirs, files

            builder = a.Builder.__new__(a.Builder)
            with mock.patch.object(a.os, "walk", disappearing_walk):
                self.assertEqual(builder.scan("fixture", tree), [])
            self.assertFalse(gone.exists())


@unittest.skipUnless(shutil.which("cc"), "needs a host C compiler")
class StripCommands(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-strip.")
        cls.root = Path(cls.tmp.name)
        cls.pkg = cls.root / "pkg"
        cls.meta = cls.root / "meta"
        cls.pkg.mkdir()
        cls.meta.mkdir()
        source = cls.root / "fixture.c"
        source.write_text("int fixture(void) { return 7; }\n")
        cls.rel = cls.pkg / "usr/lib/fixture.o"
        cls.rel.parent.mkdir(parents=True)
        subprocess.run(["cc", "-c", "-o", str(cls.rel), str(source)], check=True, timeout=30)
        cls.shared = cls.pkg / "usr/lib/libfixture.so.1"
        subprocess.run(["cc", "-shared", "-fPIC", "-Wl,-soname,libfixture.so.1",
                        "-o", str(cls.shared), str(source)], check=True, timeout=30)
        cls.exe = cls.pkg / "usr/bin/demo"
        cls.exe.parent.mkdir(parents=True)
        cls.source = cls.root / "main.c"
        cls.source.write_text("int main(void) { return 0; }\n")
        subprocess.run(["cc", "-o", str(cls.exe), str(cls.source)], check=True, timeout=30)
        cls.spaced = cls.pkg / "usr/bin/my app"
        shutil.copy2(cls.exe, cls.spaced)
        cls.archive = cls.pkg / "usr/share/doc/libfixture.a"
        cls.archive.parent.mkdir(parents=True)
        cls.archive.write_bytes(b"!<arch>\n")
        cls.other = cls.pkg / "usr/lib/fixture-other"
        cls.other.parent.mkdir(parents=True, exist_ok=True)
        cls.other.write_bytes(b"\x7fELF\x01\x01" + b"\0" * 58)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def builder(self):
        b = a.Builder.__new__(a.Builder)
        b.w = self.root
        b.verbose = False
        b.logf = io.StringIO()
        b.calls = []
        b.run = lambda command: b.calls.append(command) or 0
        return b

    def strip_paths(self, builder, paths):
        # Use the real scanned entries consumed by finish(), in the fixture's
        # original order so the exact script assertion still tests ordering.
        entries = {entry[1]: entry for entry in builder.scan("demo", self.pkg)}
        self.assertEqual(set(entries), {self.exe, self.shared, self.rel, self.other,
                                        self.spaced, self.archive})
        builder.strip([entries[p] for p in paths])

    def test_strip_selects_modes_and_quotes_build_paths(self):
        b = self.builder()
        self.strip_paths(b, [self.exe, self.shared, self.rel, self.other, self.spaced, self.archive])

        expected = [
            ("--strip-all", "/build/pkg/usr/bin/demo"),
            ("--strip-all", "/build/pkg/usr/bin/my app"),
            ("--strip-unneeded", "/build/pkg/usr/lib/libfixture.so.1"),
            ("--strip-debug", "/build/pkg/usr/lib/fixture.o"),
            ("--strip-debug", "/build/pkg/usr/share/doc/libfixture.a"),
        ]
        lines = (self.meta / "strip.sh").read_text().splitlines()
        self.assertEqual(lines, [
            f'strip -D -p {mode} {shlex.quote(path)} || echo "warning: strip failed on "{shlex.quote(path)}'
            for mode, path in expected
        ])
        self.assertEqual(b.calls, [["bash", "/build/meta/strip.sh"]])
        self.assertEqual(b.logf.getvalue(), "==> stripping 5 files\n")
        self.assertNotIn("fixture-other", (self.meta / "strip.sh").read_text())

    def test_no_strip_commands_for_only_unsupported_elf(self):
        script = self.meta / "strip.sh"
        script.unlink(missing_ok=True)
        b = self.builder()
        self.strip_paths(b, [self.other])
        self.assertFalse(script.exists())
        self.assertEqual(b.calls, [])
        self.assertEqual(b.logf.getvalue(), "")


if __name__ == "__main__":
    unittest.main()
