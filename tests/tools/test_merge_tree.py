#!/usr/bin/env python3
"""Tests of merge_tree(), the merged-/usr step of package tidying."""
import os
from pathlib import Path
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


class MergeTree(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-merge-tree.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.case = 0

    def merge(self, pair, links, existing=()):
        self.case += 1
        root = self.root / str(self.case)
        link, real = pair
        src, dst = root / link, root / real
        src.mkdir(parents=True)
        dst.mkdir(parents=True, exist_ok=True)
        for path, data in existing:
            p = dst / path
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
        for path, target in links:
            p = src / path
            p.parent.mkdir(parents=True, exist_ok=True)
            p.symlink_to(target)
        a.merge_tree(src, dst)
        self.assertFalse(src.exists())
        return dst

    def test_relative_self_links_are_dropped(self):
        for pair in (("sbin", "usr/bin"), ("usr/sbin", "usr/bin")):
            for target in ("foo", "../bin/foo", "./../bin/foo"):
                with self.subTest(pair=pair, target=target):
                    dst = self.merge(pair, [("foo", target)], existing=[("foo", b"original")])
                    self.assertFalse((dst / "foo").is_symlink())
                    self.assertEqual((dst / "foo").read_bytes(), b"original")
                    dst = self.merge(pair, [("foo", target)])
                    self.assertFalse(os.path.lexists(dst / "foo"))

    def test_absolute_self_links_inside_the_tree_are_dropped(self):
        for pair in (("sbin", "usr/bin"), ("usr/sbin", "usr/bin")):
            with self.subTest(pair=pair):
                dst = self.merge(pair, [("foo", "/usr/bin/foo")], existing=[("foo", b"original")])
                self.assertFalse((dst / "foo").is_symlink())
                self.assertEqual((dst / "foo").read_bytes(), b"original")

    def test_links_to_other_targets_are_kept(self):
        for pair in (("sbin", "usr/bin"), ("usr/sbin", "usr/bin")):
            with self.subTest(pair=pair, target="relative"):
                dst = self.merge(pair, [("foo", "../libexec/foo")], existing=[("foo", b"old")])
                self.assertTrue((dst / "foo").is_symlink())
                self.assertEqual(os.readlink(dst / "foo"), "../libexec/foo")
            with self.subTest(pair=pair, target="absolute"):
                dst = self.merge(pair, [("bar", "/usr/libexec/bar")], existing=[("bar", b"old")])
                self.assertTrue((dst / "bar").is_symlink())
                self.assertEqual(os.readlink(dst / "bar"), "/usr/libexec/bar")

    def test_nested_directories_merge(self):
        root = self.root / "nested"
        src, dst = root / "sbin", root / "usr/bin"
        (src / "sub").mkdir(parents=True)
        (src / "sub/plain").write_bytes(b"kept")
        (src / "sub/self").symlink_to("../../bin/sub/self")
        (dst / "sub").mkdir(parents=True)
        a.merge_tree(src, dst)
        self.assertEqual((dst / "sub/plain").read_bytes(), b"kept")
        self.assertFalse(os.path.lexists(dst / "sub/self"))


if __name__ == "__main__":
    unittest.main()
