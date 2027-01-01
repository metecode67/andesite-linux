"""Drive the tiling session's real audio-key helper without a device or notification bus."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest


VOLUME = Path(__file__).resolve().parents[2] / "packages/desktop-tiling/bin/desktop-volume"


class DesktopVolume(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.notice = root / "notice"
        self.calls = root / "calls"
        self.awk_calls = root / "awk-calls"
        real_awk = shutil.which("awk")
        self.assertIsNotNone(real_awk)
        for name, body in {
            "wpctl": 'printf "%s\\n" "$*" >>"$CALLS"\n'
                     'if [ "$1" = get-volume ]; then printf "%s\\n" "$READING"; fi\n'
                     '[ "$1" != "$FAIL" ] || exit 17\n',
            "notify-send": 'printf "%s\\n" "$@" >"$NOTICE"\n',
            "pkill": 'exit 1\n',  # No running status bar, and never signal real processes.
            "awk": 'printf "awk\\n" >> "$AWK_CALLS"; exec "$REAL_AWK" "$@"',

        }.items():
            path = root / name
            path.write_text("#!/bin/sh\n" + body)
            path.chmod(0o755)
        self.env = dict(os.environ, PATH=f"{root}:/usr/bin:/bin", NOTICE=str(self.notice), CALLS=str(self.calls),
                        AWK_CALLS=str(self.awk_calls), REAL_AWK=real_awk, LC_ALL="C")
        self.env.pop("POSIXLY_CORRECT", None)

    def run_key(self, key, fail="", reading="Volume: 0.40", extra_env=None):
        env = dict(self.env, FAIL=fail, READING=reading)
        env.update(extra_env or {})
        return subprocess.run(["sh", str(VOLUME), key], text=True, capture_output=True, timeout=5,
                              env=env)

    def test_failed_microphone_toggle_is_not_reported_as_a_success(self):
        result = self.run_key("mic", fail="set-mute")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.calls.read_text().splitlines(), ["set-mute @DEFAULT_AUDIO_SOURCE@ toggle"])
        self.assertIn("Could not toggle microphone mute", self.notice.read_text())
        self.assertNotIn("int:value:", self.notice.read_text())

    def test_failed_raise_after_unmute_does_not_show_the_previous_volume(self):
        result = self.run_key("up", fail="set-volume")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.calls.read_text().splitlines(), [
            "set-mute @DEFAULT_AUDIO_SINK@ 0", "set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+"])
        self.assertIn("Could not change volume", self.notice.read_text())

    def test_failed_status_query_cannot_supply_a_success_notification(self):
        result = self.run_key("down", fail="get-volume")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Volume status unavailable", self.notice.read_text())
        self.assertNotIn("int:value:", self.notice.read_text())

    def test_successful_speaker_and_microphone_notifications(self):
        self.assertEqual(self.run_key("up").returncode, 0)
        self.assertIn("int:value:40\nVolume 40%\n", self.notice.read_text())
        self.assertEqual(self.run_key("mic", reading="Volume: 0.40 [MUTED]").returncode, 0)
        self.assertIn("Microphone muted", self.notice.read_text())

    def test_two_decimal_readings_do_not_need_awk(self):
        for key, reading, percent in (
            ("down", "0.00", 0), ("up", "0.08", 8), ("down", "0.09", 9),
            ("mute", "1.00", 100), ("mic", "1.25", 125), ("down", "9.99", 999),
        ):
            with self.subTest(key=key, reading=reading):
                result = self.run_key(key, reading="Volume: " + reading)
                self.assertEqual(result.returncode, 0, result.stderr)
                name = "Microphone" if key == "mic" else "Volume"
                self.assertIn(f"int:value:{percent}\n{name} {percent}%\n", self.notice.read_text())
        self.assertFalse(self.awk_calls.exists())

    def test_unusual_readings_keep_old_awk(self):
        for reading, percent in (
            ("Volume: 0.125", 13), ("Volume: 1.999", 200),
            ("Volume: 10.00", 1000), ("Volume: 00.08", 8),
            ("Volume: -0.09", -8), ("Volume:\t0.08", 8),
            ("Volume: 0.08 extra", 8), ("Volume: 1,25", 100),
            ("Volume: invalid", 0),
        ):
            with self.subTest(reading=reading):
                self.awk_calls.unlink(missing_ok=True)
                result = self.run_key("down", reading=reading)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn(f"int:value:{percent}\nVolume {percent}%\n", self.notice.read_text())
                self.assertEqual(self.awk_calls.read_text(), "awk\n")
        self.awk_calls.unlink(missing_ok=True)
        self.assertEqual(self.run_key("down", reading="Volume: 0.08",
                                      extra_env={"POSIXLY_CORRECT": ""}).returncode, 0)
        # Bash as sh enables POSIX mode even with no explicit environment
        # override; C-locale decimal arithmetic is exact in either mode.
        self.assertIn("int:value:8\nVolume 8%\n", self.notice.read_text())
        self.assertFalse(self.awk_calls.exists())

    def test_non_c_numeric_locales_keep_exact_awk_behavior(self):
        reading = "Volume: 0.08"
        for extra in ({"LC_ALL": "tr_TR.UTF-8"},
                      {"LC_ALL": "tr_TR.UTF-8", "POSIXLY_CORRECT": "1"},
                      {"LC_ALL": "", "LC_NUMERIC": "de_DE.UTF-8", "LANG": "C"}):
            with self.subTest(extra=extra):
                self.awk_calls.unlink(missing_ok=True)
                # Local awk implementations differ in how they honor the
                # numeric locale. Match the exact previous parser.
                expected = subprocess.run([self.env["REAL_AWK"],
                                           '{printf "%d", $2 * 100 + 0.5}'],
                                          input=reading + "\n", env=self.env | extra,
                                          text=True, capture_output=True, check=True).stdout
                result = self.run_key("down", reading=reading, extra_env=extra)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn(f"int:value:{expected}\nVolume {expected}%\n", self.notice.read_text())
                self.assertEqual(self.awk_calls.read_text(), "awk\n")
        self.awk_calls.unlink(missing_ok=True)
        # LC_ALL overrides conflicting LANG/LC_NUMERIC values.
        self.assertEqual(self.run_key("down", reading=reading,
                                      extra_env={"LC_ALL": "C", "LC_NUMERIC": "de_DE.UTF-8",
                                                 "LANG": "tr_TR.UTF-8"}).returncode, 0)
        self.assertIn("int:value:8\nVolume 8%\n", self.notice.read_text())
        self.assertFalse(self.awk_calls.exists())

    def test_c_locale_aliases_and_empty_environment(self):
        reading = "Volume: 0.09"
        for extra in (
            {"LC_ALL": "C.UTF-8"}, {"LC_ALL": "C.utf8"},
            {"LC_ALL": "POSIX", "POSIXLY_CORRECT": "1"},
            {"LC_ALL": "", "LC_NUMERIC": "C", "LANG": "tr_TR.UTF-8"},
            {"LC_ALL": "", "LC_NUMERIC": "", "LANG": "C.UTF-8"},
            {"LC_ALL": "", "LC_NUMERIC": "", "LANG": ""},
        ):
            with self.subTest(extra=extra):
                self.assertEqual(self.run_key("down", reading=reading, extra_env=extra).returncode, 0)
                self.assertIn("int:value:9\nVolume 9%\n", self.notice.read_text())
                self.assertFalse(self.awk_calls.exists())

    def test_large_and_unexpected_values_never_enter_shell_arithmetic(self):
        for reading in ("Volume: 99999999999999999999.99", "Volume: -99999999999999999999.99",
                        "Volume: 00000000000008.09", "Volume: 1.2e3",
                        "Volume: 0.00\nVolume: 1.00", "Volume: 0.00;unexpected"):
            with self.subTest(reading=reading):
                self.awk_calls.unlink(missing_ok=True)
                expected = subprocess.run([self.env["REAL_AWK"],
                                           '{printf "%d", $2 * 100 + 0.5}'],
                                          input=reading + "\n", env=self.env,
                                          text=True, capture_output=True, check=True).stdout
                result = self.run_key("down", reading=reading)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn(f"int:value:{expected}\nVolume {expected}%\n", self.notice.read_text())
                self.assertEqual(self.awk_calls.read_text(), "awk\n")

    def test_invalid_action_prints_usage_without_touching_audio(self):
        result = self.run_key("wrong")
        self.assertEqual(result.returncode, 2)
        self.assertIn("usage:", result.stderr)
        self.assertFalse(self.calls.exists())


if __name__ == "__main__":
    unittest.main()
