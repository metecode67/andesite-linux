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


if __name__ == "__main__":
    unittest.main()
