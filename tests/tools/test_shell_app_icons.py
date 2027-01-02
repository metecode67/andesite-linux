#!/usr/bin/env python3
"""The shell application icons are generated, valid SVG, and named by launchers."""
import configparser
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

TOP = Path(__file__).resolve().parents[2]
GENERATOR = TOP / "src/shell/data/icons/generate.py"
ICON_DIR = TOP / "src/shell/data/icons/hicolor/scalable/apps"
SITE_ICONS = TOP / "site/icons"
LAUNCHER_DIRS = (
    TOP / "src/shell/apps",
    TOP / "src/shell/browser",
    TOP / "src/shell/data/applications",
    TOP / "src/shell/files",
    TOP / "src/shell/setup",
)
SVG = "{http://www.w3.org/2000/svg}svg"


class ShellAppIcons(unittest.TestCase):
    def test_generated_icons_match_committed_files(self):
        with tempfile.TemporaryDirectory(prefix="andesite-shell-icons.") as tmp:
            script = Path(tmp) / "generate.py"
            shutil.copyfile(GENERATOR, script)
            result = subprocess.run([sys.executable, "-B", str(script)], cwd=tmp,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            out = Path(tmp) / "hicolor/scalable/apps"
            generated = {path.relative_to(out).as_posix(): path.read_bytes()
                         for path in out.rglob("*") if path.is_file()}

        committed = {path.name: path.read_bytes() for path in ICON_DIR.glob("org.andesite.*.svg")}
        self.assertEqual(set(generated), set(committed),
                         "run src/shell/data/icons/generate.py and commit its SVG files")
        for name in sorted(generated):
            self.assertEqual(generated[name], committed[name],
                             f"{name} differs from generate.py; regenerate the icons")

    def test_website_app_icons_match_generated(self):
        generated = {path.stem.rsplit(".", 1)[-1].lower(): path
                     for path in ICON_DIR.glob("org.andesite.*.svg")}
        matched = set()
        for path in sorted(SITE_ICONS.glob("*.svg")):
            source = generated.get(path.stem)
            if source is None:
                continue
            matched.add(path.stem)
            with self.subTest(path.name):
                self.assertEqual(path.read_bytes(), source.read_bytes(),
                                 f"{path.relative_to(TOP)} differs from {source.relative_to(TOP)}; "
                                 "copy the generated icon")
        self.assertIn("browser", matched)

    def test_committed_svgs_are_valid_xml(self):
        files = sorted(ICON_DIR.glob("*.svg"))
        self.assertTrue(files)
        for path in files:
            with self.subTest(path.name):
                try:
                    root = ET.parse(path).getroot()
                except ET.ParseError as error:
                    self.fail(f"{path.name}: {error}")
                self.assertEqual(root.tag, SVG)

    def test_launcher_icons_resolve(self):
        icons = {path.name for path in ICON_DIR.glob("*.svg")}
        launchers = sorted(path for directory in LAUNCHER_DIRS for path in directory.glob("*.desktop"))
        self.assertTrue(launchers)
        for path in launchers:
            with self.subTest(str(path.relative_to(TOP))):
                desktop = configparser.ConfigParser(interpolation=None, delimiters=("=",))
                desktop.optionxform = str
                with path.open(encoding="utf-8") as stream:
                    desktop.read_file(stream)
                icon = desktop["Desktop Entry"]["Icon"]
                self.assertIn(icon + ".svg", icons,
                              f"{path.relative_to(TOP)} names missing icon {icon}")


if __name__ == "__main__":
    unittest.main()
