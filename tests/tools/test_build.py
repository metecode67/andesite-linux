"""Build tool checks that work in an ordinary checkout, without mounts or root."""
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


class Overlay(unittest.TestCase):
    def test_writable_layer_can_be_separate(self):
        opts = a.overlay_options(["aaa", "bbb", "/other drive/seed"], Path("/ram disk/pkg"))
        self.assertEqual(opts, "lowerdir=aaa:bbb:/other drive/seed,upperdir=/ram disk/pkg/upper,workdir=/ram disk/pkg/ovl")

    def test_reject_ambiguous_and_oversize_mount_options(self):
        for path in ("x,y", "x:y", "x\\y", "ü" * (os.sysconf("SC_PAGE_SIZE") // 2)):
            with self.subTest(path=path[:5]), self.assertRaises(a.Error):
                a.overlay_options([path], Path("/tmp"))

    def test_cleanup_after_failure_and_keep(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            overlay = base / "writable"
            overlay.mkdir()
            recipe = SimpleNamespace(name="demo", subpackages=[], fullversion="1-1", hash="a" * 64, is_meta=False)
            with mock.patch.multiple(a, **{k: base / k for k in ("SOURCES", "WORK", "REPO", "LOGS", "LAYERS", "LOCKS")}), \
                    mock.patch.dict(os.environ, ANDESITE_OVERLAY_WORK=str(overlay)), mock.patch.object(a, "say"):
                for keep in (False, True):
                    b = a.Builder(recipe, keep=keep)
                    with mock.patch.object(b, "prepare_sources", side_effect=a.Error("failed")):
                        with self.assertRaisesRegex(a.Error, "failed"):
                            b.build()
                    self.assertEqual(b.writable.parent, overlay)
                    self.assertEqual(b.writable.exists(), keep)
                    self.assertEqual(b.w.exists(), keep)
