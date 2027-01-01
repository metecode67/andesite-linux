"""Exercise desktop-brightness against a temporary sysfs fixture."""
import os
from pathlib import Path
import pwd
import subprocess
import tempfile
import unittest


TILING = Path(__file__).resolve().parents[2] / "packages/desktop-tiling"
SCRIPT = TILING / "bin/desktop-brightness"


class TilingBrightness(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-brightness.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.root.chmod(0o755)
        self.backlight = self.root / "backlight"
        self.backlight.mkdir(mode=0o755)
        self.bin = self.root / "bin"
        self.bin.mkdir(mode=0o755)
        self.out = self.root / "out"
        self.out.mkdir()
        self.out.chmod(0o777)
        self.output = self.out / "notifications"
        self.stub("notify-send", 'printf "%s\\n" "$*" >> "$OUT"')
        # Redirect the hard-coded sysfs directory to the fixture.
        self.script = self.root / "desktop-brightness"
        self.script.write_text(SCRIPT.read_text().replace("/sys/class/backlight", str(self.backlight)))
        self.script.chmod(0o755)

    def stub(self, name, body):
        path = self.bin / name
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o755)

    def add_device(self, name, maximum, brightness, brightness_mode=0o644):
        d = self.backlight / name
        d.mkdir(mode=0o755)
        (d / "max_brightness").write_text(f"{maximum}\n")
        b = d / "brightness"
        b.write_text(f"{brightness}\n")
        b.chmod(brightness_mode)
        return d

    def run_script(self, *args, unprivileged=False, path=None):
        if path is None:
            path = f"{self.bin}:/usr/bin:/bin"
        env = dict(os.environ, PATH=path, OUT=str(self.output))
        kwargs = {}
        if unprivileged and os.geteuid() == 0:
            nobody = pwd.getpwnam("nobody")
            kwargs = dict(user=nobody.pw_uid, group=nobody.pw_gid, extra_groups=[])
        result = subprocess.run(["/bin/sh", str(self.script), *args], env=env, cwd=self.root,
                                capture_output=True, text=True, timeout=10, **kwargs)
        notifications = self.output.read_text() if self.output.exists() else ""
        return result, notifications

    def test_invalid_arguments_fail_before_probing_devices(self):
        for args in ((), ("bogus",), ("up", "extra")):
            with self.subTest(args=args):
                result, notifications = self.run_script(*args)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn("usage: desktop-brightness up|down", result.stderr)
                self.assertEqual(notifications, "")

    def test_no_backlight_reports_and_succeeds(self):
        result, notifications = self.run_script("up")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("No adjustable backlight", notifications)

    def test_skips_entries_without_brightness_and_uses_a_usable_one(self):
        (self.backlight / "acpi_video0").mkdir(mode=0o755)
        d = self.add_device("intel_backlight", 1000, 100)
        result, notifications = self.run_script("up")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((d / "brightness").read_text(), "150\n")
        self.assertIn("Brightness 15%", notifications)

    def test_repeated_keys_need_only_the_notification_helper(self):
        d = self.add_device("intel_backlight", 1000, 100)
        # Preserve the previous reader's handling of final newlines.
        (d / "max_brightness").write_text("1000")
        (d / "brightness").write_text("100\n\n")
        for direction, expected in (("up", 150), ("up", 200), ("down", 150)):
            with self.subTest(direction=direction, expected=expected):
                result, notifications = self.run_script(direction, path=str(self.bin))
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual((d / "brightness").read_text(), f"{expected}\n")
                self.assertIn(f"Brightness {expected // 10}%", notifications.splitlines()[-1])

    def test_malformed_attribute_never_updates_brightness(self):
        d = self.add_device("intel_backlight", 1000, 100)
        for attr, value, message in (("max_brightness", "1000\njunk", "backlight settings"),
                                     ("brightness", "100\n200\n", "brightness"),
                                     ("brightness", "", "brightness")):
            with self.subTest(attr=attr, value=value):
                (d / "max_brightness").write_text("1000\n")
                (d / "brightness").write_text("100\n")
                (d / attr).write_text(value)
                original = (d / "brightness").read_bytes()
                result, notifications = self.run_script("up")
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn(f"Cannot read the {message}", notifications.splitlines()[-1])
                self.assertEqual((d / "brightness").read_bytes(), original)

    def test_write_failure_is_reported(self):
        d = self.add_device("intel_backlight", 1000, 500, brightness_mode=0o444)
        result, notifications = self.run_script("up", unprivileged=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn("Cannot change the brightness", notifications)
        self.assertEqual((d / "brightness").read_text(), "500\n")


if __name__ == "__main__":
    unittest.main()
