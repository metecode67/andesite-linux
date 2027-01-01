"""Exercise the mixer startup helper with disposable state and two mock cards."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


HELPER = Path(__file__).resolve().parents[2] / "packages/alsa-utils/alsa.sh"


class MixerStartup(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-alsa.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.state = self.root / "asound.state"
        cards = self.root / "cards"
        cards.write_text(" 0 [Internal ]: integrated audio\n 1 [USB ]: USB audio\n")
        self.log = self.root / "commands"
        # Redirect only filesystem locations; keep the shipped startup logic
        # and mock both hardware-facing commands, never a real mixer.
        self.helper = self.root / "start-alsa"
        self.helper.write_text(HELPER.read_text().replace("/proc/asound/cards", shlex.quote(str(cards)))
                               .replace("/var/lib/alsa/asound.state", shlex.quote(str(self.state))))
        for name in ("amixer", "alsactl"):
            tool = self.root / name
            tool.write_text('#!/bin/sh\nprintf "%s %s\\n" "${0##*/}" "$*" >> "$CALLS"\n'
                            'if [ "$1" = -f ]; then exit "$RESTORE_STATUS"; fi\n')
            tool.chmod(0o755)

    def start(self, restore_status=0):
        env = dict(os.environ, PATH=f"{self.root}:{os.environ['PATH']}",
                   CALLS=str(self.log), RESTORE_STATUS=str(restore_status))
        result = subprocess.run(["sh", self.helper, "start"], env=env,
                                capture_output=True, text=True, timeout=5)
        return result.returncode, self.log.read_text().splitlines() if self.log.exists() else []

    def test_restore_failure_is_not_a_first_boot(self):
        self.state.write_text("saved mixer settings\n")
        status, calls = self.start(7)
        self.assertEqual(calls, [f"alsactl -f {self.state} restore"])
        self.assertEqual(status, 7)

    def test_dangling_state_link_is_not_a_first_boot(self):
        self.state.symlink_to("missing-backup")
        status, calls = self.start()
        self.assertNotEqual(status, 0)
        self.assertEqual(calls, [])

    def test_nonregular_state_does_not_read_or_unmute(self):
        os.mkfifo(self.state)
        status, calls = self.start()
        self.assertNotEqual(status, 0)
        self.assertEqual(calls, [])

    def test_successful_restore_leaves_volume_alone(self):
        self.state.touch()
        self.assertEqual(self.start(), (0, [f"alsactl -f {self.state} restore"]))

    def test_first_boot_still_initializes_all_cards(self):
        status, calls = self.start()
        self.assertEqual(status, 0)
        self.assertEqual(calls[0], "alsactl init")
        for card in (0, 1):
            self.assertIn(f"amixer -q -c {card} sset Master 80% unmute", calls)


if __name__ == "__main__":
    unittest.main()
