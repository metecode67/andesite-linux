"""Exercise the installer's passphrase dialog without root or a target disk."""
import os
from pathlib import Path
import subprocess
import unittest


UI = Path(__file__).resolve().parents[2] / "src/installer/ui.sh"
TITLE = '"Encryption"'
PROMPT = '"Choose a passphrase."'


class PasswordDialog(unittest.TestCase):
    def run_ui(self, code, keys, *, capture=True):
        return subprocess.run(
            ["bash", "-uc", '. "$1"; ui_start; ' + code, "test", str(UI)],
            input=keys, env=dict(os.environ, TERM="xterm", ANDESITE_INSTALL_LIB=str(UI.parent)),
            stdout=subprocess.PIPE if capture else subprocess.DEVNULL,
            stderr=subprocess.PIPE, timeout=3,
        )

    def password(self, keys):
        return self.run_ui(
            f'ui_password {TITLE} {PROMPT} && printf "RESULT:%s\\n" "$REPLY"', keys)

    def test_escape_at_first_prompt_returns_back(self):
        r = self.password(b"\x1b")
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertEqual(r.stdout.count(b"Choose a passphrase."), 1)
        self.assertNotIn(b"Type it again to be sure.", r.stdout)

    def test_escape_at_confirmation_returns_back_without_retrying(self):
        r = self.password(b"secret\n\x1b")
        self.assertEqual(r.returncode, 1, r.stderr)
        # Escape at the second prompt must return to the page, not draw the
        # first prompt again and then die at End Of File.
        self.assertEqual(r.stdout.count(b"Choose a passphrase."), 1)
        self.assertEqual(r.stdout.count(b"Type it again to be sure."), 1)
        self.assertNotIn(b"RESULT:", r.stdout)

    def test_mismatched_passwords_retry(self):
        r = self.password(b"first\nsecond\n\nfirst\nfirst\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(b"RESULT:first\n", r.stdout)
        self.assertIn(b"The two passwords are different.", r.stdout)

    def test_empty_password_retries(self):
        r = self.password(b"\n\nfirst\nfirst\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(b"RESULT:first\n", r.stdout)
        self.assertIn(b"The password is empty.", r.stdout)

    def test_matching_passwords_succeed(self):
        r = self.password(b"correct horse\ncorrect horse\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(b"RESULT:correct horse\n", r.stdout)


if __name__ == "__main__":
    unittest.main()
