"""Check the Setup desktop entries, resource bundle and stylesheet.

The live image starts andesite-welcome and andesite-installer from desktop
entries installed by the andesite-live subpackage.  This test parses those
entries, the setup gresource and the setup/shared CSS without GTK or a display,
checks that every referenced executable and icon is installed by the package
or setup meson targets, that Welcome autostarts only in Andesite without a
launcher entry, and that every CSS class added by setup files is defined.
"""
import configparser
from pathlib import Path
import re
import shlex
import unittest
import xml.etree.ElementTree as ET


TOP = Path(__file__).resolve().parents[2]
SHELL = TOP / "src/shell"
SETUP = SHELL / "setup"
SETUP_MESON = SETUP / "meson.build"
SETUP_FLOW = SETUP / "flow.c"
SETUP_XML = SETUP / "setup.gresource.xml"
SETUP_CSS = SETUP / "setup.css"
RESOURCES_H = SETUP / "resources.h"
SHARED_CSS = SHELL / "data/style/style.css"
STYLE_C = SHELL / "lib/style.c"
ICON_DIR = SHELL / "data/icons/hicolor/scalable/apps"
ICONS_MESON = SHELL / "data/icons/meson.build"
SHELL_RECIPE = TOP / "packages/andesite-shell/recipe.sh"
INSTALLER_DESKTOP = SETUP / "org.andesite.Installer.desktop"
WELCOME_DESKTOP = SETUP / "org.andesite.Welcome.desktop"
DESKTOPS = (INSTALLER_DESKTOP, WELCOME_DESKTOP)

# Classes provided by GTK and libadwaita; every other class added by setup
# code must be declared in setup.css or in the shared style.css.
BUILTIN_CLASSES = {
    "boxed-list",
    "card",
    "destructive-action",
    "dim-label",
    "flat",
    "heading",
    "linked",
    "pill",
    "property",
    "suggested-action",
    "title-2",
    "warning",
}
EXPECTED_SETUP_CLASSES = {
    "andesite-hero",
    "andesite-lead",
    "accent-swatch",
    "choice-list",
    "done",
    "scheme-card",
    "setup-card",
    "step-dot",
    "warning-box",
    "welcome-card",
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


def balanced_calls(text, pattern):
    calls = []
    for match in re.finditer(pattern, text):
        depth = 1
        i = match.end()
        while i < len(text) and depth:
            if text[i] == "(":
                depth += 1
            elif text[i] == ")":
                depth -= 1
            i += 1
        if depth:
            raise AssertionError(f"unbalanced call to {match.group(0).strip()}")
        calls.append(text[match.end():i - 1])
    return calls


def meson_calls(text, callee):
    return balanced_calls(
        text, rf"(?<![A-Za-z0-9_.]){re.escape(callee)}\s*\("
    )


def meson_executables(meson):
    names = set()
    for args in meson_calls(meson, "executable"):
        first = re.match(r"\s*'([^']+)'", args)
        if first and re.search(r"\binstall\s*:\s*true\b", args):
            names.add(first.group(1))
    return names


def meson_install_data(meson):
    records = []
    for args in meson_calls(meson, "install_data"):
        parts = re.split(r"\binstall_dir\s*:", args, maxsplit=1)
        if len(parts) != 2:
            continue
        records.append((re.findall(r"'([^']+)'", parts[0]), parts[1]))
    return records


def shell_function(recipe, name):
    match = re.search(rf"(?ms)^{re.escape(name)}\s*\(\)\s*\{{(.*?)^\}}", recipe)
    if match is None:
        return None
    return re.sub(r"\\\n\s*", " ", match.group(1))


def recipe_array(recipe, key):
    match = re.search(rf"(?m)^\s*{re.escape(key)}=\((.*?)\)", recipe, re.S)
    if match is None:
        return []
    return shlex.split(match.group(1))


def recipe_given(recipe, function):
    body = shell_function(recipe, function)
    if body is None:
        return None
    paths = set()
    for match in re.finditer(r"(?m)^\s*give\s+(.+)$", body):
        paths.update(match.group(1).split())
    return paths


def recipe_installed_binaries():
    owners = {}
    for recipe in sorted((TOP / "packages").glob("*/recipe.sh")):
        text = recipe.read_text(encoding="utf-8")
        for name in re.findall(r"\$PKG/(?:usr/)?bin/([A-Za-z0-9._+-]+)", text):
            owners.setdefault(name, set()).add(recipe.parent.name)
    return owners


def strip_c_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def css_classes(path):
    text = re.sub(r"/\*.*?\*/", "", path.read_text(encoding="utf-8"), flags=re.S)
    classes = set()
    for match in re.finditer(r"([^{}]+)\{", text):
        selector = match.group(1)
        if selector.lstrip().startswith("@"):
            continue
        classes.update(re.findall(r"\.([A-Za-z_][A-Za-z0-9_-]*)", selector))
    return classes


class SetupDesktopTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.recipe = SHELL_RECIPE.read_text(encoding="utf-8")
        cls.setup_meson = SETUP_MESON.read_text(encoding="utf-8")

    def test_desktop_entries_reference_packaged_files(self):
        setup_binaries = meson_executables(self.setup_meson)
        live_given = recipe_given(self.recipe, "package_andesite_live")
        self.assertIsNotNone(live_given, "andesite-shell recipe has no package_andesite_live()")
        live_depends = set(recipe_array(self.recipe, "depends_andesite_live"))
        owners = recipe_installed_binaries()

        installs = {}
        for sources, install_dir in meson_install_data(self.setup_meson):
            for source in sources:
                installs.setdefault(source, []).append(install_dir)
        for desktop in DESKTOPS:
            self.assertIn(desktop.name, installs,
                          f"setup meson does not install {desktop.name}")
            self.assertTrue(any("'applications'" in directory for directory in installs[desktop.name]),
                            f"{desktop.name} is not installed in applications")
            self.assertIn(f"usr/share/applications/{desktop.name}", live_given,
                          f"andesite-live does not take {desktop.name}")

        for desktop in DESKTOPS:
            with self.subTest(desktop=desktop.name):
                parsed = parse_desktop(desktop)
                self.assertEqual(parsed.sections(), ["Desktop Entry"])
                entry = parsed["Desktop Entry"]
                self.assertEqual(entry.get("Type"), "Application")
                self.assertTrue(entry.get("Name", "").strip())
                command = entry.get("Exec", "").strip()
                self.assertTrue(command, f"{desktop.name} has no Exec")
                tokens = shlex.split(command)
                binary = tokens[0]
                self.assertTrue(binary, f"{desktop.name} has an empty Exec")
                self._check_binary(binary, setup_binaries, live_given, live_depends, owners,
                                   f"{desktop.name} Exec")
                tryexec = entry.get("TryExec", "").strip()
                self.assertTrue(tryexec, f"{desktop.name} has no TryExec")
                self._check_binary(tryexec, setup_binaries, live_given, live_depends, owners,
                                   f"{desktop.name} TryExec")
                icon = entry.get("Icon", "")
                self.assertRegex(icon, r"^[A-Za-z0-9._-]+$")
                self.assertTrue((ICON_DIR / (icon + ".svg")).is_file(),
                                f"{desktop.name} names missing icon {icon}")

        self.assertTrue(setup_binaries >= {"andesite-installer", "andesite-welcome"},
                        "setup meson does not install both desktop executables")
        icons_meson = ICONS_MESON.read_text(encoding="utf-8")
        self.assertTrue(any(re.match(r"\s*'hicolor'", call) and "get_option('datadir') / 'icons'" in call
                            for call in meson_calls(icons_meson, "install_subdir")),
                        "setup/data icons are not installed into datadir/icons")
        self.assertIn('sources=("tree::src/shell")', self.recipe)
        self.assertIn("meson install", self.recipe)
        self.assertIn("andesite-shell", live_depends,
                      "andesite-live must include the main andesite-shell package with the icons")

    def _check_binary(self, name, setup_binaries, live_given, live_depends, owners, where):
        if name in setup_binaries:
            if f"usr/bin/{name}" in live_given:
                return
            # Files not given to andesite-live stay in the main andesite-shell package.
            self.assertIn("andesite-shell", live_depends,
                          f"{where} {name} stays in andesite-shell, which andesite-live does not include")
            return
        package_owners = owners.get(name, set())
        self.assertTrue(package_owners,
                        f"{where} names {name}, which no recipe installs in /usr/bin")
        self.assertTrue(package_owners & live_depends or f"usr/bin/{name}" in live_given,
                        f"{where} names {name}, but andesite-live neither depends on "
                        f"{sorted(package_owners)} nor takes the file")

    def test_startup_wm_class_matches_exec_and_prgname(self):
        for desktop in DESKTOPS:
            with self.subTest(desktop=desktop.name):
                entry = parse_desktop(desktop)["Desktop Entry"]
                tokens = shlex.split(entry.get("Exec", "").strip())
                self.assertTrue(tokens, f"{desktop.name} has no Exec")
                # X11 WM_CLASS comes from the executable basename unless the
                # program calls g_set_prgname(); keep StartupWMClass in sync.
                self.assertEqual(entry.get("StartupWMClass", "").strip(), Path(tokens[0]).name)
        for name in ("installer.c", "welcome.c"):
            source = strip_c_comments((SETUP / name).read_text(encoding="utf-8"))
            self.assertIsNone(re.search(r"\bg_set_prgname\s*\(", source),
                              f"{name} overrides the X11 WM_CLASS with g_set_prgname")

    def test_welcome_autostart_is_live_only_and_hidden(self):
        entry = parse_desktop(WELCOME_DESKTOP)["Desktop Entry"]
        self.assertEqual(semicolon_list(entry.get("OnlyShowIn", "")), ["Andesite"])
        self.assertEqual(entry.get("NoDisplay", "").strip().lower(), "true")

        installs = {}
        for sources, install_dir in meson_install_data(self.setup_meson):
            for source in sources:
                installs.setdefault(source, []).append(install_dir)
        self.assertTrue(
            any("'xdg/autostart'" in directory for directory in installs.get(WELCOME_DESKTOP.name, [])),
            "setup meson does not install the Welcome autostart entry")
        live_given = recipe_given(self.recipe, "package_andesite_live")
        self.assertIsNotNone(live_given)
        self.assertIn(f"etc/xdg/autostart/{WELCOME_DESKTOP.name}", live_given)
        self.assertIn(f"/etc/xdg/autostart/{WELCOME_DESKTOP.name}",
                      recipe_array(self.recipe, "conffiles_andesite_live"))

    def test_gresource_matches_flow_and_is_compiled(self):
        root = ET.parse(SETUP_XML).getroot()
        self.assertEqual(root.tag, "gresources")
        resources = {}
        for gresource in root.findall("gresource"):
            prefix = gresource.get("prefix")
            self.assertTrue(prefix and prefix.startswith("/"))
            for file_node in gresource.findall("file"):
                filename = (file_node.text or "").strip()
                self.assertTrue(filename, "empty <file> in setup.gresource.xml")
                source = (SETUP / filename).is_file()
                self.assertTrue(source, f"setup.gresource.xml names missing file {filename}")
                resource = file_node.get("alias") or filename
                resources[prefix.rstrip("/") + "/" + resource] = SETUP / filename
        self.assertIn("/org/andesite/setup/setup.css", resources)
        self.assertEqual(resources["/org/andesite/setup/setup.css"], SETUP_CSS)

        flow = SETUP_FLOW.read_text(encoding="utf-8")
        init = re.search(r"(?ms)^void\s+setup_init_style\s*\(void\)\s*\{(.*?)^\}", flow)
        self.assertIsNotNone(init, "flow.c has no setup_init_style()")
        body = init.group(1)

        compile_calls = [call for call in meson_calls(self.setup_meson, "gnome.compile_resources")
                         if "'setup.gresource.xml'" in call]
        self.assertEqual(len(compile_calls), 1,
                         "setup meson does not compile setup.gresource.xml once")
        c_name = re.search(r"\bc_name\s*:\s*'([^']+)'", compile_calls[0])
        self.assertIsNotNone(c_name, "setup resource has no c_name")
        symbol = f"{c_name.group(1)}_get_resource"
        self.assertIn(f"GResource *{symbol}(void);",
                      RESOURCES_H.read_text(encoding="utf-8"))
        self.assertIn(f"g_resources_register({symbol}())", body)

        lookup = re.search(r'gtk_css_provider_load_from_resource\s*\(\s*[^,]+,\s*"([^"]+)"\s*\)', body)
        self.assertIsNotNone(lookup, "setup_init_style() does not load a CSS resource")
        loaded = lookup.group(1)
        self.assertIn(loaded, resources,
                      f"flow.c loads {loaded}, which setup.gresource.xml does not provide")
        self.assertEqual(resources[loaded], SETUP_CSS)
        self.assertEqual(loaded, "/org/andesite/setup/setup.css")

        static = [call for call in meson_calls(self.setup_meson, "static_library")
                  if "'setup-common'" in call]
        self.assertEqual(len(static), 1, "setup meson has no setup-common library")
        self.assertIn("setup_res", static[0])
        installed = meson_executables(self.setup_meson)
        self.assertTrue({"andesite-installer", "andesite-welcome"} <= installed)
        for args in meson_calls(self.setup_meson, "executable"):
            match = re.match(r"\s*'([^']+)'", args)
            if match and match.group(1) in installed:
                self.assertRegex(args, r"\blink_with\s*:\s*setup_common\b",
                                 f"{match.group(1)} does not link setup-common")
        for source in (SETUP / "assistant.c", SETUP / "installer.c", SETUP / "welcome.c"):
            self.assertIn("setup_init_style();", source.read_text(encoding="utf-8"),
                          f"{source.name} does not load the setup style")

    def test_setup_css_classes_are_defined(self):
        added = set()
        for source in sorted(SETUP.glob("*.c")):
            if source.name.startswith("test-"):
                continue
            text = strip_c_comments(source.read_text(encoding="utf-8"))
            for args in balanced_calls(text, r"\bgtk_widget_add_css_class\s*\("):
                parts = args.split(",", 1)
                if len(parts) < 2:
                    continue
                added.update(re.findall(r'"([a-z][a-z0-9-]*)"', parts[1]))

        setup_css = css_classes(SETUP_CSS)
        shared_css = css_classes(SHARED_CSS)
        defined = setup_css | shared_css
        missing = added - BUILTIN_CLASSES - defined
        self.assertEqual(missing, set(),
                         f"CSS classes added by setup files are undefined: {sorted(missing)}")
        self.assertTrue(EXPECTED_SETUP_CLASSES <= added,
                        f"setup class detection missed {sorted(EXPECTED_SETUP_CLASSES - added)}")
        self.assertTrue(EXPECTED_SETUP_CLASSES <= defined,
                        f"setup classes are not defined in CSS: "
                        f"{sorted(EXPECTED_SETUP_CLASSES - defined)}")

        style = STYLE_C.read_text(encoding="utf-8")
        self.assertRegex(style,
                         r'gtk_css_provider_load_from_resource\(\s*css\s*,\s*'
                         r'"/org/andesite/style/style\.css"\s*\)')
        for source in (SETUP / "assistant.c", SETUP / "installer.c", SETUP / "welcome.c"):
            self.assertIn("andesite_application_new(", source.read_text(encoding="utf-8"),
                          f"{source.name} does not initialize the shared style")


if __name__ == "__main__":
    unittest.main()
