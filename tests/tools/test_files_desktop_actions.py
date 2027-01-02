"""Check the Files launcher metadata and its desktop actions through GIO."""
import configparser
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import time
import unittest
import xml.etree.ElementTree as ET


TOP = Path(__file__).resolve().parents[2]
FILES = TOP / "src/shell/files"
DESKTOP = FILES / "org.andesite.Files.desktop"
MESON = FILES / "meson.build"
ICON_DIR = TOP / "src/shell/data/icons/hicolor/scalable/apps"
ICONS_MESON = TOP / "src/shell/data/icons/meson.build"
BINARY = "andesite-files"
MAIN_CATEGORIES = {"AudioVideo", "Audio", "Video", "Development", "Education",
                   "Game", "Graphics", "Network", "Office", "Science", "Settings", "System", "Utility"}


def semicolon_list(value):
    if not value or not value.endswith(";"):
        return None
    items = value[:-1].split(";")
    if not items or any(not item or item != item.strip() for item in items):
        return None
    if len(set(items)) != len(items):
        return None
    return items


class FilesDesktopActions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.desktop = configparser.ConfigParser(
            interpolation=None,
            strict=True,
            comment_prefixes=("#",),
            inline_comment_prefixes=None,
        )
        cls.desktop.optionxform = str
        with DESKTOP.open(encoding="utf-8") as f:
            cls.desktop.read_file(f)
        cls.entry = cls.desktop["Desktop Entry"]
        cls.meson = MESON.read_text(encoding="utf-8")
        cls.icons_meson = ICONS_MESON.read_text(encoding="utf-8")

    def test_desktop_metadata_icon_and_install_wiring(self):
        self.assertEqual(self.entry.get("Type"), "Application")
        self.assertEqual(self.entry.get("Name"), "Files")
        self.assertTrue(self.entry.get("GenericName", "").strip())
        self.assertTrue(self.entry.get("Comment", "").strip())

        tokens = shlex.split(self.entry.get("Exec", ""))
        self.assertEqual(tokens, [BINARY, "%U"])

        icon = self.entry.get("Icon", "")
        self.assertRegex(icon, r"^[A-Za-z0-9._-]+$")
        svg = ICON_DIR / f"{icon}.svg"
        self.assertTrue(svg.is_file(), f"missing icon {svg}")
        self.assertEqual(ET.parse(svg).getroot().tag.rsplit("}", 1)[-1], "svg")
        self.assertIn("install_subdir('hicolor'", self.icons_meson)

        categories = semicolon_list(self.entry.get("Categories", ""))
        self.assertIsNotNone(categories)
        self.assertIn("FileManager", categories)
        self.assertTrue(set(categories) & MAIN_CATEGORIES, categories)
        self.assertTrue(all(re.fullmatch(r"[A-Za-z0-9-]+", item) for item in categories), categories)

        keywords = semicolon_list(self.entry.get("Keywords", ""))
        self.assertIsNotNone(keywords)
        self.assertTrue(keywords)

        mimes = semicolon_list(self.entry.get("MimeType", ""))
        self.assertIsNotNone(mimes)
        self.assertIn("inode/directory", mimes)
        self.assertIn("x-scheme-handler/trash", mimes)
        for mime in mimes:
            self.assertRegex(mime, r"^[A-Za-z0-9][A-Za-z0-9!#$&^_.+-]*/[A-Za-z0-9][A-Za-z0-9!#$&^_.+-]*$")

        self.assertEqual(self.entry.get("StartupNotify"), "true")
        self.assertEqual(self.entry.get("StartupWMClass"), BINARY)
        self.assertRegex(
            self.meson,
            r"executable\(\s*'andesite-files'(?:[^)]*?)install:\s*true\s*\)",
            "meson does not install andesite-files",
        )
        self.assertRegex(
            self.meson,
            r"install_data\(\s*'org\.andesite\.Files\.desktop'\s*,\s*"
            r"install_dir:\s*get_option\('datadir'\)\s*/\s*'applications'\s*\)",
            "meson does not install the Files desktop entry",
        )

    def test_desktop_actions_have_sections_and_executables(self):
        actions = semicolon_list(self.entry.get("Actions", ""))
        self.assertEqual(actions, ["home", "trash"])
        sections = {section for section in self.desktop.sections() if section.startswith("Desktop Action ")}
        self.assertEqual(sections, {f"Desktop Action {name}" for name in actions})

        for name, args in (("home", []), ("trash", ["trash:"])):
            action = self.desktop[f"Desktop Action {name}"]
            self.assertTrue(action.get("Name", "").strip())
            argv = shlex.split(action.get("Exec", ""))
            self.assertEqual(argv, [BINARY, *args])

    def test_gio_lists_and_launches_actions(self):
        try:
            import gi
            gi.require_version("Gio", "2.0")
            from gi.repository import Gio
        except (ImportError, ValueError):
            self.skipTest("needs python3-gi with GIO")

        with tempfile.TemporaryDirectory(prefix="files-desktop-actions.") as tmp:
            root = Path(tmp)
            applications = root / "data" / "applications"
            applications.mkdir(parents=True)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            log = root / "calls.log"
            fake = bin_dir / BINARY
            fake.write_text(
                "#!/bin/sh\n"
                "printf '%s\\n' \"$#\" >> \"$FILES_ACTION_LOG\"\n"
                "for arg in \"$@\"; do printf '%s\\n' \"$arg\" >> \"$FILES_ACTION_LOG\"; done\n"
            )
            fake.chmod(0o755)
            installed = applications / DESKTOP.name
            installed.write_bytes(DESKTOP.read_bytes())

            env = dict(os.environ,
                       XDG_DATA_HOME=str(root / "data"),
                       XDG_DATA_DIRS=str(root / "data"),
                       XDG_CONFIG_HOME=str(root / "config"),
                       XDG_CONFIG_DIRS=str(root / "config"),
                       GSETTINGS_BACKEND="memory",
                       FILES_ACTION_LOG=str(log),
                       PATH=str(bin_dir) + os.pathsep + os.environ.get("PATH", ""))
            result = subprocess.run(
                [sys.executable, "-c",
                 "import gi; gi.require_version('Gio', '2.0'); "
                 "from gi.repository import Gio; import sys; "
                 "info = Gio.DesktopAppInfo.new_from_filename(sys.argv[1]); "
                 "assert info is not None; "
                 "assert set(info.list_actions()) == {'home', 'trash'}, info.list_actions(); "
                 "assert info.launch_action('home', None) is not False; "
                 "assert info.launch_action('trash', None) is not False",
                 str(installed)],
                env=env, text=True, capture_output=True, timeout=30,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            deadline = time.monotonic() + 5
            calls = []
            while time.monotonic() < deadline:
                if log.exists():
                    calls = log.read_text().splitlines()
                    if calls == ["0", "1", "trash:"]:
                        break
                time.sleep(0.01)
            self.assertEqual(calls, ["0", "1", "trash:"])


if __name__ == "__main__":
    unittest.main()
