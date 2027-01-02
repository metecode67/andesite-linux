"""Exercise the real text dialogs without root or a target disk."""
import os
from pathlib import Path
import subprocess
import tempfile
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

    def test_filter_preserves_ranking_and_literal_matching(self):
        # Deliberately put the substring match before the prefix and exact
        # tag. Search must rank exact tags first, then prefixes, then others.
        menu = r'''export LC_ALL=C.UTF-8; REPLY=previous
ui_menu -f "Fixture" "Select a generated row" \
    contains "Other exact" prefix "Exact name" exact "Not a prefix" \
    tr "İstanbul Türkçe" cafe "École_Café" underscore "Some_Region" \
    star "Literal * star" bracket "Literal [ bracket" \
    a_b "Different label" prefix_label "a_b prefix"
rc=$?
printf '\nRESULT:%d:%s\n' "$rc" "$REPLY"
ui_stop
exit "$rc"
'''
        for keys, expected in (
            (b"EXACT\n", "exact"),
            (b"exact\x1b[B\n", "prefix"),
            (b"exact\x1b[B\x1b[B\n", "contains"),
            ("İST\n".encode(), "tr"),
            ("éCOLE\n".encode(), "cafe"),
            (b"some_region\n", "underscore"),
            (b"a_b\n", "a_b"),
            (b"A_B\n", "a_b"),
            (b"a_b\x1b[B\n", "prefix_label"),
            (b"*\n", "star"),
            (b"[\n", "bracket"),
            (b"zz\x7f\x15exact\n", "exact"),
        ):
            with self.subTest(keys=keys):
                r = self.run_ui(menu, keys, capture=True)
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertIn(f"RESULT:0:{expected}\n".encode(), r.stdout)
        r = self.run_ui(menu, b"no match\n\x1b", capture=True)
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn(b"RESULT:1:previous\n", r.stdout)
        r = self.run_ui(menu, b"exact", capture=True)
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn(b"\x1b[?25h", r.stdout)
        self.assertNotIn(b"RESULT:", r.stdout)

    def test_menu_position_counter_stays_in_the_menu_shell(self):
        # Count the position-counter arithmetic in the real menu's shell
        # (or a command-substitution child), without timing assertions.
        trace = r'''set -T
trap 'if [[ $BASH_COMMAND == "((n > rows))" ]]; then
    if [[ $BASHPID == $$ ]]; then builtin printf "POSITION parent\n" >&2
    else builtin printf "POSITION child\n" >&2; fi
fi' DEBUG
'''
        cases = (
            ('ui_menu -d b Fixture "Short menu" a Alpha b Beta c Charlie',
             b"\x1b[B\n", "c", False),
            (r'''args=()
for ((i = 0; i < 20; i++)); do
    printf -v tag 'tag%02d' "$i"
    printf -v label 'Fixture row %02d' "$i"
    args+=("$tag" "$label")
done
ui_menu -f -d tag19 Fixture "Long menu" "${args[@]}"
''', b"\x1b[Htag00\x15\n", "tag00", True),
        )
        for menu, keys, expected, long_menu in cases:
            with self.subTest(long_menu=long_menu):
                r = self.run_ui(trace + menu + r'''
rc=$?
trap - DEBUG
printf '\nRESULT:%d:%s\n' "$rc" "$REPLY"
exit "$rc"
''', keys, capture=True)
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertIn(f"RESULT:0:{expected}\n".encode(), r.stdout)
                if long_menu:
                    self.assertIn(b"20 of 20", r.stdout)
                    self.assertIn(b"1 of 20", r.stdout)
                else:
                    self.assertNotIn(b" of 3", r.stdout)
                self.assertIn(b"POSITION parent\n", r.stderr)
                self.assertNotIn(b"POSITION child\n", r.stderr)

    def test_filter_cache_is_local_to_each_menu(self):
        code = r'''ui_menu -f Fixture "First list" old "Shared name" &&
[[ $REPLY == old ]] &&
ui_menu -f Fixture "Second list" irrelevant "Different" new "Shared name" &&
[[ $REPLY == new ]]
'''
        r = self.run_ui(code, b"shared\nshared\n")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_filter_selects_exact_tag_in_large_list(self):
        code = r'''args=()
for ((i = 0; i < 700; i++)); do
    printf -v tag 'tag%04d' "$i"
    printf -v label 'Generated region %04d' "$i"
    args+=("$tag" "$label")
done
ui_menu -f Fixture "Select a generated row" "${args[@]}" &&
[[ $REPLY == tag0699 ]]
'''
        r = self.run_ui(code, b"TAG0699\n")
        self.assertEqual(r.returncode, 0, r.stderr)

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

    def check_user(self, name, *, missing="", answers=False):
        # Exercise the production awk checks against deterministic account
        # data. Do not read or change the host's account/group databases.
        with tempfile.TemporaryDirectory() as tmp:
            fixture = Path(tmp)
            if missing != "passwd":
                (fixture / "passwd").write_text(
                    "root:x:0:0:root:/root:/bin/bash\n"
                    "service:x:999:999::/:/sbin/nologin\n"
                    "live:x:1000:1000::/home/live:/bin/bash\n")
            if missing != "group":
                (fixture / "group").write_text("root:x:0:\nwheel:x:10:\naudio:x:18:\n")
            harness = r'''
. "$1"
fixture=$2
awk() {
    local -a args=("$@")
    case "${args[-1]}" in
        /etc/passwd|/etc/group) args[-1]="$fixture/${args[-1]##*/}" ;;
    esac
    command awk "${args[@]}"
}
if [[ $4 == yes ]]; then
    validate_layout() { :; }
    check_profile() { :; }
    USER_NAME=$3 USER_PASSWORD=fixture
    validate
else
    valid_user "$3"
fi
'''
            return subprocess.run(
                ["bash", "-uc", harness, "test", str(UI.with_name("andesite-install")),
                 str(fixture), name, "yes" if answers else "no"],
                env=dict(os.environ, ANDESITE_INSTALL_LIB=str(UI.parent)),
                text=True, capture_output=True, timeout=3)

    def test_user_names_cannot_use_existing_groups(self):
        for name, status in (("wheel", 1), ("audio", 1), ("root", 1), ("service", 1),
                             ("live", 0), ("fresh", 0), ("bad:name", 1)):
            with self.subTest(name=name):
                r = self.check_user(name)
                self.assertEqual(r.returncode, status, r.stderr)
        self.assertIn("cannot be used as a user name", self.check_user("wheel", answers=True).stdout)

    def test_user_names_fail_closed_when_account_lookup_fails(self):
        for missing in ("passwd", "group"):
            with self.subTest(missing=missing):
                r = self.check_user("fresh", missing=missing)
                self.assertNotEqual(r.returncode, 0, r.stderr)


if __name__ == "__main__":
    unittest.main()
