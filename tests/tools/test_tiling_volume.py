"""Drive the tiling session's real audio-key helper without a device or notification bus."""
import os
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
        for name, body in {
            "wpctl": 'printf "%s\\n" "$*" >>"$CALLS"\n'
                     'if [ "$1" = get-volume ]; then printf "%s\\n" "$READING"; fi\n'
                     '[ "$1" != "$FAIL" ] || exit 17\n',
            "notify-send": 'printf "%s\\n" "$@" >"$NOTICE"\n',
            "pkill": 'exit 1\n',  # No running status bar, and never signal real processes.
        }.items():
            path = root / name
            path.write_text("#!/bin/sh\n" + body)
            path.chmod(0o755)
        self.env = dict(os.environ, PATH=f"{root}:/usr/bin:/bin", NOTICE=str(self.notice), CALLS=str(self.calls))

    def run_key(self, key, fail="", reading="Volume: 0.40"):
        return subprocess.run(["sh", str(VOLUME), key], text=True, capture_output=True, timeout=5,
                              env=dict(self.env, FAIL=fail, READING=reading))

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

    def test_invalid_action_prints_usage_without_touching_audio(self):
        result = self.run_key("wrong")
        self.assertEqual(result.returncode, 2)
        self.assertIn("usage:", result.stderr)
        self.assertFalse(self.calls.exists())


if __name__ == "__main__":
    unittest.main()
