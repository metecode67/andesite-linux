"""Check the Browser desktop entry, MIME defaults and packaged resources.

The desktop file is read from the source tree and checked against the
GApplication id, the meson/recipe install paths, the option entries in main.c,
the Browser icon, the MIME defaults and the gresource XML. This keeps the
launcher metadata and its installed resources in sync without compiling GTK.
"""
import configparser
import re
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
BROWSER_DIR = TOP / "src/shell/browser"
DESKTOP = BROWSER_DIR / "org.andesite.Browser.desktop"
BROWSER_MESON = BROWSER_DIR / "meson.build"
BROWSER_MAIN = BROWSER_DIR / "main.c"
BROWSER_WINDOW = BROWSER_DIR / "window.c"
GRESOURCE = BROWSER_DIR / "browser.gresource.xml"
MIMEAPPS = TOP / "src/shell/shell/data/andesite-mimeapps.list"
SHELL_MESON = TOP / "src/shell/shell/meson.build"
RECIPE = TOP / "packages/andesite-browser/recipe.sh"
ICON_DIR = TOP / "src/shell/data/icons/hicolor/scalable/apps"

APP_ID = "org.andesite.Browser"
DESKTOP_ID = APP_ID + ".desktop"
WEB_MIMES = (
    "text/html",
    "application/xhtml+xml",
    "x-scheme-handler/http",
    "x-scheme-handler/https",
)
# Field codes from the Desktop Entry specification, including the deprecated
# forms which are still accepted by the specification.
VALID_FIELD_CODES = {"%" + c for c in "fFuUickdDnNvm"}


def parse_desktop(path=DESKTOP):
    parser = configparser.ConfigParser(
        interpolation=None,
        strict=True,
        comment_prefixes=("#",),
        inline_comment_prefixes=None,
    )
    parser.optionxform = str
    with open(path, encoding="utf-8") as f:
        parser.read_file(f)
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


def field_codes(value):
    codes = []
    i = 0
    while i < len(value):
        if value[i] == "%":
            if i + 1 >= len(value):
                codes.append("%")
                break
            code = value[i + 1]
            if code == "%":
                i += 2
                continue
            codes.append("%" + code)
            i += 2
        else:
            i += 1
    return codes


def main_options(main_text):
    match = re.search(
        r"static const GOptionEntry options\[\]\s*=\s*\{(.*?)\};",
        main_text,
        re.S,
    )
    if not match:
        return None
    return set(re.findall(r'\{\s*"([a-z0-9-]+)"\s*,', match.group(1)))


class BrowserDesktopTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.desktop = parse_desktop()
        cls.entry = cls.desktop["Desktop Entry"]
        cls.main = BROWSER_MAIN.read_text()
        cls.window = BROWSER_WINDOW.read_text()
        cls.meson = BROWSER_MESON.read_text()
        cls.recipe = RECIPE.read_text()

    def test_application_identity_and_desktop_name(self):
        self.assertEqual(DESKTOP.name, DESKTOP_ID)
        self.assertEqual(self.entry.get("Type"), "Application")
        self.assertTrue(self.entry.get("Name", "").strip())
        match = re.search(
            r'andesite_application_new\(\s*"([^"]+)"\s*,([^)]*)\)', self.main
        )
        self.assertIsNotNone(match, "main.c does not create the GApplication")
        self.assertEqual(match.group(1), DESKTOP.name[:-len(".desktop")])
        self.assertIn("G_APPLICATION_HANDLES_COMMAND_LINE", match.group(2))

    def test_meson_target_and_desktop_exec(self):
        target = re.search(
            r"executable\(\s*'andesite-browser'(?:[^)]*?)install:\s*true\s*\)",
            self.meson,
            re.S,
        )
        self.assertIsNotNone(target, "meson does not install andesite-browser")
        self.assertRegex(
            self.recipe,
            r'install -Dm755 build/browser/andesite-browser "\$PKG/usr/bin/andesite-browser"',
        )

        exec_value = self.entry.get("Exec", "")
        self.assertTrue(exec_value, "missing Exec in Desktop Entry")
        tokens = exec_value.split()
        self.assertEqual(tokens[0], "andesite-browser")
        self.assertIn("%U", tokens)
        options = main_options(self.main)
        self.assertIsNotNone(options)
        for token in tokens:
            if token.startswith("--"):
                self.assertIn(token[2:], options,
                              f"Exec uses undeclared option {token}")
        for code in field_codes(exec_value):
            self.assertIn(code, VALID_FIELD_CODES,
                          f"invalid Exec field code {code}: {exec_value}")

    def test_desktop_actions_and_main_option_entries(self):
        actions = semicolon_list(self.entry.get("Actions", ""))
        self.assertEqual(actions, ["new-window", "private"])

        options = main_options(self.main)
        self.assertIsNotNone(options, "main.c has no GOptionEntry options")
        self.assertEqual(options, {"private", "new-window"})
        self.assertIn("g_application_add_main_option_entries", self.main)

        expected_flags = {"new-window": "--new-window", "private": "--private"}
        expected_sections = {"Desktop Action " + a for a in actions}
        actual_sections = set(self.desktop.sections()) - {"Desktop Entry"}
        self.assertEqual(actual_sections, expected_sections)

        for action in actions:
            section = self.desktop["Desktop Action " + action]
            self.assertTrue(section.get("Name", "").strip())
            exec_value = section.get("Exec", "")
            tokens = exec_value.split()
            self.assertEqual(tokens[0], "andesite-browser")
            self.assertIn(expected_flags[action], tokens)
            for flag in [t[2:] for t in tokens if t.startswith("--")]:
                self.assertIn(flag, options,
                              f"desktop action {action} uses undeclared option {flag}")
            for code in field_codes(exec_value):
                self.assertIn(code, VALID_FIELD_CODES,
                              f"invalid action Exec field code {code}: {exec_value}")

        for flag in expected_flags.values():
            self.assertIn(flag[2:], options)

    def test_icon_names_an_existing_svg(self):
        icon = self.entry.get("Icon", "")
        self.assertRegex(icon, r"^[A-Za-z0-9._-]+$")
        self.assertTrue((ICON_DIR / (icon + ".svg")).is_file(),
                        f"Icon {icon} has no SVG in {ICON_DIR}")
        self.assertIn(f'"{icon}"', self.window,
                      "window.c does not use the desktop icon name")

    def test_desktop_string_lists_are_valid(self):
        categories = semicolon_list(self.entry.get("Categories", ""))
        self.assertIsNotNone(categories)
        self.assertTrue(categories)
        self.assertTrue(all(re.fullmatch(r"[A-Za-z0-9-]+", item) for item in categories))
        self.assertIn("Network", categories)
        self.assertIn("WebBrowser", categories)

        keywords = semicolon_list(self.entry.get("Keywords", ""))
        self.assertIsNotNone(keywords)
        self.assertTrue(keywords)

        mime_types = semicolon_list(self.entry.get("MimeType", ""))
        self.assertIsNotNone(mime_types)
        self.assertTrue(mime_types)
        mime_re = re.compile(r"^[A-Za-z0-9][A-Za-z0-9!#$&^_.+-]*/[A-Za-z0-9][A-Za-z0-9!#$&^_.+-]*$")
        self.assertTrue(all(mime_re.match(item) for item in mime_types), mime_types)
        self.assertLessEqual(set(WEB_MIMES), set(mime_types))

    def test_web_mimes_default_to_browser(self):
        defaults = {}
        section = None
        for raw in MIMEAPPS.read_text().splitlines():
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("[") and line.endswith("]"):
                section = line[1:-1]
                continue
            if section == "Default Applications" and "=" in line:
                key, value = line.split("=", 1)
                defaults[key.strip()] = [x for x in value.strip().split(";") if x]
        for mime in WEB_MIMES:
            self.assertIn(mime, defaults, f"{mime} has no default application")
            self.assertEqual(defaults[mime][0], DESKTOP_ID,
                             f"{mime} does not default to Browser")
        self.assertRegex(
            SHELL_MESON.read_text(),
            r"install_data\(\s*'data/andesite-mimeapps\.list'\s*,\s*"
            r"install_dir:\s*get_option\('datadir'\)\s*/\s*'applications'\s*\)",
        )

    def test_startup_notification_matches_the_x11_window_class(self):
        self.assertEqual(self.entry.get("StartupNotify"), "true")
        tokens = self.entry.get("Exec", "").split()
        self.assertTrue(tokens, "missing Exec in Desktop Entry")
        # X11 WM_CLASS comes from the executable basename unless main.c sets
        # g_set_prgname(); keep the launcher association in sync with it.
        self.assertIsNone(re.search(r"\bg_set_prgname\s*\(", self.main))
        self.assertEqual(self.entry.get("StartupWMClass"), Path(tokens[0]).name)

    def test_gresource_prefix_and_c_resource_literals(self):
        root = ET.parse(GRESOURCE).getroot()
        self.assertEqual(root.tag, "gresources")
        resources = root.findall("gresource")
        self.assertEqual(len(resources), 1)
        prefix = resources[0].get("prefix")
        self.assertEqual(prefix, "/org/andesite/browser")
        files = [element.text for element in resources[0].findall("file")]
        self.assertTrue(files)
        self.assertEqual(len(files), len(set(files)))
        for name in files:
            self.assertTrue((BROWSER_DIR / name).is_file(),
                            f"gresource file {name} does not exist")

        literals = set()
        for source in sorted(BROWSER_DIR.glob("*.c")) + sorted(BROWSER_DIR.glob("*.h")):
            literals.update(re.findall(r'"(/org/andesite/browser/[^"]*)"', source.read_text()))
        self.assertTrue(literals, "no Browser resource literals found in C sources")
        for literal in literals:
            self.assertTrue(literal.startswith(prefix + "/"), literal)
            relative = literal[len(prefix) + 1:]
            self.assertIn(relative, files,
                          f"C resource literal {literal} is not in browser.gresource.xml")

    def test_desktop_install_paths_match(self):
        self.assertRegex(
            self.meson,
            r"install_data\(\s*'org\.andesite\.Browser\.desktop'\s*,\s*"
            r"install_dir:\s*get_option\('datadir'\)\s*/\s*'applications'\s*\)",
        )
        self.assertRegex(
            self.recipe,
            r'install -Dm644 browser/org\.andesite\.Browser\.desktop '
            r'"\$PKG/usr/share/applications/org\.andesite\.Browser\.desktop"',
        )
        self.assertIn("gnome.compile_resources('browser-resources', 'browser.gresource.xml'", self.meson)


if __name__ == "__main__":
    unittest.main()
