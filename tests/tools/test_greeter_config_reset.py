"""The greeter must replace its persistent labwc config with the shipped files."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


GREETER = Path(__file__).resolve().parents[2] / "src/shell/greeter"


class GreeterConfigReset(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-greeter-config.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.home = self.root / "home"
        self.home.mkdir()
        self.runtime = self.root / "runtime"
        self.runtime.mkdir(mode=0o700)
        self.calls = self.root / "calls"
        self.stub("gpu-check", "#!/bin/sh\nexit 0\n")
        self.stub("dbus-run-session", '#!/bin/sh\n[ "$1" = -- ] || exit 2\nshift\nexec "$@"\n')
        self.stub("andesite-session", '#!/bin/sh\nprintf "%s\\n" "$@" >"$CALLS"\nexit "${PROGRAM_STATUS:-0}"\n')
        self.stub("labwc", '#!/bin/sh\n[ "$3" = -S ] || exit 2\nsh -c "$4"\nexit "${DISPLAY_STATUS:-0}"\n')
        shutil.copy2(GREETER / "greeter-session-run", self.bin / "greeter-session-run")
        (self.bin / "greeter-session-run").chmod(0o755)
        self.env = dict(os.environ, PATH=f"{self.bin}:/usr/bin:/bin",
                        XDG_RUNTIME_DIR=str(self.runtime), CALLS=str(self.calls))
        for key in ("PROGRAM_STATUS", "DISPLAY_STATUS"):
            self.env.pop(key, None)

    def stub(self, name, script):
        path = self.bin / name
        path.write_text(script)
        path.chmod(0o755)

    def script(self, *replacements):
        source = (GREETER / "greeter-session").read_text()
        source = source.replace("/usr/lib/andesite/", f"{self.bin}/")
        for old, new in replacements:
            source = source.replace(old, new)
        source = source.replace("/var/lib/greeter/", f"{self.home}/")
        path = self.root / "greeter-session"
        path.write_text(source)
        return path

    def run_script(self, script, **env):
        return subprocess.run(["sh", str(script)], env=dict(self.env, **env),
                              capture_output=True, text=True, timeout=5)

    def test_stale_labwc_files_are_removed_and_shipped_files_are_fresh(self):
        config = self.home / "config/labwc"
        config.mkdir(parents=True)
        (config / "autostart").write_text("echo stale\n")
        (config / "old-rc.xml").write_text("stale\n")
        (config / "rc.xml").write_text("old rc\n")
        (config / "environment").write_text("XKB_DEFAULT_LAYOUT=de\n")
        script = self.script(("/usr/share/andesite/greeter/", f"{GREETER}/"))
        result = self.run_script(script)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(sorted(p.name for p in config.iterdir()), ["menu.xml", "rc.xml"])
        self.assertEqual((config / "rc.xml").read_text(), (GREETER / "labwc/rc.xml").read_text())
        self.assertEqual((config / "menu.xml").read_text(), (GREETER / "labwc/menu.xml").read_text())
        self.assertFalse((config / "environment").exists())
        self.assertEqual(self.calls.read_text().splitlines(), ["greeter", "/usr/bin/andesite-greeter"])
        self.assertEqual(list(self.runtime.iterdir()), [])

    def test_failed_config_copy_stops_before_the_compositor(self):
        empty = self.root / "missing-labwc"
        empty.mkdir()
        script = self.script(("/usr/share/andesite/greeter/", f"{empty}/"))
        result = self.run_script(script)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.calls.exists(), "labwc started after the config copy failed")
        self.assertFalse((self.home / "config/labwc/rc.xml").exists())
        self.assertEqual(list(self.runtime.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
