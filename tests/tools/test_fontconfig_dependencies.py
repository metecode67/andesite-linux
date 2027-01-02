"""Headless Fontconfig consumers need a usable default face, not the desktop collection."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite


class HeadlessFontconfig(unittest.TestCase):
    def test_fontconfig_needs_the_desktop_default_face_not_the_full_collection(self):
        deps = andesite.Recipe("fontconfig").depends
        self.assertIn("font-inter", deps)
        self.assertNotIn("andesite-fonts", deps)


if __name__ == "__main__":
    unittest.main()
