"""Drive desktop-lock with stub swaylock and notification tools."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TILING = Path(__file__).resolve().parents[2] / "packages/desktop-tiling"
LOCK = TILING / "bin/desktop-lock"


class DesktopLock(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-lock.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.calls = self.root / "calls"
        self.live = self.root / "live"
        for name, body in {
            "pgrep": 'printf "pgrep %s\\n" "$*" >>"$CALLS"; exit "${PGREP_STATUS:-1}"',
            "swaylock": 'printf "swaylock %s\\n" "$*" >>"$CALLS"; exit "${SWAYLOCK_STATUS:-0}"',
            "notify-send": 'printf "notify-send %s\\n" "$*" >>"$CALLS"; exit "${NOTIFY_STATUS:-0}"',
        }.items():
            path = self.bin / name
            path.write_text("#!/bin/sh\n" + body + "\n")
            path.chmod(0o755)
        self.script = self.root / "desktop-lock"
        self.script.write_text(LOCK.read_text().replace("/etc/andesite/live", str(self.live)))
        self.script.chmod(0o755)
        self.env = dict(os.environ, PATH=f"{self.bin}:/usr/bin:/bin", CALLS=str(self.calls))

    def run_lock(self, **env):
        result = subprocess.run(["sh", str(self.script)], env=dict(self.env, **env),
                                capture_output=True, text=True, timeout=5)
        calls = self.calls.read_text().splitlines() if self.calls.exists() else []
        return result, calls

    def test_successful_lock_starts_swaylock_daemonized(self):
        result, calls = self.run_lock()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("swaylock -f", calls)
        self.assertFalse(any(call.startswith("notify-send ") for call in calls), calls)

    def test_failed_lock_is_reported(self):
        result, calls = self.run_lock(SWAYLOCK_STATUS="17")
        self.assertEqual(result.returncode, 1)
        self.assertTrue(any("-u critical" in call and "Cannot confirm the screen is locked" in call
                            for call in calls), calls)

    def test_other_locker_does_not_suppress_requested_lock(self):
        # A user-wide process match is not a lock on this Wayland display.
        result, calls = self.run_lock(PGREP_STATUS="0", WAYLAND_DISPLAY="wayland-test")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("swaylock -f", calls)
        self.assertFalse(any(call.startswith("notify-send ") for call in calls), calls)

    def test_other_locker_does_not_mask_failed_lock(self):
        result, calls = self.run_lock(PGREP_STATUS="0", SWAYLOCK_STATUS="2",
                                      WAYLAND_DISPLAY="wayland-test")
        self.assertEqual(result.returncode, 1)
        self.assertIn("swaylock -f", calls)
        self.assertTrue(any("-u critical" in call and "Cannot confirm the screen is locked" in call
                            for call in calls), calls)

    def test_notification_failure_still_reports_lock_failure(self):
        result, calls = self.run_lock(SWAYLOCK_STATUS="1", NOTIFY_STATUS="5")
        self.assertEqual(result.returncode, 1)
        self.assertIn("swaylock -f", calls)
        self.assertTrue(any(call.startswith("notify-send ") for call in calls), calls)

    def test_live_session_refuses_to_lock(self):
        self.live.write_text("")
        result, calls = self.run_lock()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(any("live session cannot be locked" in call for call in calls), calls)
        self.assertFalse(any(call.startswith("swaylock ") for call in calls), calls)


if __name__ == "__main__":
    unittest.main()
