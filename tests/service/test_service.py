#!/usr/bin/env python3
"""Exercise the service command against temporary service directories."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
SERVICE = TOP / "packages/andesite-base/files/service"


class ServiceCommand(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-service.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.etc = self.root / "dinit.d"
        self.etc.mkdir()
        (self.etc / "test-daemon").write_text(
            "description = Test daemon\n"
            "type = process\n"
            "command = /usr/bin/test-daemon --foreground\n"
            "log-type = buffer\n")
        (self.etc / "test-net").write_text(
            "description = Test network\n"
            "@meta enable-via network\n")
        self.bin = self.root / "bin"
        self.bin.mkdir()
        fake = self.bin / "dinitctl"
        fake.write_text(
            "#!/bin/sh\n"
            'printf "%s\\n" "$*" >>"$SERVICE_TEST_LOG"\n'
            'if [ "$1" = list ]; then echo "[{+}     ] test-daemon (pid: 42)"; fi\n'
            "exit 0\n")
        fake.chmod(0o755)
        self.log = self.root / "calls"

    def run_service(self, *args, timeout=5):
        env = dict(os.environ, SERVICE_ETC=str(self.etc), PATH=f"{self.bin}:{os.environ['PATH']}",
                   SERVICE_TEST_LOG=str(self.log))
        return subprocess.run(["sh", str(SERVICE), *args], env=env, text=True,
                              capture_output=True, timeout=timeout)

    def test_list_uses_live_instances_and_literal_service_names(self):
        # Redirect the two system paths in a private copy. SERVICE_ETC alone
        # deliberately disables talking to a running service manager.
        ctl = self.bin / "dinitctl"
        ctl.write_text("""#!/bin/sh
cat <<'LIST'
[[+]     ] serial-getty-port@ttyS0-115200 (pid: 382)
[{+}     ] getty@tty1 (pid: 351)
[     {X}] test-daemon (exit status: 1)
[     {-}] X11
[{ }<<   ] test-net
[{+}     ] watch+usb (pid: 123)
[[+]     ] sysinit
LIST
""")
        local = self.root / "service"
        local.write_text(SERVICE.read_text().replace("/etc/dinit.d", str(self.etc))
                         .replace("/run/dinitctl", str(ctl)))
        for name in ("serial-getty-port", "getty"):
            (self.etc / name).write_text("type = process\ndescription = Login on $1\n")
        for name in ("X11", "watch+usb"):
            (self.etc / name).write_text("type = bgprocess\n")
        (self.etc / "sysinit").write_text("# part of the boot sequence\ntype = internal\n")
        self.assertEqual(self.run_service("enable", "getty@tty1").returncode, 0)
        env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}")

        def listing(*args):
            out = subprocess.check_output(["sh", local, "list", *args], env=env, text=True, timeout=5)
            return [line.split() for line in out.splitlines()[1:]]

        rows = listing()
        self.assertIn(["serial-getty-port@ttyS0-115200", "running", "-", "Login", "on", "ttyS0-115200"], rows)
        self.assertEqual(rows.count(["getty@tty1", "running", "yes", "Login", "on", "tty1"]), 1)
        self.assertIn(["X11", "stopped", "-"], rows)
        self.assertIn(["watch+usb", "running", "-"], rows)
        self.assertIn(["test-daemon", "failed", "-", "Test", "daemon"], rows)
        self.assertIn(["test-net", "changing", "-", "Test", "network"], rows)
        self.assertFalse(any(row[0] in ("getty", "serial-getty-port", "sysinit") for row in rows))
        self.assertIn(["sysinit", "done", "-"], listing("-a"))

        # A failed query cannot tell us that every service stopped.
        ctl.write_text("#!/bin/sh\nexit 1\n")
        self.assertIn(["getty@tty1", "?", "yes", "Login", "on", "tty1"], listing())

    def test_list_prefers_the_instance_and_expands_the_template_literally(self):
        self.etc = self.root / "service files"
        self.etc.mkdir()
        (self.etc / "getty").write_text("description: Login on $1 ($1)\ntype = process\n")
        (self.etc / "getty@tty1").write_text("description = Local console\n")
        r = self.run_service("enable", "getty@tty1", "getty@a&b")
        self.assertEqual(r.returncode, 0, r.stderr)
        r = self.run_service("list")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"getty@tty1\s+\?\s+yes\s+Local console")
        self.assertRegex(r.stdout, r"getty@a&b\s+\?\s+yes\s+Login on a&b \(a&b\)")

    def test_list_shows_descriptions_and_boot_state(self):
        r = self.run_service("list")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"test-daemon\s+\?\s+-\s+Test daemon")
        self.assertRegex(r.stdout, r"test-net\s+\?\s+-\s+Test network")
        r = self.run_service("enable", "test-daemon", "test-net")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue((self.etc / "boot.d/test-daemon").is_symlink())
        self.assertTrue((self.etc / "network.d/test-net").is_symlink())
        r = self.run_service("list")
        self.assertRegex(r.stdout, r"test-daemon\s+\?\s+yes\s+Test daemon")
        self.assertRegex(r.stdout, r"test-net\s+\?\s+yes\s+Test network")
        # Enabling again is idempotent.
        self.assertEqual(self.run_service("enable", "test-daemon").returncode, 0)
        r = self.run_service("disable", "test-daemon", "test-net")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse((self.etc / "boot.d/test-daemon").exists())
        self.assertFalse((self.etc / "network.d/test-net").exists())
        r = self.run_service("disable", "test-daemon")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_enable_refuses_directory_and_continues(self):
        blocked = self.etc / "boot.d/test-daemon"
        blocked.mkdir(parents=True)
        r = self.run_service("enable", "test-daemon", "test-net")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn(str(blocked), r.stderr)
        self.assertEqual(list(blocked.iterdir()), [])
        self.assertEqual((self.etc / "network.d/test-net").readlink(), self.etc / "test-net")

    def test_enable_now_skips_start_if_boot_link_fails(self):
        blocked = self.etc / "boot.d/test-daemon"
        blocked.mkdir(parents=True)
        r = self.run_service("enable", "--now", "test-daemon")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn(str(blocked), r.stderr)
        self.assertNotIn("the service manager is not running", r.stderr)
        self.assertFalse(self.log.exists())

    def test_disable_reports_unlink_failure(self):
        self.assertEqual(self.run_service("enable", "test-daemon", "test-net").returncode, 0)
        fake = self.bin / "rm"
        fake.write_text(
            "#!/bin/sh\n"
            'case "$2" in */test-daemon) echo "simulated unlink failure" >&2; exit 1 ;; esac\n'
            'exec /bin/rm "$@"\n')
        fake.chmod(0o755)

        r = self.run_service("disable", "test-daemon", "test-net")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("simulated unlink failure", r.stderr)
        self.assertTrue((self.etc / "boot.d/test-daemon").is_symlink())
        self.assertFalse((self.etc / "network.d/test-net").is_symlink())

        r = self.run_service("disable", "--now", "test-daemon")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("simulated unlink failure", r.stderr)
        self.assertNotIn("the service manager is not running", r.stderr)
        self.assertFalse(self.log.exists())

    def test_now_is_accepted_in_either_order(self):
        for args in (("enable", "--now", "test-daemon"),
                     ("enable", "test-daemon", "--now"),
                     ("test-daemon", "enable", "--now"),
                     ("test-daemon", "enable", "-n")):
            with self.subTest(args=args):
                link = self.etc / "boot.d/test-daemon"
                if link.is_symlink():
                    link.unlink()
                r = self.run_service(*args)
                # No service manager runs in this test; reaching that check
                # proves the option was parsed instead of taken for a service.
                self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
                self.assertIn("the service manager is not running", r.stderr)
                self.assertNotIn("no such service: --now", r.stderr)
                self.assertNotIn("no such service: -n", r.stderr)
                self.assertTrue(link.is_symlink())

    def test_unknown_service_and_usage(self):
        r = self.run_service("enable", "missing", "test-net")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no such service: missing", r.stderr)
        self.assertTrue((self.etc / "network.d/test-net").is_symlink())
        r = self.run_service()
        self.assertEqual(r.returncode, 2)
        self.assertIn("Usage: service", r.stdout)
        r = self.run_service("--bad")
        self.assertEqual(r.returncode, 2)
        self.assertIn("Usage: service", r.stderr)
        r = self.run_service("enable")
        self.assertEqual(r.returncode, 1)
        self.assertIn("which service", r.stderr)
        r = self.run_service("--help")
        self.assertEqual(r.returncode, 0)
        self.assertIn("Usage: service", r.stdout)

    def test_name_first_restart_uses_command(self):
        # Without a running manager the command is parsed and then reports it.
        r = self.run_service("test-daemon", "restart")
        self.assertEqual(r.returncode, 1)
        self.assertIn("the service manager is not running", r.stderr)

    def logs_script(self, auth, messages):
        local = self.root / "service-logs"
        local.write_text(SERVICE.read_text()
                         .replace("/etc/dinit.d", str(self.etc))
                         .replace("/run/dinitctl", str(self.root / "no-dinitctl"))
                         .replace("/var/log/messages", str(messages))
                         .replace("/var/log/auth.log", str(auth)))
        return local

    def run_logs(self, script, *args, unprivileged=False):
        env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}")
        preexec = None
        if unprivileged and os.geteuid() == 0:
            import pwd
            try:
                user = pwd.getpwnam("nobody")
                uid, gid = user.pw_uid, user.pw_gid
            except KeyError:
                uid, gid = 65534, 65534
            self.root.chmod(0o755)

            def drop_privileges():
                os.setgroups([])
                os.setgid(gid)
                os.setuid(uid)

            preexec = drop_privileges
        return subprocess.run(["sh", str(script), "logs", *args], env=env, text=True,
                              capture_output=True, timeout=5, preexec_fn=preexec)

    def test_logs_show_each_readable_file_independently(self):
        (self.etc / "watch+usb").write_text(
            "description = Watch USB\n"
            "type = process\n"
            "command = /usr/bin/watch+usb --foreground\n")
        auth = self.root / "auth.log"
        messages = self.root / "messages"
        script = self.logs_script(auth, messages)
        auth_line = "2026-12-31T00:00:00 host watch+usb[1]: auth message"
        message_line = "2026-12-31T00:00:00 host watch+usb[2]: system message"

        auth.write_text(auth_line + "\n")
        r = self.run_logs(script, "watch+usb")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [auth_line])

        auth.unlink()
        messages.write_text(message_line + "\n")
        r = self.run_logs(script, "watch+usb")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [message_line])

        auth.write_text(auth_line + "\n")
        r = self.run_logs(script, "watch+usb")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [auth_line, message_line])

        auth.unlink()
        messages.unlink()
        r = self.run_logs(script, "watch+usb")
        self.assertEqual((r.returncode, r.stdout), (0, ""))

        auth.write_text(auth_line + "\n")
        messages.write_text(message_line + "\n")
        messages.chmod(0)
        try:
            r = self.run_logs(script, "watch+usb", unprivileged=True)
        finally:
            messages.chmod(0o644)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [auth_line])

        auth.chmod(0)
        messages.chmod(0o644)
        try:
            r = self.run_logs(script, "watch+usb", unprivileged=True)
        finally:
            auth.chmod(0o644)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [message_line])

        auth.unlink()
        messages.chmod(0)
        try:
            r = self.run_logs(script, "watch+usb", unprivileged=True)
        finally:
            messages.chmod(0o644)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("only root and the group adm may read the logs", r.stderr)

    def test_logs_follow_uses_each_readable_file(self):
        (self.etc / "watch+usb").write_text(
            "description = Watch USB\n"
            "type = process\n"
            "command = /usr/bin/watch+usb --foreground\n")
        auth = self.root / "auth.log"
        messages = self.root / "messages"
        script = self.logs_script(auth, messages)
        args_log = self.root / "tail.args"
        tail = self.bin / "tail"
        tail.write_text("#!/bin/sh\n"
                        f"printf '%s\\n' \"$*\" >'{args_log}'\n"
                        "printf '2026-12-31T00:00:00 host watch+usb[3]: followed\\n'\n")
        tail.chmod(0o755)
        followed = "2026-12-31T00:00:00 host watch+usb[3]: followed"

        auth.write_text("auth\n")
        r = self.run_logs(script, "-f", "watch+usb")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [followed])
        self.assertEqual(args_log.read_text().split(), ["-q", "-n", "0", "-F", str(auth)])

        auth.unlink()
        messages.write_text("messages\n")
        r = self.run_logs(script, "-f", "watch+usb")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [followed])
        self.assertEqual(args_log.read_text().split(), ["-q", "-n", "0", "-F", str(messages)])

        auth.write_text("auth\n")
        r = self.run_logs(script, "-f", "watch+usb")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [followed])
        self.assertEqual(args_log.read_text().split(), ["-q", "-n", "0", "-F", str(auth), str(messages)])

    def test_logs_match_service_and_command_names_literally(self):
        (self.etc / "watch+usb").write_text(
            "description = Watch USB\n"
            "type = process\n"
            "command = /usr/bin/watch+usb --foreground\n")
        (self.etc / "logger").write_text(
            "description = Logger\n"
            "type = process\n"
            "command = /usr/bin/foo.bar --foreground\n")
        messages = self.root / "messages"
        auth = self.root / "auth.log"
        messages.write_text(
            "2026-12-31T00:00:00 host watch+usb[123]: inserted\n"
            "2026-12-31T00:00:00 host watchhusb[124]: another service\n"
            "2026-12-31T00:00:00 host watchusb[125]: another service\n"
            "2026-12-31T00:00:00 host watch+usb: no pid\n"
            "2026-12-31T00:00:00 host foo.bar[45]: dotted command\n"
            "2026-12-31T00:00:00 host fooXbar[46]: another command\n"
            "2026-12-31T00:00:00 host foo.bar: dotted root\n")
        auth.write_text("2026-12-31T00:00:00 host foo.bar[7]: auth message\n")
        local = self.root / "service-logs"
        local.write_text(SERVICE.read_text()
                         .replace("/etc/dinit.d", str(self.etc))
                         .replace("/run/dinitctl", str(self.root / "no-dinitctl"))
                         .replace("/var/log/messages", str(messages))
                         .replace("/var/log/auth.log", str(auth)))
        env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}")

        def logs(name):
            r = subprocess.run(["sh", str(local), "logs", name], env=env, text=True,
                               capture_output=True, timeout=5)
            self.assertEqual(r.returncode, 0, r.stderr)
            return r.stdout.splitlines()

        self.assertEqual(logs("watch+usb"), [
            "2026-12-31T00:00:00 host watch+usb[123]: inserted",
            "2026-12-31T00:00:00 host watch+usb: no pid",
        ])
        self.assertEqual(logs("logger"), [
            "2026-12-31T00:00:00 host foo.bar[7]: auth message",
            "2026-12-31T00:00:00 host foo.bar[45]: dotted command",
            "2026-12-31T00:00:00 host foo.bar: dotted root",
        ])


if __name__ == "__main__":
    unittest.main()
