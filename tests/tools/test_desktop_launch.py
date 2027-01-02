"""Check the session launcher, status bar and mock runner without a compositor."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
RUN = TOP / "tests/mock/run"
TILING = TOP / "packages/desktop-tiling/bin/start-tiling"
MOCK_TOOLS = ("dbus-daemon", "gdbus", "glib-compile-schemas")


class DesktopLaunch(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.home = Path(scratch.name)
        self.env = dict(os.environ, HOME=scratch.name, PATH=f"{scratch.name}:{os.environ['PATH']}")
        for key in ("WAYLAND_DISPLAY", "SHELL_CMD", "MOCK_HOME"):
            self.env.pop(key, None)

    def stub(self, name, script):
        path = self.home / name
        path.write_text("#!/bin/sh\n" + script + "\n")
        path.chmod(0o755)

    def test_runner_usage(self):
        result = subprocess.run([RUN, "-m"], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 2)
        self.assertIn("BUILD_DIR PROGRAM", result.stderr)

    @unittest.skipUnless(importlib.util.find_spec("gi") and all(map(shutil.which, MOCK_TOOLS)),
                         "needs PyGObject, D-Bus and GLib tools")
    def test_mock_resolves_local_apps_and_keeps_private_state(self):
        build = self.home / "desktop build"
        (build / "files").mkdir(parents=True)
        self.stub("andesite-files", "exit 99")
        self.stub("desktop build/files/andesite-files", """
            set -eu
            test "$HOME" != "$OUTSIDE"
            test "$XDG_CONFIG_HOME" = "$HOME/.config"
            test "$XDG_DATA_HOME" = "$HOME/.local/share"
            test "$XDG_STATE_HOME" = "$HOME/.local/state"
            test "$XDG_CACHE_HOME" = "$HOME/.cache"
            test -z "${PIPEWIRE_REMOTE-}${PIPEWIRE_FD-}${PIPEWIRE_RUNTIME_DIR-}${WAYLAND_SOCKET-}"
            test -f "${XDG_DATA_DIRS%%:*}/applications/org.andesite.Files.desktop"
            echo "$HOME" >"$OUTSIDE/private-home"
        """)
        long_tmp = self.home / ("nested-" * 18)
        long_tmp.mkdir()
        self.env.update(OUTSIDE=str(self.home), TMPDIR=str(long_tmp), WAYLAND_SOCKET="12", PIPEWIRE_REMOTE="outside",
                        PIPEWIRE_FD="123", PIPEWIRE_RUNTIME_DIR=str(self.home))
        for name in ("DATA", "CACHE", "STATE", "CONFIG"):
            self.env[f"XDG_{name}_HOME"] = str(self.home)
        result = subprocess.run([RUN, "-m", build, "andesite-files"], env=self.env,
                                capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(Path((self.home / "private-home").read_text().strip()).exists())

    def test_tiling_status_network(self):
        binary = self.home / "network-block"
        fixture = Path(__file__).with_name("tiling_status_network.c")
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-o", binary, fixture],
                       check=True, timeout=30)
        for addresses, expected in (
                ([], "offline"), (["fe80::1", "::1"], "offline"),
                (["::", "ff02::1"], "offline"), (["down=fd00::1"], "offline"),
                (["lo=2001:db8::1"], "offline"), (["192.0.2.1"], "192.0.2.1"),
                (["2001:db8::1"], "2001:db8::1"), (["fe80::1", "fd00::2"], "fd00::2"),
                (["fd00::2", "2001:db8::1"], "fd00::2"),
                (["2001:db8::1", "192.0.2.1"], "192.0.2.1"),
                (["192.0.2.1", "2001:db8::1"], "192.0.2.1")):
            with self.subTest(addresses=addresses):
                block = json.loads(subprocess.check_output([binary, *addresses], timeout=5))
                self.assertEqual(block["name"], "network")
                self.assertIn(f">{expected}</span>", block["full_text"])

    def test_tiling_runtime_directory(self):
        runtime = self.home / "runtime with spaces"
        self.env.update(XDG_RUNTIME_DIR=str(runtime), XDG_STATE_HOME=str(self.home), WLR_BACKENDS="headless")
        self.stub("dbus-run-session", 'echo "$* $XDG_SESSION_TYPE $XDG_CURRENT_DESKTOP"')
        result = subprocess.run(["sh", TILING], env=self.env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(runtime.stat().st_mode & 0o777, 0o700)
        log = self.home / "andesite/desktop.log"
        self.assertEqual(log.read_text().strip(), "-- sway wayland sway")
        self.stub("id", f"echo {os.getuid() + 1}")
        result = subprocess.run(["sh", TILING], env=self.env, capture_output=True, text=True, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("belongs to somebody else", result.stderr)

    def test_tiling_empty_state_home_uses_home(self):
        runtime = self.home / "runtime"
        self.env.update(XDG_RUNTIME_DIR=str(runtime), XDG_STATE_HOME="", WLR_BACKENDS="headless")
        self.stub("dbus-run-session", 'echo "$* $XDG_SESSION_TYPE $XDG_CURRENT_DESKTOP"')
        result = subprocess.run(["sh", TILING], env=self.env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        log = self.home / ".local/state/andesite/desktop.log"
        self.assertEqual(log.read_text().strip(), "-- sway wayland sway")

    @unittest.skipUnless(importlib.util.find_spec("gi") and all(map(shutil.which, MOCK_TOOLS)),
                         "needs PyGObject, D-Bus and GLib tools")
    def test_mock_cleanup_kills_term_ignoring_background(self):
        env = dict(self.env, SHELL_CMD="trap '' TERM; while :; do sleep 1; done")
        result = subprocess.run([RUN, "-m", self.home, "true"], env=env,
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    @unittest.skipUnless(importlib.util.find_spec("gi") and all(map(shutil.which, MOCK_TOOLS)),
                         "needs PyGObject, D-Bus and GLib tools")
    def test_mock_cleanup_reaps_normal_background_promptly(self):
        env = dict(self.env, SHELL_CMD="sleep 60")
        result = subprocess.run([RUN, "-m", self.home, "true"], env=env,
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    @unittest.skipUnless(importlib.util.find_spec("gi") and all(map(shutil.which, MOCK_TOOLS)),
                         "needs PyGObject, D-Bus and GLib tools")
    def test_mock_is_ready_and_early_exits_fail(self):
        result = subprocess.run([RUN, "-m", self.home, "gdbus", "introspect", "--system",
                                 "--dest", "org.andesite.System1", "--object-path", "/org/andesite/System1"],
                                env=self.env, capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("interface org.andesite.System1.Locale", result.stdout)
        shot = self.home / "shot.png"
        self.stub("grim", 'touch "$1"')
        for code in (0, 7):
            result = subprocess.run([RUN, "-m", "-s", shot, "-w", "0.2", self.home,
                                     "sh", "-c", f"exit {code}"],
                                    env=self.env, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, code or 1, result.stderr)
            self.assertIn("program exited before screenshot", result.stderr)
            self.assertFalse(shot.exists())


if __name__ == "__main__":
    unittest.main()
