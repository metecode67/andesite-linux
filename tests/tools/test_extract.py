"""Check that ZIP extraction keeps writes and symbolic links in the build directory."""
import os
from pathlib import Path
import stat
import sys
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


if __name__ == "__main__":
    unittest.main()
