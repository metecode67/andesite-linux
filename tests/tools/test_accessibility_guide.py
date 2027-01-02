"""Tie the detailed code, test and package claims in docs/accessibility.md to their sources."""
import ast
import os
from pathlib import Path
import re
import shlex
import sys
import unittest
import xml.etree.ElementTree as ET


TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"
GUIDE_PATH = TOP / "docs/accessibility.md"
GUIDE = GUIDE_PATH.read_text()
GUIDE_FLAT = re.sub(r"\s+", " ", GUIDE)


def read(relative):
    return (TOP / relative).read_text()


def recipe(name):
    return read(f"packages/{name}/recipe.sh")


def recipe_array(name, key):
    text = recipe(name)
    match = re.search(rf"^{re.escape(key)}=\((.*?)\)", text, re.M | re.S)
    assert match is not None, f"{name} recipe has no {key}"
    body = "\n".join(line.partition("#")[0] for line in match.group(1).splitlines())
    return body.split()


def recipe_version(name):
    match = re.search(r"^version=(.+)$", recipe(name), re.M)
    assert match is not None, f"{name} recipe has no version"
    return match.group(1).strip()


def function_source(source, name):
    match = re.search(rf"^def {re.escape(name)}\(", source, re.M)
    assert match is not None, f"no function {name}"
    rest = source[match.end():]
    end = re.search(r"^(?:def |@test|class |# ---|if __name__)", rest, re.M)
    return source[match.start(): match.end() + (end.start() if end else len(rest))]


class AccessibilityGuide(unittest.TestCase):
    def test_super_alt_s_is_bound_in_session_and_fixed_greeter(self):
        match = re.search(r"\*\*([A-Za-z]+(?:\+[A-Za-z]+)+) turns the screen reader on and off\*\*", GUIDE)
        self.assertIsNotNone(match, "guide no longer names the screen-reader shortcut")
        chord = match.group(1)
        modifiers = {"Super": "W", "Alt": "A", "Ctrl": "C", "Shift": "S"}
        parts = chord.split("+")
        combo = "-".join([modifiers[part] for part in parts[:-1]] + [parts[-1].lower()])

        session = read("src/shell/shell/session-config.c")
        keybinds = [line for line in session.splitlines() if f'key=\\"{combo}\\"' in line]
        self.assertEqual(len(keybinds), 1, f"session-config.c has no unique {combo} binding")
        keybind = keybinds[0]
        self.assertIn('allowWhenLocked=\\"yes\\"', keybind)
        self.assertIn('command=\\"andesite-session screen-reader\\"', keybind)
        self.assertIn("<screenReader>%s</screenReader>", session)
        self.assertIn('yes("screen-reader")', session)

        rc = ET.fromstring(read("src/shell/greeter/labwc/rc.xml"))
        binds = [kb for kb in rc.findall("./keyboard/keybind") if kb.get("key") == combo]
        self.assertEqual(len(binds), 1, f"greeter rc.xml has no unique {combo} binding")
        action = binds[0].find("action")
        self.assertIsNotNone(action)
        self.assertEqual(action.get("name"), "Execute")
        self.assertEqual(action.get("command"), "andesite-session screen-reader")
        self.assertEqual(rc.findtext("./keyboard/screenReader"), "yes")

    def test_labwc_patch_provides_the_keyboard_monitor_service(self):
        interface = re.search(r"over D-Bus for `([^`]+)`", GUIDE_FLAT)
        manager = re.search(r"listens on the bus name `([^`]+)`", GUIDE_FLAT)
        orca = re.search(r"Orca's own bus name, `([^`]+)`", GUIDE_FLAT)
        package = re.search(r"labwc has a patch for this in `([^`]+)`", GUIDE_FLAT)
        self.assertIsNotNone(interface)
        self.assertIsNotNone(manager)
        self.assertIsNotNone(orca)
        self.assertIsNotNone(package)

        directory = TOP / package.group(1)
        patches = sorted(directory.glob("*.patch"))
        self.assertTrue(patches, f"no labwc patch in {directory}")
        patch = "\n".join(path.read_text() for path in patches)
        self.assertRegex(patch, rf'#define\s+A11Y_INTERFACE\s+"{re.escape(interface.group(1))}"')
        self.assertRegex(patch, rf'#define\s+A11Y_NAME\s+"{re.escape(manager.group(1))}"')
        self.assertRegex(patch, rf'#define\s+A11Y_CLIENT\s+"{re.escape(orca.group(1))}"')
        self.assertIn('"screenReader.keyboard"', patch)
        self.assertIn("rc.kb_screen_reader", patch)
        self.assertIn("<keyboard><screenReader>", patch)
        self.assertIn("!server.session_lock_manager->locked", patch)

    def test_settings_switch_is_gated_on_orca(self):
        match = re.search(r"switch in Settings, under Look; it is shown when (\w+) is installed", GUIDE_FLAT)
        self.assertIsNotNone(match, "guide no longer describes the Settings switch condition")
        program = match.group(1).lower()
        source = read("src/shell/settings/page-look.c")
        switch = re.search(
            r'g_autofree char \*(\w+) = g_find_program_in_path\("([^"]+)"\);\s*'
            r"if \(\1\)\s*row_switch\(([^;]*)\);",
            source,
        )
        self.assertIsNotNone(switch, "Settings screen-reader switch is no longer conditional on Orca")
        self.assertEqual(switch.group(2), program)
        arguments = switch.group(3)
        self.assertIn('"Screen reader"', arguments)
        self.assertIn('"screen-reader"', arguments)
        self.assertIn("Super+Alt+S", arguments)

    def test_installer_carries_screen_reader_choice(self):
        match = re.search(r"text installer reads `SCREEN_READER=([a-z]+)` from its answer file", GUIDE_FLAT)
        self.assertIsNotNone(match, "guide no longer names the SCREEN_READER answer")
        value = match.group(1)
        script = read("src/installer/andesite-install")

        keys = re.search(r'ANSWER_KEYS="([^"]*)"', script, re.S)
        self.assertIsNotNone(keys)
        self.assertIn("SCREEN_READER", keys.group(1).split())
        self.assertRegex(script, r"(?m)^SCREEN_READER=no\b")
        self.assertRegex(script, r'\[\[ \$SCREEN_READER == @\(yes\|no\) \]\] \|\| echo "SCREEN_READER must be yes or no"')

        desktop = script.index("if [[ $PROFILE == desktop ]]; then")
        login = script.index("/var/lib/greeter/config/glib-2.0/settings")
        user = script.index("/home/$USER_NAME/.config/glib-2.0/settings")
        self.assertLess(desktop, login)
        self.assertLess(desktop, user)
        self.assertRegex(
            script,
            rf"if \[\[ \$PROFILE == desktop \]\]; then\s+"
            rf"if \[\[ \$SCREEN_READER == {re.escape(value)} \]\]; then\s+"
            r"g=\$T/var/lib/greeter/config/glib-2\.0/settings",
        )
        self.assertIn("write_target \"$g/keyfile\" $'[org/andesite/desktop]\\nscreen-reader=true\\n'", script)
        self.assertIn("in_target chown -R greeter: /var/lib/greeter", script)
        self.assertRegex(
            script,
            rf'\[\[ \$SCREEN_READER != {re.escape(value)} \]\] \|\| text\+="screen-reader=true"',
        )

        installer = read("src/shell/setup/installer.c")
        self.assertIn('"SCREEN_READER"', installer)
        self.assertIn('"screen-reader"', installer)
        assistant = read("src/shell/setup/assistant.c")
        self.assertIn('"screen-reader"', assistant)

    def test_accessibility_runner_matches_guide(self):
        match = re.search(r"`sudo (tests/accessibility/run) BUILD`", GUIDE_FLAT)
        self.assertIsNotNone(match, "guide no longer names tests/accessibility/run")
        runner = TOP / match.group(1)
        self.assertTrue(runner.is_file())
        self.assertTrue(os.access(runner, os.X_OK))
        script = runner.read_text()
        self.assertRegex(script, r'add_argument\("build",\s*type=Path\)')
        self.assertRegex(script, r'add_argument\("-k",\s*default=""\)')
        self.assertRegex(script, r'add_argument\("--tree",\s*action="store_true"\)')

        screens = re.search(r"It starts (.+?), then reads each screen as a screen reader does\.", GUIDE_FLAT)
        self.assertIsNotNone(screens)
        for label in (
            "Calculator", "Image Viewer", "System Monitor", "Text Editor", "Files",
            "Settings", "Software", "the Web Browser", "the live welcome window",
            "both setup flows", "the login screen", "the shell in both desktop styles",
        ):
            self.assertIn(label, screens.group(1))
        for path in (
            "apps/andesite-calculator", "apps/andesite-image-viewer", "apps/andesite-monitor",
            "apps/andesite-editor", "files/andesite-files", "settings/andesite-settings",
            "software/andesite-software", "browser/andesite-browser", "setup/andesite-welcome",
            "setup/andesite-setup", "setup/andesite-installer", "greeter/andesite-greeter",
            "shell/andesite-shell", "shell/andesite-session",
        ):
            self.assertIn(path, script)
        groups = script.split("GROUPS = [", 1)[1].split("]", 1)[0]
        for name in ("shell", "dock", "reader"):
            self.assertRegex(groups, rf"\b{name}\b")

        part = re.search(r"The `([a-z_]+)` part checks when", GUIDE_FLAT)
        self.assertIsNotNone(part, "guide no longer names the reader part")
        part = part.group(1)
        self.assertRegex(script, rf"(?m)^def {re.escape(part)}\(")
        self.assertRegex(groups, rf"\b{re.escape(part)}\b")
        reader = function_source(script, part)
        for text in (
            "screen reader: waits until the compositor offers its keys",
            "screen reader: comes back after a crash",
            "screen reader: stays when a part of the sound ends",
            "screen reader: stays away when it was told to quit",
            "screen reader: ends even when it hangs",
            "screen reader: says so when it is not installed",
            "org.freedesktop.a11y.Manager",
            "screen-reader=true",
            '"orca"', '"pipewire"', '"wireplumber"',
        ):
            self.assertIn(text, reader)

        self.assertIn('press("Apply")', script)
        self.assertIn("the area chooser explains its keys", script)
        self.assertIn("test_andesited.with_users()", script)

    def test_boot_runner_matches_guide_commands_and_paths(self):
        runner = TOP / "tests/boot/run"
        self.assertTrue(runner.is_file())
        self.assertTrue(os.access(runner, os.X_OK))
        script = runner.read_text()

        commands = []
        for block in re.findall(r"```sh\s*\n(.*?)```", GUIDE, re.S):
            for line in block.splitlines():
                if line.strip().startswith("tests/boot/run "):
                    commands.append(shlex.split(line.strip()))
        self.assertEqual(len(commands), 2)
        names = set()
        for argv in commands:
            self.assertEqual(argv[0], "tests/boot/run")
            self.assertIn("--require-all", argv)
            self.assertIn("-k", argv)
            names.add(argv[argv.index("-k") + 1])
        self.assertEqual(names, {"screen_reader", "first_start"})

        tree = ast.parse(script)
        registered = {}
        for node in tree.body:
            if isinstance(node, ast.FunctionDef):
                for decorator in node.decorator_list:
                    if isinstance(decorator, ast.Call) and isinstance(decorator.func, ast.Name) \
                            and decorator.func.id == "test":
                        registered[node.name] = [ast.literal_eval(arg) for arg in decorator.args]
        for name in sorted(names):
            self.assertIn(name, registered, f"boot test {name} is not registered")
            self.assertIn("desktop", registered[name], f"boot test {name} does not require a desktop image")

        self.assertRegex(script, r'add_argument\("-k",\s*default=""')
        self.assertRegex(script, r'add_argument\("--require-all",\s*action="store_true"')
        self.assertRegex(
            script,
            r"if a\.require_all and skipped:\s+print\([^\n]*desktop image[^\n]*\n\s+return 1",
        )

        path_match = re.search(r"`(build/test/boot/([a-z_]+)/speech\.wav)`", GUIDE_FLAT)
        self.assertIsNotNone(path_match, "guide no longer names the live recording path")
        self.assertEqual(path_match.group(2), "screen_reader")
        self.assertEqual(path_match.group(1), "build/test/boot/screen_reader/speech.wav")
        self.assertIn('os.environ.get("ANDESITE_BUILD", TOP / "build")', script)
        self.assertIn('OUT = BUILD / "test/boot"', script)
        self.assertIn("fn(ctx, OUT / name)", script)

        live = function_source(script, "screen_reader")
        self.assertIn('Path(work) / "speech.wav"', live)
        self.assertIn('vm.key("meta_l", "alt", "s")', live)
        self.assertIn('vm.key("tab")', live)
        self.assertIn("reader-runs", live)

        installed = function_source(script, "first_start")
        self.assertIn('vm.key("meta_l", "alt", "s")', installed)
        self.assertIn('vm.key("insert", "t")', installed)
        self.assertIn('check_reader_output(vm, Path(tmp) / "probe.wav", tell_time, tell_time, discard=True)', installed)
        recording = installed.index("check_reader_output(")
        before_recording = installed[:recording]
        password_entry = before_recording.rindex('vm.type(PASSWORD + "\\n")')
        check_before = before_recording.rindex("check_first_start_desktop(vm)")
        self.assertLess(password_entry, check_before)
        self.assertIn("audio did not settle before the reader action", function_source(script, "check_reader_output"))
        check_desktop = function_source(script, "check_first_start_desktop")
        self.assertIn("gsettings get org.andesite.desktop screen-reader", check_desktop)
        self.assertIn('"orca-running"', check_desktop)
        self.assertIn('"screen-reader=true"', check_desktop)

    def test_reader_output_tests_cover_simulated_recording_logic(self):
        makefile = read("Makefile")
        target = re.search(r"(?ms)^test-boot-tools:\n(?P<body>(?:\t.*\n)+)", makefile)
        self.assertIsNotNone(target)
        self.assertIn("tests/boot/test_reader_output.py", target.group("body"))

        source = read("tests/boot/test_reader_output.py")
        methods = {node.name for node in ast.walk(ast.parse(source)) if isinstance(node, ast.FunctionDef)}
        for name in (
            "test_live_boot_sound_cannot_pass_a_silent_reader",
            "test_installed_probe_is_only_after_login_and_user_check",
            "test_new_pcm_is_scanned_in_bounded_reads",
            "test_late_quiet_baseline_still_gets_a_full_response_window",
            "test_baseline_that_never_settles_has_its_own_timeout",
            "test_capture_stop_failure_does_not_mask_original_probe_failure",
        ):
            self.assertIn(name, methods)
        self.assertIn('"no sound"', source)
        self.assertIn("discard=True", source)

    def test_package_roles_table_matches_recipes(self):
        section = GUIDE.split("## How speech works", 1)[1]
        roles = {}
        for line in section.splitlines():
            if not line.startswith("|"):
                continue
            cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
            if len(cells) != 2 or cells[0] == "Part" or set(cells[0]) <= set("-: "):
                continue
            packages = frozenset(package.strip() for package in cells[0].split(",") if package.strip())
            roles[packages] = cells[1]

        expected = {
            frozenset({"at-spi2-core"}),
            frozenset({"orca"}),
            frozenset({"gtk3"}),
            frozenset({"python-gobject", "python-cairo", "python-dasbus"}),
            frozenset({"gobject-introspection", "gobject-typelibs"}),
            frozenset({"speech-dispatcher", "dotconf", "libsndfile", "espeak-ng", "sonic"}),
        }
        self.assertEqual(set(roles), expected)
        for package in sorted(set().union(*expected)):
            self.assertTrue((PACKAGES / package / "recipe.sh").is_file(), f"table package {package} has no recipe")

        atspi_role = roles[frozenset({"at-spi2-core"})]
        self.assertIn("org.gnome.desktop.a11y.applications", atspi_role)
        self.assertIn("screen-reader-enabled", atspi_role)
        session = read("src/shell/shell/session.c")
        self.assertIn('"org.gnome.desktop.a11y.applications"', session)
        self.assertIn('"screen-reader-enabled"', session)

        orca_deps = recipe_array("orca", "depends")
        for package in (
            "python", "python-gobject", "python-cairo", "python-dasbus",
            "at-spi2-core", "gtk3", "speech-dispatcher",
        ):
            self.assertIn(package, orca_deps)

        gtk3_patches = sorted((PACKAGES / "gtk3").glob("*.patch"))
        self.assertTrue(gtk3_patches, "gtk3 has no accessibility patch")
        gtk3_patch = "\n".join(path.read_text() for path in gtk3_patches)
        self.assertIn("atk_bridge_adaptor_init", gtk3_patch)
        self.assertIn("GDK_WINDOWING_WAYLAND", gtk3_patch)
        gtk3_recipe = recipe("gtk3")
        self.assertIn("-Dx11_backend=false", gtk3_recipe)
        self.assertIn("-Dwayland_backend=true", gtk3_recipe)

        for package in ("python-gobject", "python-cairo", "python-dasbus"):
            self.assertIn("python", recipe_array(package, "depends"))
        self.assertIn("python-cairo", recipe_array("python-gobject", "depends"))
        self.assertIn("gobject-typelibs", recipe_array("python-gobject", "depends"))
        self.assertIn("python-gobject", recipe_array("python-dasbus", "depends"))

        gobject_role = roles[frozenset({"gobject-introspection", "gobject-typelibs"})]
        self.assertIn("libharfbuzz-gobject", gobject_role)
        self.assertIn("gobject-girs", gobject_role)
        typelibs = recipe("gobject-typelibs")
        self.assertIn("gobject-girs", recipe_array("gobject-typelibs", "subpackages"))
        self.assertIn("cp -a lib/girepository-1.0 \"$PKG/usr/lib/\"", typelibs)
        self.assertIn("cp -a share/gir-1.0 \"$PKG/usr/share/\"", typelibs)
        self.assertIn("cp -a lib/libharfbuzz-gobject.so.0* \"$PKG/usr/lib/\"", typelibs)
        self.assertRegex(
            typelibs,
            r'package_gobject_girs\(\)\s*\{\s*mkdir -p "\$SUBPKG/usr"\s+mv "\$PKG/usr/share" "\$SUBPKG/usr/"',
        )

        voice_deps = recipe_array("speech-dispatcher", "depends")
        for package in ("dotconf", "libsndfile", "espeak-ng", "pipewire"):
            self.assertIn(package, voice_deps)
        speech = recipe("speech-dispatcher")
        self.assertIn("--with-espeak-ng", speech)
        self.assertIn("--with-pipewire", speech)
        self.assertIn("sonic", recipe_array("espeak-ng", "depends"))

    def test_introspection_disabled_and_glib_python_runtime_dependency(self):
        match = re.search(r"The recipes of ([a-z0-9, \-]+?) turn introspection off", GUIDE_FLAT)
        self.assertIsNotNone(match, "guide no longer names the introspection-disabled recipes")
        names = [name.strip() for name in re.split(r",| and ", match.group(1)) if name.strip()]
        self.assertEqual(set(names), {"glib", "harfbuzz", "pango", "gdk-pixbuf"})
        for name in names:
            text = recipe(name)
            self.assertRegex(text, r"-Dintrospection=disabled\b", f"{name} no longer disables introspection")
            self.assertNotIn("gobject-introspection", recipe_array(name, "makedepends"))
            self.assertNotIn("gobject-girs", recipe_array(name, "makedepends"))

        runtime = re.search(r"(\w+) still needs Python at run time for its installed helper scripts, such as `([^`]+)`", GUIDE_FLAT)
        self.assertIsNotNone(runtime, "guide no longer states glib's Python runtime dependency")
        package, helper = runtime.groups()
        self.assertEqual(package, "glib")
        self.assertIn("python", recipe_array(package, "depends"))
        self.assertIn(helper, GUIDE)

    def test_gobject_typelibs_versions_match_recipes_and_build_checks_them(self):
        typelibs = recipe("gobject-typelibs")
        versions = {name: recipe_version(name) for name in ("glib", "harfbuzz", "pango", "gdk-pixbuf")}
        self.assertEqual(recipe_version("gobject-typelibs"), versions["glib"])
        for variable, package in (("_harfbuzz", "harfbuzz"), ("_pango", "pango"), ("_pixbuf", "gdk-pixbuf")):
            match = re.search(rf"\b{re.escape(variable)}=([^\s]+)", typelibs)
            self.assertIsNotNone(match, f"gobject-typelibs has no {variable}")
            self.assertEqual(match.group(1), versions[package])

        self.assertRegex(typelibs, r'have=\$\(pkg-config --modversion "\$module"\)')
        self.assertRegex(
            typelibs,
            r'if \[ "\$have" != "\$want" \]; then\s+echo "[^"]*\$module[^"]*\$want[^"]*"\s+return 1',
        )
        self.assertIn("-Dintrospection=enabled", typelibs)
        for module, variable in (
            ("glib-2.0", "$version"),
            ("harfbuzz", "$_harfbuzz"),
            ("pango", "$_pango"),
            ("gdk-pixbuf-2.0", "$_pixbuf"),
        ):
            self.assertIn(f'lib {module} "{variable}"', typelibs)


if __name__ == "__main__":
    unittest.main()
