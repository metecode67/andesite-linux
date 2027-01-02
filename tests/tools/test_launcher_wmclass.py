"""Launchers with startup notification must name the X11 window class GTK uses.

These applications create their GApplication through andesite_application_new()
without calling g_set_prgname(), so GTK derives WM_CLASS from the executable
basename. Keep each desktop entry's StartupWMClass in step with its Exec.
"""
import configparser
from pathlib import Path
import re
import shlex
import unittest


TOP = Path(__file__).resolve().parents[2]
LAUNCHERS = (
    (TOP / "src/shell/apps/org.andesite.Calculator.desktop",
     TOP / "src/shell/apps/calculator.c"),
    (TOP / "src/shell/apps/org.andesite.Monitor.desktop",
     TOP / "src/shell/apps/monitor.c"),
    (TOP / "src/shell/data/applications/org.andesite.Settings.desktop",
     TOP / "src/shell/settings/main.c"),
)
PRGNAME_CALL = re.compile(r"\bg_set_prgname\s*\(")


def parse_desktop(path):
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


class LauncherWMClass(unittest.TestCase):
    def test_startup_window_class_matches_exec_basename(self):
        for desktop, _source in LAUNCHERS:
            with self.subTest(desktop=desktop.name):
                entry = parse_desktop(desktop)["Desktop Entry"]
                self.assertEqual(entry.get("StartupNotify"), "true")
                tokens = shlex.split(entry.get("Exec", ""))
                self.assertTrue(tokens, f"{desktop.name} has no Exec")
                self.assertEqual(entry.get("StartupWMClass"), Path(tokens[0]).name,
                                 f"{desktop.name}: StartupWMClass must match the X11 WM_CLASS")

    def test_launchers_do_not_override_gtk_prgname(self):
        for desktop, source in LAUNCHERS:
            with self.subTest(desktop=desktop.name):
                self.assertIsNone(PRGNAME_CALL.search(source.read_text(encoding="utf-8")),
                                  f"{desktop.name}: g_set_prgname() would change WM_CLASS")


if __name__ == "__main__":
    unittest.main()
