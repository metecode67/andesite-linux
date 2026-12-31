"""Exercise the real text dialogs without root or a target disk."""
import os
import re
from pathlib import Path
import subprocess
import unittest


UI = Path(__file__).resolve().parents[2] / "src/installer/ui.sh"


class TextDialogs(unittest.TestCase):
    def run_ui(self, code, keys, *, capture=False, source=UI):
        return subprocess.run(
            ["bash", "-uc", '. "$1"; ui_start; ' + code, "test", str(source)],
            input=keys, env=dict(os.environ, TERM="xterm", ANDESITE_INSTALL_LIB=str(UI.parent)),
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

    def test_optional_question_distinguishes_back_from_no(self):
        ask = 'ui_ask_bool -n Encryption "Encrypt the disk?" Encrypt "Do not encrypt"'
        for key, expected in [(b"y", "yes"), (b"n", "no"), (b"\n", "no")]:
            with self.subTest(key=key):
                r = self.run_ui(ask + f' && [[ $REPLY == {expected} ]]', key)
                self.assertEqual(r.returncode, 0, r.stderr)
        r = self.run_ui("REPLY=stale; " + ask + '; [[ $? == 1 && -z $REPLY ]]', b"\x1b")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_back_keeps_previous_setup_choices(self):
        # Drive the actual installer pages. The disk and account are fixtures;
        # no devices, password files or repositories are accessed or changed.
        cases = [
            ("ask_disk", "ENCRYPT=yes PASSPHRASE=example; "
             "list_disks() { echo '/dev/test-fixture 34359738368 disk 0 Mock'; }; "
             "live_disk() { :; }", b"\n\x1b", "$ENCRYPT == yes && $PASSPHRASE == example"),
            ("ask_profile", "SSH=yes; check_profile() { return 0; }",
             b"\n\x1b", "$SSH == yes"),
            ("ask_users", "USER_NAME=fixture ROOT_PASSWORD=example; valid_user() { return 0; }",
             b"\n\npassword\npassword\n\x1b", "$ROOT_PASSWORD == example"),
        ]
        for page, setup, keys, unchanged in cases:
            with self.subTest(page=page):
                r = self.run_ui(f"{setup}; {page}; [[ $? == 1 && {unchanged} ]]",
                                keys, source=UI.with_name("andesite-install"))
                self.assertEqual(r.returncode, 0, r.stderr)

    def test_confirmation_requires_an_affirmative_answer(self):
        for key, status in [(b"\x1b", 1), (b"n", 1), (b"y", 0)]:
            with self.subTest(key=key):
                r = self.run_ui('ui_yesno "Confirm" "Proceed?"', key)
                self.assertEqual(r.returncode, status, r.stderr)

    def test_user_names_cannot_use_existing_groups(self):
        install = UI.with_name("andesite-install")
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(UI.parent))
        passwd = {}
        for line in Path("/etc/passwd").read_text().splitlines():
            fields = line.split(":")
            if len(fields) >= 3:
                passwd[fields[0]] = int(fields[2])
        groups = {}
        for line in Path("/etc/group").read_text().splitlines():
            fields = line.split(":")
            if len(fields) >= 3:
                groups[fields[0]] = int(fields[2])
        taken = next(name for name in groups
                     if re.fullmatch(r"[a-z_][a-z0-9_-]{0,30}", name)
                     and not (name in passwd and (passwd[name] < 1000 or passwd[name] >= 65534)))
        fresh = "andesite-test-user"
        while fresh in passwd or fresh in groups:
            fresh += "x"
        for name, expected in ((taken, 1), (fresh, 0)):
            with self.subTest(name=name):
                r = subprocess.run(["bash", "-uc", '. "$1"; valid_user "$2"', "test", str(install), name],
                                   env=env, capture_output=True, timeout=3)
                self.assertEqual(r.returncode, expected, r.stderr)


if __name__ == "__main__":
    unittest.main()
