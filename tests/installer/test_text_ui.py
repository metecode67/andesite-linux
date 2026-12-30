"""Exercise the real text dialogs without root or a target disk."""
import os
from pathlib import Path
import subprocess
import unittest


UI = Path(__file__).resolve().parents[2] / "src/installer/ui.sh"


class TextDialogs(unittest.TestCase):
    def run_ui(self, code, keys, *, capture=False):
        return subprocess.run(
            ["bash", "-uc", '. "$1"; ui_start; ' + code, "test", str(UI)],
            input=keys, env=dict(os.environ, TERM="xterm"),
            stdout=subprocess.PIPE if capture else subprocess.DEVNULL,
            stderr=subprocess.PIPE, timeout=3,
        )

    def test_eof_stops_reader_and_restores_display(self):
        r = self.run_ui("ui_key; exit 9", b"", capture=True)
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn(b"\x1b[?25h", r.stdout)  # show the cursor again

    def test_partial_input_on_hangup_is_not_accepted(self):
        r = self.run_ui('ui_input Hostname "Enter a name"; exit 9', b"granite")
        self.assertEqual(r.returncode, 1, r.stderr)

    def test_enter_still_accepts_and_escape_returns_to_caller(self):
        r = self.run_ui('ui_input Hostname "Enter a name" && [[ $REPLY == granite ]]', b"granite\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        r = self.run_ui('ui_input Hostname "Enter a name" || exit 2; exit 9', b"\x1b")
        self.assertEqual(r.returncode, 2, r.stderr)


if __name__ == "__main__":
    unittest.main()
