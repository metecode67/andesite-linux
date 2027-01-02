"""Focused checks for andesite-greeter packaging, its install hook and tmpfiles.

The greeter files are split out of packages/andesite-shell/recipe.sh into the
andesite-greeter subpackage. Its install hook must create the locked greeter
account and enable the installed greeter service on first install, and its
tmpfiles rules must create the private greeter directories, log directory and
icon directory with the modes and owners those programs use.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/andesite-shell"
GREETER = TOP / "src/shell/greeter"
SETUP = TOP / "src/shell/setup"

PACKAGED_GREETER_FILES = {
    "usr/bin/andesite-greeter",
    "usr/bin/andesite-sessiond",
    "usr/bin/andesite-setup",
    "usr/lib/andesite/greeter-session",
    "usr/lib/andesite/greeter-session-run",
    "usr/lib/dinit.d/greeter",
    "usr/lib/tmpfiles.d/greeter.conf",
    "usr/share/andesite/greeter/labwc",
}

EXPECTED_TMPFILES = {
    "/var/lib/greeter": ("d", "0700", "greeter", "greeter"),
    "/var/lib/greeter/config": ("d", "0700", "greeter", "greeter"),
    "/var/lib/greeter/cache": ("d", "0700", "greeter", "greeter"),
    "/var/log/andesite": ("d", "0755", "root", "root"),
    "/var/lib/andesite/icons": ("d", "0755", "root", "root"),
}

EXPECTED_SYSUSER_ARGS = [
    "greeter", "96", "/var/lib/greeter", "Login screen",
    "video", "input", "render", "seat", "audio",
]


def read_lines(path):
    return path.read_text().splitlines() if path.exists() else []


class GreeterPackaging(unittest.TestCase):
    def run_recipe(self, body):
        result = subprocess.run(
            ["bash", "-eu", "-c", '. "$RECIPE/recipe.sh"\n' + body],
            env={**os.environ, "DISTRO_VERSION": "test", "RECIPE": str(PACKAGE)},
            capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout.splitlines()

    def test_greeter_subpackage_ships_service_tmpfiles_session_and_binaries(self):
        lines = self.run_recipe(r'''
printf 'subpackage %s\n' "${subpackages[@]}"
give() { printf 'file %s\n' "$@"; }
package_andesite_greeter
''')
        subpackages = [line.split(" ", 1)[1] for line in lines if line.startswith("subpackage ")]
        files = [line.split(" ", 1)[1] for line in lines if line.startswith("file ")]
        self.assertIn("andesite-greeter", subpackages)
        self.assertEqual(len(files), len(set(files)), "duplicate path in package_andesite_greeter")
        self.assertEqual(set(files), PACKAGED_GREETER_FILES)

    def test_install_sources_map_to_the_packaged_paths(self):
        for name in ("greeter.service", "greeter.tmpfiles", "greeter-session", "greeter-session-run"):
            self.assertTrue((GREETER / name).is_file(), name)
        greeter_meson = (GREETER / "meson.build").read_text()
        self.assertRegex(
            greeter_meson,
            r"install_data\(\s*'greeter\.service'\s*,\s*rename:\s*'greeter'\s*,"
            r"\s*install_dir:\s*libdir\s*/\s*'dinit\.d'\s*\)",
        )
        self.assertRegex(
            greeter_meson,
            r"install_data\(\s*'greeter\.tmpfiles'\s*,\s*rename:\s*'greeter\.conf'\s*,"
            r"\s*install_dir:\s*libdir\s*/\s*'tmpfiles\.d'\s*\)",
        )
        self.assertRegex(
            greeter_meson,
            r"install_data\(\s*'greeter-session'\s*,\s*'greeter-session-run'\s*,"
            r"\s*install_dir:\s*libdir\s*/\s*'andesite'",
        )
        self.assertRegex(
            greeter_meson,
            r"install_subdir\('labwc',\s*install_dir:\s*get_option\('datadir'\)\s*/\s*'andesite/greeter'\)",
        )
        for name in ("andesite-greeter", "andesite-sessiond"):
            self.assertRegex(
                greeter_meson,
                rf"(?s)executable\('{name}'(?:(?!\nexecutable\().)*?install:\s*true\)",
            )
        setup_meson = (SETUP / "meson.build").read_text()
        self.assertRegex(
            setup_meson,
            r"(?s)executable\('andesite-setup'(?:(?!\nexecutable\().)*?install:\s*true\)",
        )


class GreeterInstallHook(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-greeter-hook.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.calls = self.root / "calls"
        self.sysuser_log = self.root / "sysuser"
        self.service_log = self.root / "service"
        self.sysuser = self.bin / "sysuser"
        self.stub(self.sysuser, "sysuser", self.sysuser_log)
        self.stub(self.bin / "service", "service", self.service_log)

        source = (PACKAGE / "install-andesite-greeter.sh").read_text()
        self.assertIn("/usr/lib/andesite/sysuser", source)
        # Relocate only the installed absolute helper so the hook runs unprivileged.
        self.hook = self.root / "install-andesite-greeter.sh"
        self.hook.write_text(source.replace("/usr/lib/andesite/sysuser", str(self.sysuser)))
        # The stub directory is first; the hook itself needs only shell builtins.
        self.env = {
            **os.environ,
            "PATH": f"{self.bin}:/usr/bin:/bin",
            "CALLS": str(self.calls),
        }

    def stub(self, path, name, log):
        path.write_text(
            "#!/bin/sh\n"
            f"printf '%s\\n' '{name}' >>\"$CALLS\"\n"
            f"printf '%s\\n' \"$@\" >>\"{log}\"\n"
        )
        path.chmod(0o755)

    def run_hook(self, action):
        result = subprocess.run(
            ["/bin/sh", "-eu", "-c", '. "$1"; "$2"', "hook", str(self.hook), action],
            env=self.env, capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_post_install_creates_account_and_enables_greeter(self):
        self.run_hook("post_install")
        self.assertEqual(read_lines(self.calls), ["sysuser", "service"])
        self.assertEqual(read_lines(self.sysuser_log), EXPECTED_SYSUSER_ARGS)
        self.assertEqual(read_lines(self.service_log), ["enable", "greeter"])

    def test_post_upgrade_updates_account_without_reenabling_greeter(self):
        self.run_hook("post_upgrade")
        self.assertEqual(read_lines(self.calls), ["sysuser"])
        self.assertEqual(read_lines(self.sysuser_log), EXPECTED_SYSUSER_ARGS)
        self.assertEqual(read_lines(self.service_log), [])


class GreeterTmpfiles(unittest.TestCase):
    def test_tmpfiles_creates_directories_with_expected_modes_and_owners(self):
        lines = (GREETER / "greeter.tmpfiles").read_text().splitlines()
        rules = {}
        for line in lines:
            stripped = line.strip()
            if not stripped or stripped.startswith("#"):
                continue
            fields = stripped.split()
            self.assertEqual(len(fields), 6, line)
            kind, path, mode, user, group, age = fields
            self.assertTrue(path.startswith("/"), line)
            self.assertEqual(age, "-", line)
            self.assertNotIn(path, rules, f"duplicate tmpfiles rule for {path}")
            rules[path] = (kind, mode, user, group)
        self.assertEqual(rules, EXPECTED_TMPFILES)


if __name__ == "__main__":
    unittest.main()
