#!/usr/bin/env python3
"""Exercise the live image's boot/live-setup script below a temporary prefix."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SCRIPT = TOP / "image/live/usr/lib/andesite/boot/live-setup"


class LiveSetup(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-live-setup.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.stubs = self.root / "stubs"
        self.log = self.root / "calls.log"
        for d in ("usr/lib/andesite/boot", "usr/bin", "run", "etc/andesite", "stubs"):
            (self.root / d).mkdir(parents=True)

        # Stand-ins for the two cmdline helpers, chpasswd and dinitctl.
        (self.root / "usr/lib/andesite/boot/lib").write_text("""\
cmdline_has() { case " ${CMDLINE-} " in *" $1 "*) return 0 ;; esac; return 1; }
cmdline_get() {
\tfor W in ${CMDLINE-}; do
\t\tcase $W in "$1"=*) printf '%s\\n' "${W#*=}"; return ;; esac
\tdone
}
""")
        self.stub("chpasswd", f'''{{ printf 'chpasswd'; for a; do printf ' %s' "$a"; done; printf '\\n'; cat; }} >> {shlex.quote(str(self.log))}
[ "${{CHPASSWD_FAIL:-}}" = 1 ] && exit 1
exit 0''')
        self.stub("dinitctl", f'echo "dinitctl $*" >> {shlex.quote(str(self.log))}\nexit 0')
        # Present a real executable under the old dead desktop path so that
        # its removal is observable.
        (self.root / "usr/bin/start-desktop").write_text("#!/bin/sh\nexit 0\n")
        (self.root / "usr/bin/start-desktop").chmod(0o755)

        text = SCRIPT.read_text()
        for path in ("/usr/lib/andesite/boot/lib", "/usr/bin/start-desktop", "/run/andesite", "/etc/andesite"):
            text = text.replace(path, str(self.root / path.lstrip("/")))
        self.script = self.root / "live-setup"
        self.script.write_text(text)
        self.autologin = self.root / "run/andesite/autologin"
        self.dead_autostart = self.root / "etc/andesite/desktop-autostart"

    def stub(self, name, body):
        path = self.stubs / name
        path.write_text(f"#!/bin/sh\n{body}\n")
        path.chmod(0o755)

    def run_script(self, cmdline, fail_chpasswd=False):
        self.log.write_text("")
        env = dict(os.environ, CMDLINE=cmdline,
                   PATH=f"{self.stubs}:{os.environ.get('PATH', '/usr/bin:/bin')}")
        if fail_chpasswd:
            env["CHPASSWD_FAIL"] = "1"
        else:
            env.pop("CHPASSWD_FAIL", None)
        return subprocess.run(["sh", str(self.script)], env=env, text=True,
                              capture_output=True, timeout=20)

    def test_nologin_suppresses_autologin(self):
        r = self.run_script("quiet nologin")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(self.autologin.exists())
        self.assertEqual(self.log.read_text(), "")

    def test_normal_cmdline_writes_live_autologin(self):
        r = self.run_script("quiet splash")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.autologin.read_text(), "live\n")
        self.assertEqual(self.log.read_text(), "")

    def test_sshd_password_is_set_then_sshd_starts(self):
        r = self.run_script("quiet sshd=s3cret")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.log.read_text().splitlines(),
                         ["chpasswd -c SHA512", "live:s3cret", "dinitctl start --no-wait sshd"])
        self.assertEqual(self.autologin.read_text(), "live\n")

    def test_failed_chpasswd_exits_without_starting_sshd(self):
        r = self.run_script("quiet sshd=s3cret", fail_chpasswd=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("could not set", r.stderr)
        self.assertEqual(self.log.read_text().splitlines(),
                         ["chpasswd -c SHA512", "live:s3cret"])

    def test_desktop_option_does_not_write_dead_autostart(self):
        r = self.run_script("quiet desktop")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(self.dead_autostart.exists())
        self.assertEqual(self.log.read_text(), "")


if __name__ == "__main__":
    unittest.main()
