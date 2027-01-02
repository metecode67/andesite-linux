#!/usr/bin/env python3
"""The GRUB theme pixmap generator runs directly and validates its output path."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SCRIPT = TOP / "image/make-theme-pixmaps.py"


class GrubThemePixmaps(unittest.TestCase):
    def run_script(self, *args, env=None, direct=False):
        cmd = [str(SCRIPT), *args] if direct else [sys.executable, "-B", str(SCRIPT), *args]
        return subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=10)

    def test_direct_execution_and_help_without_pillow(self):
        self.assertTrue(os.access(SCRIPT, os.X_OK), "script is not executable")
        result = self.run_script("--help", direct=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("usage:", result.stdout.lower())
        self.assertIn("pixmaps", result.stdout.lower())

    def test_missing_output_path_is_a_usage_error(self):
        result = subprocess.run([sys.executable, "-B", str(SCRIPT)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn("usage:", result.stderr.lower())
        self.assertNotIn("IndexError", result.stderr)

    def fake_pillow(self, root, fail_after=None):
        fake = root / "fake/PIL"
        fake.mkdir(parents=True, exist_ok=True)
        (fake / "__init__.py").write_text("")
        (fake / "Image.py").write_text(
            "LANCZOS = 1\n"
            f"FAIL_AFTER = {fail_after!r}\n"
            "_saves = 0\n"
            "class _Image:\n"
            "    def resize(self, size, resample):\n"
            "        return self\n"
            "    def crop(self, box):\n"
            "        return self\n"
            "    def save(self, path):\n"
            "        global _saves\n"
            "        _saves += 1\n"
            "        if FAIL_AFTER is not None and _saves >= FAIL_AFTER:\n"
            "            raise OSError('disk full')\n"
            "        with open(path, 'w') as out:\n"
            "            out.write('pixmap')\n"
            "def new(mode, size):\n"
            "    return _Image()\n")
        (fake / "ImageDraw.py").write_text(
            "class Draw:\n"
            "    def __init__(self, image):\n"
            "        self.image = image\n"
            "    def rounded_rectangle(self, *args, **kwargs):\n"
            "        pass\n")
        return dict(os.environ, PYTHONPATH=str(root / "fake"))

    def test_creates_missing_output_directory(self):
        with tempfile.TemporaryDirectory(prefix="andesite-grub-theme.") as tmp:
            root = Path(tmp)
            out = root / "new" / "theme"
            env = self.fake_pillow(root)
            result = self.run_script(str(out), env=env)
            self.assertEqual(result.returncode, 0, result.stderr)
            slices = ("n", "s", "w", "e", "c", "nw", "ne", "sw", "se")
            names = [f"{box}_{part}.png" for box in ("menu", "select", "term") for part in slices]
            self.assertEqual(sorted(p.name for p in out.iterdir()), sorted(names))
            for name in names:
                self.assertEqual((out / name).read_text(), "pixmap")

    def test_write_failure_leaves_existing_output_untouched(self):
        with tempfile.TemporaryDirectory(prefix="andesite-grub-theme.") as tmp:
            root = Path(tmp)
            out = root / "theme"
            out.mkdir()
            old_slice = out / "menu_c.png"
            old_slice.write_text("old slice")
            sentinel = out / "keep.txt"
            sentinel.write_text("keep")
            result = self.run_script(str(out), env=self.fake_pillow(root, fail_after=5))
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn("cannot write theme pixmaps", result.stderr)
            self.assertNotIn("Traceback", result.stderr)
            self.assertEqual(old_slice.read_text(), "old slice")
            self.assertEqual(sentinel.read_text(), "keep")
            self.assertEqual(sorted(p.name for p in out.iterdir()), ["keep.txt", "menu_c.png"])
            self.assertFalse(any(p.name.startswith(".theme.") for p in root.iterdir()))

    def test_failure_before_first_write_creates_no_target(self):
        with tempfile.TemporaryDirectory(prefix="andesite-grub-theme.") as tmp:
            root = Path(tmp)
            out = root / "theme"
            result = self.run_script(str(out), env=self.fake_pillow(root, fail_after=1))
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn("cannot write theme pixmaps", result.stderr)
            self.assertNotIn("Traceback", result.stderr)
            self.assertFalse(out.exists())
            self.assertFalse(any(p.name.startswith(".theme.") for p in root.iterdir()))

    def test_existing_file_output_is_rejected_cleanly(self):
        with tempfile.TemporaryDirectory(prefix="andesite-grub-theme.") as tmp:
            root = Path(tmp)
            out = root / "theme"
            out.write_text("keep")
            result = self.run_script(str(out), env=self.fake_pillow(root))
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn("not a directory", result.stderr.lower())
            self.assertNotIn("Traceback", result.stderr)
            self.assertEqual(out.read_text(), "keep")

    def test_file_parent_is_rejected_cleanly(self):
        with tempfile.TemporaryDirectory(prefix="andesite-grub-theme.") as tmp:
            root = Path(tmp)
            parent = root / "parent"
            parent.write_text("keep")
            result = self.run_script(str(parent / "theme"), env=self.fake_pillow(root))
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn("cannot create output directory", result.stderr.lower())
            self.assertNotIn("Traceback", result.stderr)
            self.assertEqual(parent.read_text(), "keep")


if __name__ == "__main__":
    unittest.main()
