"""Check the Software desktop entry matches its X11 window class.

Software sets StartupNotify=true. Under X11 GTK takes WM_CLASS from the
executable basename unless the program calls g_set_prgname(), so the launcher
must name andesite-software in StartupWMClass to associate windows with this
entry. This test reads the source files and desktop entry without compiling GTK.
"""
import configparser
from pathlib import Path
import re
import shlex
import unittest


TOP = Path(__file__).resolve().parents[2]
SOFTWARE = TOP / "src/shell/software"
DESKTOP = TOP / "src/shell/data/applications/org.andesite.Software.desktop"
MAIN = SOFTWARE / "main.c"
ICON = TOP / "src/shell/data/icons/hicolor/scalable/apps/org.andesite.Software.svg"


def parse_desktop(path=DESKTOP):
    parser = configparser.ConfigParser(
        interpolation=None,
        strict=True,
        comment_prefixes=("#",),
        inline_comment_prefixes=None,
    )
    parser.optionxform = str
    with path.open(encoding="utf-8") as stream:
        parser.read_file(stream)
    return parser


class SoftwareDesktopTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.entry = parse_desktop()["Desktop Entry"]
        cls.main = MAIN.read_text(encoding="utf-8")

    def test_startup_notification_matches_the_x11_window_class(self):
        self.assertEqual(self.entry.get("Type"), "Application")
        self.assertEqual(self.entry.get("StartupNotify"), "true")
        command = shlex.split(self.entry.get("Exec", ""))
        self.assertTrue(command, "missing Exec in Desktop Entry")
        # X11 WM_CLASS comes from the executable basename unless main.c sets
        # g_set_prgname(); keep the launcher association in sync with it.
        self.assertIsNone(re.search(r"\bg_set_prgname\s*\(", self.main))
        self.assertEqual(self.entry.get("StartupWMClass"), Path(command[0]).name)

    def test_application_id_and_icon_match_the_desktop_entry(self):
        match = re.search(r'andesite_application_new\(\s*"([^"]+)"', self.main)
        self.assertIsNotNone(match, "main.c does not name its GtkApplication id")
        self.assertEqual(DESKTOP.name, match.group(1) + ".desktop")
        self.assertEqual(self.entry.get("Icon"), match.group(1))
        self.assertTrue(ICON.is_file(), f"missing icon {ICON.name}")


if __name__ == "__main__":
    unittest.main()
