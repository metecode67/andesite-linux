"""Reject source archives whose ZIP symlinks escape the build directory."""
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
    def test_zip_symlink_cannot_escape_destination(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            archive = root / "source.zip"
            dest = root / "dest"
            dest.mkdir()
            info = zipfile.ZipInfo("link")
            info.create_system = 3
            info.external_attr = (stat.S_IFLNK | 0o777) << 16
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr(info, "../../outside")

            with self.assertRaisesRegex(a.Error, "unsafe path"):
                a.extract(archive, dest)
            self.assertFalse((root / "outside").exists())


if __name__ == "__main__":
    unittest.main()
