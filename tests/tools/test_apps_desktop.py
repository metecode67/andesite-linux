"""The Calculator and Monitor desktop entries must match their applications."""
import configparser
from pathlib import Path
import re
import shlex
import unittest


TOP = Path(__file__).resolve().parents[2]
APPS = TOP / "src/shell/apps"
MESON = APPS / "meson.build"
ICONS = TOP / "src/shell/data/icons/hicolor/scalable/apps"
APPS_TO_CHECK = ("Calculator", "Monitor")


def parse_meson_apps():
    """Return id -> (installed binary name, source file names) from app_sources."""
    text = MESON.read_text()
    match = re.search(r"^app_sources\s*=\s*\{\n(.*?)^\}", text, re.M | re.S)
    if not match:
        raise AssertionError("src/shell/apps/meson.build has no app_sources table")
    apps = {}
    for item in re.finditer(
            r"'(?P<id>[^']+)':\s*\[\s*'(?P<binary>[^']+)'\s*,\s*files\((?P<sources>[^)]*)\)",
            match.group(1)):
        sources = re.findall(r"'([^']+)'", item.group("sources"))
        apps[item.group("id")] = (item.group("binary"), sources)
    return apps, text


def read_entry(path):
    desktop = configparser.ConfigParser(interpolation=None)
    desktop.optionxform = str
    with path.open(encoding="utf-8") as f:
        desktop.read_file(f)
    if "Desktop Entry" not in desktop:
        raise AssertionError(f"{path.name} has no [Desktop Entry] group")
    return desktop["Desktop Entry"]


def application_ids(sources):
    found = []
    for source in sources:
        text = (APPS / source).read_text(encoding="utf-8")
        match = re.search(r'andesite_application_new\(\s*"([^"]+)"\s*,\s*([A-Za-z0-9_]+)\s*\)', text)
        if match:
            found.append((match.group(1), match.group(2)))
    return found


class AppsDesktopEntries(unittest.TestCase):
    def test_calculator_and_monitor_desktop_entries(self):
        meson_apps, meson_text = parse_meson_apps()
        self.assertRegex(meson_text, r"executable\(a\[0\],\s*a\[1\][^\n]*install:\s*true")
        self.assertIn("install_data('org.andesite.' + id + '.desktop'", meson_text)

        for name in APPS_TO_CHECK:
            with self.subTest(app=name):
                desktop_path = APPS / f"org.andesite.{name}.desktop"
                self.assertTrue(desktop_path.is_file(), desktop_path)
                self.assertIn(name, meson_apps)
                binary, sources = meson_apps[name]
                self.assertTrue(sources, f"{name} has no source files in meson.build")
                self.assertEqual(binary, f"andesite-{name.lower()}")
                self.assertEqual(desktop_path.stem, f"org.andesite.{name}")

                # The GApplication id and flags must match the desktop filename
                # and the no-argument Exec line.
                found = application_ids(sources)
                self.assertTrue(found, f"{name} creates no Andesite application")
                ids = {item[0] for item in found}
                flags = {item[1] for item in found}
                self.assertEqual(ids, {desktop_path.stem})
                self.assertEqual(flags, {"G_APPLICATION_DEFAULT_FLAGS"})

                entry = read_entry(desktop_path)
                self.assertEqual(entry["Type"], "Application")
                self.assertEqual(entry["Exec"].split(), [binary])
                self.assertNotIn("%", entry["Exec"])
                self.assertEqual(shlex.split(entry["Exec"]), [binary])

                icon = entry["Icon"].strip()
                self.assertTrue(icon, "Icon is empty")
                self.assertRegex(icon, r"^[A-Za-z0-9_.-]+$")
                svg = ICONS / f"{icon}.svg"
                self.assertTrue(svg.is_file(), f"Icon {icon!r} has no SVG at {svg}")
                self.assertEqual(icon, desktop_path.stem)

                for field in ("Categories", "Keywords"):
                    value = entry[field]
                    self.assertTrue(value.endswith(";"), f"{field} must end with ';': {value!r}")
                    items = value.split(";")[:-1]
                    self.assertTrue(items, f"{field} is empty")
                    for item in items:
                        self.assertTrue(item, f"{field} has an empty entry: {value!r}")
                        self.assertEqual(item, item.strip(), f"{field} has surrounding space: {item!r}")
                        self.assertFalse(any(c in item for c in "\n\r;"), f"{field} has a bad entry: {item!r}")
                        if field == "Categories":
                            self.assertNotIn(" ", item, f"category has a space: {item!r}")


if __name__ == "__main__":
    unittest.main()
