"""Exercise the desktop CI install step with inert apt/sudo traces (not apt itself)."""
import os
import re
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path

TOP = Path(__file__).resolve().parents[2]
UBUNTU_SOURCE = "/etc/apt/sources.list.d/ubuntu.sources"
PACKAGES = """
meson ninja-build pkg-config libudev-dev libcrypt-dev libglib2.0-dev libgtk-4-dev libadwaita-1-dev
libwireplumber-0.5-dev libgtk4-layer-shell-dev libgtk4-session-lock-dev libgtksourceview-5-dev
libwebkitgtk-6.0-dev libsqlite3-dev libegl-dev libgles-dev libgbm-dev libwayland-dev wayland-protocols
xvfb xauth dbus-daemon at-spi2-core labwc wlr-randr wtype pipewire-bin python3-gi python3-dbus tzdata
adwaita-icon-theme
""".split()


def install_script():
    workflow = (TOP / ".github/workflows/check.yml").read_text()
    desktop = workflow.split("\n  desktop:\n", 1)[1]
    desktop = re.split(r"\n  [A-Za-z0-9_-]+:\s*\n", desktop, maxsplit=1)[0]
    match = re.search(r"^      - name: Install tools\n        run: \|\n((?:^          [^\n]*\n)+)",
                      desktop, re.MULTILINE)
    if not match:
        raise AssertionError("desktop install step not found")
    return textwrap.dedent(match[1])


class DesktopAptSources(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "ubuntu.sources"
        self.source.write_text("Types: deb\nURIs: mirror+file:/fixture/mirrors\nSuites: resolute resolute-updates resolute-security\n"
                               "Components: main universe\nSigned-By: /fixture/keyring.gpg\n")
        fake = self.root / "bin/sudo"
        fake.parent.mkdir()
        fake.write_text("""#!/bin/bash
printf '%s\\0' "$@" >>"$TRACE"
printf '\\0' >>"$TRACE"
for arg in "$@"; do
    if [[ "$arg" = "$FAIL_PHASE" ]]; then exit 100; fi
done
exit 0
""")
        fake.chmod(0o755)
        self.trace = self.root / "trace"
        self.env = dict(os.environ, PATH=str(fake.parent), TRACE=str(self.trace), FAIL_PHASE="")
        self.script = install_script()
        self.assertLessEqual(self.script.count(UBUNTU_SOURCE), 1)
        self.assertEqual(self.script.count("sudo apt-get"), 2)
        self.assertNotIn("/usr/bin/apt-get", self.script)
        # Bind the one fixed runner source path to a generated private file;
        # every other command and option is the actual workflow step.
        self.script = self.script.replace(UBUNTU_SOURCE, str(self.source))

    def run_step(self, failure=""):
        return subprocess.run(["/bin/bash", "-e", "-o", "pipefail", "-c", self.script],
                              cwd=self.root, env=dict(self.env, FAIL_PHASE=failure),
                              text=True, capture_output=True, timeout=10)

    def calls(self):
        if not self.trace.exists():
            return []
        return [call.strip(b"\0").decode().split("\0") for call in self.trace.read_bytes().split(b"\0\0") if call]

    def argv(self, *args):
        return ["apt-get", "-o", "Dir::Etc::sourcelist=" + str(self.source),
                "-o", "Dir::Etc::sourceparts=/dev/null", *args]

    def test_both_operations_use_exact_same_signed_source_and_packages(self):
        before = self.source.read_bytes()
        result = self.run_step()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), [self.argv("update", "-q"),
                                        self.argv("install", "-qy", "--no-install-recommends", *PACKAGES)])
        self.assertEqual(self.source.read_bytes(), before)

    def test_update_failure_stops_before_install(self):
        result = self.run_step("update")
        self.assertEqual(result.returncode, 100)
        self.assertEqual(self.calls(), [self.argv("update", "-q")])

    def test_install_failure_is_fatal(self):
        result = self.run_step("install")
        self.assertEqual(result.returncode, 100)
        self.assertEqual(self.calls(), [self.argv("update", "-q"),
                                        self.argv("install", "-qy", "--no-install-recommends", *PACKAGES)])

    def test_missing_empty_or_nonregular_source_fails_closed(self):
        for kind in ("missing", "empty", "directory", "symlink"):
            with self.subTest(kind=kind):
                if self.source.is_dir():
                    self.source.rmdir()
                elif self.source.exists() or self.source.is_symlink():
                    self.source.unlink()
                if kind == "empty":
                    self.source.touch()
                elif kind == "directory":
                    self.source.mkdir()
                elif kind == "symlink":
                    other = self.root / "other.sources"
                    other.write_text("fixture\n")
                    self.source.symlink_to(other)
                result = self.run_step()
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.calls(), [])


if __name__ == "__main__":
    unittest.main()
