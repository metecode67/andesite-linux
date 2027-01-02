"""Files must be registered for trash: URIs, not only for folders."""
import configparser
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
DESKTOP = TOP / "src/shell/files/org.andesite.Files.desktop"
DESKTOP_ID = DESKTOP.name
SOURCE = TOP / "src/shell/files/main.c"
PRGNAME_CALL = re.compile(r"\bg_set_prgname\s*\(")

PROBE = r"""
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    if (strcmp(argv[1], "scheme") == 0) {
        g_autoptr(GAppInfo) info = g_app_info_get_default_for_uri_scheme("trash");
        printf("%s\n", info ? g_app_info_get_id(info) : "(null)");
    } else if (strcmp(argv[1], "type") == 0) {
        g_autoptr(GAppInfo) info = g_app_info_get_default_for_type("inode/directory", FALSE);
        printf("%s\n", info ? g_app_info_get_id(info) : "(null)");
    } else if (strcmp(argv[1], "all") == 0) {
        GList *apps = g_app_info_get_all_for_type("x-scheme-handler/trash");
        for (GList *l = apps; l; l = l->next)
            printf("%s\n", g_app_info_get_id(l->data));
        g_list_free_full(apps, g_object_unref);
    } else {
        return 2;
    }
    return 0;
}
"""


class FilesDesktop(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-files-desktop.")
        root = Path(cls.tmp.name)
        source = root / "probe.c"
        source.write_text(PROBE)
        cls.binary = root / "probe"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-o", str(cls.binary),
                        str(source), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def isolated_env(self, root):
        data = root / "data"
        config = root / "config"
        applications = data / "applications"
        applications.mkdir(parents=True, exist_ok=True)
        config.mkdir(exist_ok=True)
        bin_dir = root / "bin"
        bin_dir.mkdir(exist_ok=True)
        executable = bin_dir / "andesite-files"
        if not executable.exists():
            executable.write_text("#!/bin/sh\nexit 0\n")
            executable.chmod(0o755)
        shutil.copyfile(DESKTOP, applications / DESKTOP_ID)
        desktop = configparser.ConfigParser(interpolation=None)
        desktop.read(DESKTOP)
        mime_types = [item for item in desktop["Desktop Entry"]["MimeType"].strip(";").split(";") if item]
        (applications / "mimeinfo.cache").write_text(
            "[MIME Cache]\n" + "".join(f"{mime}={DESKTOP_ID};\n" for mime in sorted(set(mime_types))))
        return dict(os.environ, XDG_DATA_HOME=str(data), XDG_DATA_DIRS=str(data),
                    XDG_CONFIG_HOME=str(config), XDG_CONFIG_DIRS=str(config),
                    XDG_CURRENT_DESKTOP="", GSETTINGS_BACKEND="memory",
                    PATH=str(bin_dir) + os.pathsep + os.environ.get("PATH", ""))

    def probe(self, root, mode):
        result = subprocess.run([str(self.binary), mode], env=self.isolated_env(root),
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout.splitlines()

    def test_trash_uri_scheme_resolves_to_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.assertEqual(self.probe(root, "scheme"), [DESKTOP_ID])

    def test_trash_scheme_is_recommended_and_folders_still_resolve(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.assertIn(DESKTOP_ID, self.probe(root, "all"))
            self.assertEqual(self.probe(root, "type"), [DESKTOP_ID])

    def test_desktop_entry_startup_notification_matches_exec(self):
        desktop = configparser.ConfigParser(interpolation=None, strict=True)
        desktop.optionxform = str  # desktop-entry keys are case-sensitive
        desktop.read(DESKTOP, encoding="utf-8")
        entry = desktop["Desktop Entry"]
        self.assertEqual(entry.get("StartupNotify"), "true")
        executable = shlex.split(entry["Exec"])[0].rsplit("/", 1)[-1]
        self.assertEqual(entry.get("StartupWMClass"), executable,
                         "StartupWMClass must match the X11 WM_CLASS of andesite-files")

    def test_main_does_not_override_gtk_prgname(self):
        self.assertIsNone(PRGNAME_CALL.search(SOURCE.read_text(encoding="utf-8")),
                          "g_set_prgname() would change the X11 WM_CLASS derived from the executable")

    def test_desktop_actions_match_declared_names_and_exec(self):
        desktop = configparser.ConfigParser(interpolation=None, strict=True)
        desktop.optionxform = str  # desktop-entry keys are case-sensitive
        desktop.read(DESKTOP, encoding="utf-8")
        entry = desktop["Desktop Entry"]
        binary = "andesite-files"

        main_exec = shlex.split(entry["Exec"])
        self.assertEqual(main_exec[0], binary)
        self.assertEqual(main_exec[1:], ["%U"])

        actions = [name for name in entry["Actions"].strip(";").split(";") if name]
        self.assertEqual(set(actions), {"home", "trash"})
        self.assertEqual(len(actions), len(set(actions)), "duplicate desktop action identifier")
        sections = {section for section in desktop.sections() if section.startswith("Desktop Action ")}
        self.assertEqual(sections, {f"Desktop Action {name}" for name in actions})

        for name in actions:
            action = desktop[f"Desktop Action {name}"]
            self.assertIn("Name", action)
            self.assertIn("Exec", action)
            self.assertTrue(action["Name"].strip())
            argv = shlex.split(action["Exec"])
            self.assertEqual(argv[0], binary)
            if name == "trash":
                self.assertEqual(argv[1:], ["trash:"])
            elif name == "home":
                self.assertEqual(argv[1:], [])
            self.assertNotIn("%", action["Exec"])


if __name__ == "__main__":
    unittest.main()
