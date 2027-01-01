"""Desktop registration must not offer the viewer for unbuilt codecs."""
import configparser
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


RECIPE = Path(__file__).resolve().parents[2] / "packages/swayimg/recipe.sh"


class SwayimgMimeTypes(unittest.TestCase):
    def test_installed_desktop_entry(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            target = root / "usr/share/applications/swayimg.desktop"
            target.parent.mkdir(parents=True)
            # Meson installs a static upstream entry even with decoders disabled.
            target.write_text("[Desktop Entry]\nType=Application\nName=Swayimg\n"
                              "Exec=swayimg %F\nNoDisplay=true\n"
                              "MimeType=image/png;image/gif;image/avif;image/tiff;\n")
            subprocess.run(["bash", "-ec", 'meson() { :; }; . "$1"; package',
                            "package-test", str(RECIPE)],
                           env={**os.environ, "PKG": scratch}, check=True)
            desktop = configparser.ConfigParser(interpolation=None)
            desktop.read(target)
            entry = desktop["Desktop Entry"]
            types = set(entry["MimeType"].strip(";").split(";"))
            self.assertTrue(types.isdisjoint({"image/avif", "image/gif", "image/heif",
                                              "image/jxl", "image/svg+xml", "image/tiff",
                                              "image/x-exr"}), types)
            self.assertTrue({"image/jpeg", "image/png", "image/webp", "image/bmp",
                             "image/x-portable-bitmap", "image/x-portable-graymap",
                             "image/x-portable-pixmap", "image/x-tga"} <= types, types)
            self.assertEqual(entry["Exec"], "swayimg %F")
            self.assertNotIn("NotShowIn", entry)
            self.assertEqual(entry["NoDisplay"], "true")


if __name__ == "__main__":
    unittest.main()
