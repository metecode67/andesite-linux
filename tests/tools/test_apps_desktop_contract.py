#!/usr/bin/env python3
"""Contract checks for the four desktop launchers in src/shell/apps."""
import configparser
from pathlib import Path
import re
import shlex
import unittest


TOP = Path(__file__).resolve().parents[2]
APPS = TOP / "src/shell/apps"
APPS_MESON = APPS / "meson.build"
ICONS_MESON = TOP / "src/shell/data/icons/meson.build"

EXPECTED_APPS = {
    "Calculator": ("andesite-calculator", {"calculator.c", "calc.c"}),
    "Monitor": ("andesite-monitor", {"monitor.c", "procs.c"}),
    "ImageViewer": ("andesite-image-viewer", {"viewer.c"}),
    "TextEditor": ("andesite-editor", {"editor.c"}),
}
OPEN_APPS = {"ImageViewer", "TextEditor"}
FILE_ARGUMENTS = {"%f", "%F", "%u", "%U"}
EXPECTED_MIME_TYPES = {
    "ImageViewer": {
        "image/png", "image/jpeg", "image/gif", "image/webp", "image/bmp",
        "image/x-bmp", "image/tiff", "image/x-icon", "image/vnd.microsoft.icon",
        "image/x-icns", "application/x-navi-animation", "image/x-portable-anymap",
        "image/x-portable-bitmap", "image/x-portable-graymap", "image/x-portable-pixmap",
        "image/x-quicktime", "image/x-tga", "image/x-xbitmap", "image/x-xpixmap",
    },
    "TextEditor": {
        "text/plain", "text/x-csrc", "text/x-chdr", "text/x-python",
        "text/x-script.python", "application/x-shellscript", "text/markdown",
        "application/json", "text/css", "text/x-log", "text/x-makefile",
        "application/xml", "text/xml", "text/csv", "application/toml",
        "application/yaml",
    },
}
ALLOWED_FLAGS = {
    "G_APPLICATION_DEFAULT_FLAGS", "G_APPLICATION_FLAGS_NONE",
    "G_APPLICATION_IS_SERVICE", "G_APPLICATION_IS_LAUNCHER",
    "G_APPLICATION_HANDLES_OPEN", "G_APPLICATION_HANDLES_COMMAND_LINE",
    "G_APPLICATION_SEND_ENVIRONMENT", "G_APPLICATION_NON_UNIQUE",
    "G_APPLICATION_CAN_OVERRIDE_APP_ID",
}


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


def semicolon_list(value):
    if not value or not value.endswith(";"):
        return None
    items = value[:-1].split(";")
    if not items or any(not item or item != item.strip() for item in items):
        return None
    if len(set(items)) != len(items):
        return None
    return items


def parse_app_sources(meson):
    match = re.search(r"(?ms)^app_sources\s*=\s*\{(.*?)^\}", meson)
    if match is None:
        raise AssertionError("meson.build has no app_sources dictionary")
    apps = {}
    for line in match.group(1).splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        entry = re.match(
            r"'([^']+)'\s*:\s*\[\s*'([^']+)'\s*,\s*"
            r"files\((.*?)\)\s*,\s*\[(.*?)\]\s*\]\s*,?$",
            stripped,
        )
        if entry is None:
            raise AssertionError(f"cannot parse app_sources entry: {stripped}")
        sources = re.findall(r"'([^']+)'", entry.group(3))
        if not sources:
            raise AssertionError(f"{entry.group(1)} has no source files")
        if entry.group(1) in apps:
            raise AssertionError(f"duplicate app_sources id {entry.group(1)}")
        apps[entry.group(1)] = (entry.group(2), sources)
    return apps


def application_flags(app_id, sources):
    matches = []
    for source in sources:
        text = (APPS / source).read_text(encoding="utf-8")
        matches.extend(re.findall(
            r'andesite_application_new\(\s*"([^"]+)"\s*,\s*([^)]+)\)',
            text,
        ))
    if len(matches) != 1:
        raise AssertionError(f"{app_id}: expected one andesite_application_new call, found {len(matches)}")
    name, flags = matches[0]
    if name != f"org.andesite.{app_id}":
        raise AssertionError(f"{app_id}: application id is {name!r}")
    return [token.strip() for token in flags.split("|") if token.strip()]


class AppsDesktopContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.meson = APPS_MESON.read_text(encoding="utf-8")
        cls.app_sources = parse_app_sources(cls.meson)
        cls.entries = {}
        for app_id in EXPECTED_APPS:
            path = APPS / f"org.andesite.{app_id}.desktop"
            cls.entries[app_id] = parse_desktop(path)["Desktop Entry"]
        cls.flags = {
            app_id: application_flags(app_id, sources)
            for app_id, (_, sources) in cls.app_sources.items()
        }

    def test_app_sources_and_desktop_files_match(self):
        self.assertEqual(set(self.app_sources), set(EXPECTED_APPS))
        desktop_files = {path.name for path in APPS.glob("*.desktop")}
        self.assertEqual(desktop_files, {f"org.andesite.{app_id}.desktop" for app_id in EXPECTED_APPS})
        for app_id, (executable, sources) in EXPECTED_APPS.items():
            with self.subTest(app=app_id):
                actual_executable, actual_sources = self.app_sources[app_id]
                self.assertEqual(actual_executable, executable)
                self.assertEqual(set(actual_sources), sources)
                for source in actual_sources:
                    self.assertTrue((APPS / source).is_file(), f"{app_id}: missing {source}")

    def test_meson_builds_and_installs_all_launchers(self):
        loop = re.search(
            r"(?ms)^foreach\s+id\s*,\s*a\s*:\s*app_sources\s*\n(.*?)^endforeach\s*$",
            self.meson,
        )
        self.assertIsNotNone(loop, "apps meson no longer loops over app_sources")
        body = loop.group(1)
        executable = re.search(r"executable\(\s*a\[0\]\s*,\s*a\[1\][^)]*\)", body, re.S)
        self.assertIsNotNone(executable, "app_sources executable is not installed from the loop")
        self.assertRegex(executable.group(0), r"\binstall\s*:\s*true\b")
        install = re.search(
            r"install_data\(\s*'org\.andesite\.'\s*\+\s*id\s*\+\s*'\.desktop'\s*,\s*"
            r"install_dir:\s*get_option\('datadir'\)\s*/\s*'applications'\s*\)",
            body,
        )
        self.assertIsNotNone(install, "desktop launchers are not installed into applications")
        for app_id, (executable_name, _) in self.app_sources.items():
            self.assertIn(executable_name, {self.entries[app_id]["Exec"].split()[0]})
            self.assertTrue((APPS / f"org.andesite.{app_id}.desktop").is_file())

    def test_exec_arguments_match_application_flags_and_mime_types(self):
        open_apps = {
            app_id for app_id, tokens in self.flags.items()
            if "G_APPLICATION_HANDLES_OPEN" in tokens
        }
        self.assertEqual(open_apps, OPEN_APPS)
        for app_id, tokens in self.flags.items():
            with self.subTest(app=app_id, check="flags"):
                self.assertEqual(set(tokens) - ALLOWED_FLAGS, set())
                self.assertNotIn("G_APPLICATION_HANDLES_OPEN", tokens if app_id not in open_apps else [])

        for app_id, entry in self.entries.items():
            with self.subTest(app=app_id):
                self.assertEqual(entry.get("Type"), "Application")
                self.assertTrue(entry.get("Name", "").strip())
                self.assertTrue(entry.get("Comment", "").strip())
                executable_name, _ = self.app_sources[app_id]
                tokens = shlex.split(entry.get("Exec", ""))
                self.assertEqual(tokens[0], executable_name)
                if app_id in open_apps:
                    self.assertEqual(len(tokens), 2, f"{app_id} Exec must be program plus one file argument")
                    self.assertIn(tokens[1], FILE_ARGUMENTS)
                    mime = entry.get("MimeType")
                    self.assertIsNotNone(mime, f"{app_id} has no MimeType")
                    mime_types = semicolon_list(mime)
                    self.assertIsNotNone(mime_types, f"{app_id} has malformed MimeType")
                    self.assertEqual(set(mime_types), EXPECTED_MIME_TYPES[app_id])
                else:
                    self.assertEqual(tokens, [executable_name])
                    self.assertNotIn("MimeType", entry)

    def test_desktop_icons_resolve_to_installed_svgs(self):
        icons_meson = ICONS_MESON.read_text(encoding="utf-8")
        self.assertRegex(
            icons_meson,
            r"install_subdir\('hicolor',\s*install_dir:\s*get_option\('datadir'\)\s*/\s*'icons'\)",
        )
        for app_id, entry in self.entries.items():
            with self.subTest(app=app_id):
                icon = entry.get("Icon", "")
                self.assertEqual(icon, f"org.andesite.{app_id}")
                svg = TOP / "src/shell/data/icons/hicolor/scalable/apps" / f"{icon}.svg"
                self.assertTrue(svg.is_file(), f"{app_id}: missing icon {svg}")
                _, sources = self.app_sources[app_id]
                window_icons = []
                for source in sources:
                    text = (APPS / source).read_text(encoding="utf-8")
                    window_icons.extend(re.findall(
                        r'gtk_window_set_icon_name\([^;]*?"([^"]+)"\s*\)',
                        text,
                    ))
                self.assertEqual(window_icons, [icon])


if __name__ == "__main__":
    unittest.main()
