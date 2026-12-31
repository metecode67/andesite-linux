"""Check that archive extraction keeps writes and symbolic links in the build directory."""
import io
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


class ArchiveExtraction(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.archive = self.root / "source.zip"
        self.dest = self.root / "dest"
        self.dest.mkdir()

    def write_link(self, z, name, target):
        info = zipfile.ZipInfo(name)
        info.create_system = 3
        info.external_attr = (stat.S_IFLNK | 0o777) << 16
        z.writestr(info, target)

    def test_zip_member_cannot_follow_existing_directory_symlink(self):
        outside = self.root / "other-source"
        outside.mkdir()
        (self.dest / "alias").symlink_to(outside, target_is_directory=True)
        with zipfile.ZipFile(self.archive, "w") as z:
            z.writestr("alias/file.txt", "package data")

        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertEqual(list(outside.iterdir()), [])

    def test_zip_member_cannot_overwrite_existing_file_symlink(self):
        existing = self.root / "other-source.txt"
        existing.write_text("existing source")
        (self.dest / "alias").symlink_to(existing)
        with zipfile.ZipFile(self.archive, "w") as z:
            z.writestr("alias", "new source")

        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertEqual(existing.read_text(), "existing source")

    def test_zip_symlink_target_cannot_follow_existing_external_link(self):
        outside = self.root / "other-source"
        outside.mkdir()
        (self.dest / "alias").symlink_to(outside, target_is_directory=True)
        with zipfile.ZipFile(self.archive, "w") as z:
            self.write_link(z, "link", "alias/file.txt")

        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertFalse((self.dest / "link").is_symlink())

    def test_zip_rejects_ambiguous_parent_components(self):
        with zipfile.ZipFile(self.archive, "w") as z:
            z.writestr("project/../readme.txt", "package data")

        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertEqual(list(self.dest.iterdir()), [])

    def test_zip_extracts_regular_members_and_internal_symlinks(self):
        with zipfile.ZipFile(self.archive, "w") as z:
            self.write_link(z, "project/subdir/alias", "../readme.txt")
            z.writestr("project/readme.txt", "package data")

        self.assertTrue(a.extract(self.archive, self.dest))
        alias = self.dest / "project/subdir/alias"
        self.assertTrue(alias.is_symlink())
        self.assertEqual(os.readlink(alias), "../readme.txt")
        self.assertEqual(alias.read_text(), "package data")

    def test_zip_rechecks_forward_symlink_targets(self):
        with zipfile.ZipFile(self.archive, "w") as z:
            self.write_link(z, "project/subdir/alias", "../target/../readme.txt")
            self.write_link(z, "project/target", "..")

        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertFalse((self.root / "readme.txt").exists())

    def test_zip_symlink_cannot_escape_destination(self):
        with zipfile.ZipFile(self.archive, "w") as z:
            self.write_link(z, "link", "../../outside")

        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertFalse((self.root / "outside").exists())


class TarExtraction(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.archive = self.root / "source.tar.gz"
        self.dest = self.root / "dest"
        self.dest.mkdir()

    def add(self, tar, name, kind=tarfile.REGTYPE, data=b"", target=""):
        info = tarfile.TarInfo(name)
        info.type, info.mode = kind, 0o644 if kind == tarfile.REGTYPE else 0o755
        info.linkname = target
        if kind == tarfile.REGTYPE:
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        else:
            tar.addfile(info)

    def test_tar_extracts_regular_members_and_internal_links(self):
        with tarfile.open(self.archive, "w:gz") as tar:
            self.add(tar, "project", tarfile.DIRTYPE)
            self.add(tar, "project/readme.txt", data=b"package data\n")
            self.add(tar, "project/alias", tarfile.SYMTYPE, target="readme.txt")
            self.add(tar, "project/copy", tarfile.LNKTYPE, target="project/readme.txt")

        self.assertTrue(a.extract(self.archive, self.dest))
        readme = self.dest / "project/readme.txt"
        self.assertEqual(readme.read_text(), "package data\n")
        self.assertEqual((self.dest / "project/alias").read_text(), "package data\n")
        self.assertEqual((self.dest / "project/copy").read_text(), "package data\n")
        self.assertEqual(readme.stat().st_ino, (self.dest / "project/copy").stat().st_ino)

    def test_tar_member_cannot_escape_destination(self):
        for name in ("../outside.txt", "project/../../outside.txt", "/tmp/outside.txt"):
            with self.subTest(name=name):
                self.archive.unlink(missing_ok=True)
                with tarfile.open(self.archive, "w:gz") as tar:
                    self.add(tar, name, data=b"bad\n")
                with self.assertRaisesRegex(a.Error, "unsafe path"):
                    a.extract(self.archive, self.dest)
                self.assertEqual(list(self.dest.iterdir()), [])
                self.assertFalse((self.root / "outside.txt").exists())

    def test_tar_rejects_special_files(self):
        for kind in (tarfile.CHRTYPE, tarfile.BLKTYPE, tarfile.FIFOTYPE):
            with self.subTest(kind=kind):
                self.archive.unlink(missing_ok=True)
                with tarfile.open(self.archive, "w:gz") as tar:
                    self.add(tar, "project/node", kind)
                with self.assertRaisesRegex(a.Error, "unsupported member type"):
                    a.extract(self.archive, self.dest)
                self.assertEqual(list(self.dest.iterdir()), [])

    def test_tar_symlink_cannot_escape_destination(self):
        self.archive.unlink(missing_ok=True)
        with tarfile.open(self.archive, "w:gz") as tar:
            self.add(tar, "project/link", tarfile.SYMTYPE, target="../../outside")
        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertEqual(list(self.dest.iterdir()), [])

    def test_tar_absolute_source_symlink_is_preserved(self):
        # Some upstream archives link to helper scripts that live in the
        # build root, such as kmod's build-aux/compile.
        with tarfile.open(self.archive, "w:gz") as tar:
            self.add(tar, "project/build-aux", tarfile.DIRTYPE)
            self.add(tar, "project/build-aux/compile", tarfile.SYMTYPE, target="/usr/share/automake-1.17/compile")
        self.assertTrue(a.extract(self.archive, self.dest))
        self.assertEqual(os.readlink(self.dest / "project/build-aux/compile"), "/usr/share/automake-1.17/compile")

    def test_tar_hardlink_cannot_escape_destination(self):
        outside = self.root / "outside.txt"
        outside.write_text("outside\n")
        for target in ("../outside.txt", str(outside)):
            with self.subTest(target=target):
                self.archive.unlink(missing_ok=True)
                with tarfile.open(self.archive, "w:gz") as tar:
                    self.add(tar, "project/link", tarfile.LNKTYPE, target=target)
                with self.assertRaisesRegex(a.Error, "unsafe path"):
                    a.extract(self.archive, self.dest)
                self.assertEqual(list(self.dest.iterdir()), [])
                self.assertEqual(outside.read_text(), "outside\n")

    def test_tar_member_cannot_follow_archive_symlink(self):
        outside = self.root / "outside"
        outside.mkdir()
        with tarfile.open(self.archive, "w:gz") as tar:
            self.add(tar, "project/alias", tarfile.SYMTYPE, target=str(outside))
            self.add(tar, "project/alias/file.txt", data=b"bad\n")
        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertEqual(list(self.dest.iterdir()), [])
        self.assertEqual(list(outside.iterdir()), [])

    def test_tar_symlink_cannot_be_created_under_symlink(self):
        outside = self.root / "outside"
        outside.mkdir()
        with tarfile.open(self.archive, "w:gz") as tar:
            self.add(tar, "project/alias", tarfile.SYMTYPE, target=str(outside))
            self.add(tar, "project/alias/child", tarfile.SYMTYPE, target="/")
        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertEqual(list(outside.iterdir()), [])

    def test_tar_member_cannot_follow_existing_symlink(self):
        outside = self.root / "other-source"
        outside.mkdir()
        (self.dest / "alias").symlink_to(outside, target_is_directory=True)
        with tarfile.open(self.archive, "w:gz") as tar:
            self.add(tar, "alias/file.txt", data=b"package data\n")
        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertEqual(list(outside.iterdir()), [])

    def test_tar_rechecks_forward_link_targets(self):
        with tarfile.open(self.archive, "w:gz") as tar:
            self.add(tar, "top/a", tarfile.DIRTYPE)
            self.add(tar, "top/a/sub", tarfile.SYMTYPE, target="..")
            self.add(tar, "top/link", tarfile.SYMTYPE, target="a/sub/../../outside")
        with self.assertRaisesRegex(a.Error, "unsafe path"):
            a.extract(self.archive, self.dest)
        self.assertFalse((self.root / "outside").exists())
        self.assertFalse((self.dest / "top/link").is_symlink())

    def test_corrupt_tar_is_reported(self):
        self.archive.write_bytes(b"not a tar archive")
        with self.assertRaisesRegex(a.Error, "cannot unpack"):
            a.extract(self.archive, self.dest)

    @unittest.skipUnless(shutil.which("zstd"), "needs zstd")
    def test_zstd_tar_is_checked_before_extraction(self):
        raw = self.root / "raw.tar"
        with tarfile.open(raw, "w") as tar:
            self.add(tar, "project/file.txt", data=b"package data\n")
        subprocess.run(["zstd", "-q", "-o", str(self.archive), str(raw)], check=True)
        self.assertTrue(a.extract(self.archive, self.dest))
        self.assertEqual((self.dest / "project/file.txt").read_text(), "package data\n")

        bad = self.root / "bad.tar"
        with tarfile.open(bad, "w") as tar:
            self.add(tar, "project/node", tarfile.FIFOTYPE)
        bad_zst = self.root / "bad.tar.zst"
        subprocess.run(["zstd", "-q", "-o", str(bad_zst), str(bad)], check=True)
        bad_dest = self.root / "bad-dest"
        bad_dest.mkdir()
        with self.assertRaisesRegex(a.Error, "unsupported member type"):
            a.extract(bad_zst, bad_dest)
        self.assertEqual(list(bad_dest.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
