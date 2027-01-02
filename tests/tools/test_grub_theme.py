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

    def fake_pillow(self, root):
        fake = root / "fake/PIL"
        fake.mkdir(parents=True)
        (fake / "__init__.py").write_text("")
        (fake / "Image.py").write_text(
            "LANCZOS = 1\n"
            "class _Image:\n"
            "    def resize(self, size, resample):\n"
            "        return self\n"
            "    def crop(self, box):\n"
            "        return self\n"
            "    def save(self, path):\n"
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
            for name in ("menu_c.png", "menu_nw.png", "select_c.png", "select_se.png",
                         "term_c.png", "term_sw.png"):
                self.assertEqual((out / name).read_text(), "pixmap")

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
