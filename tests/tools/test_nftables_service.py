"""Check that the nftables package enables its firewall service and keeps SSH reachable."""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/nftables"


class NftablesService(unittest.TestCase):
    def test_boot_setting_on_install_and_upgrade(self):
        """Run the package hooks and the shipped service tool in a private dinit tree."""
        service = TOP / "packages/andesite-base/files/service"
        with tempfile.TemporaryDirectory() as tmp:
            etc = Path(tmp)
            (etc / "nftables").symlink_to(PACKAGE / "nftables.service")
            link = etc / "boot.d/nftables"
            env = {"PATH": "/usr/bin:/bin", "SERVICE_ETC": tmp, "SERVICE": str(service)}

            def run(*args):
                script = 'service() { sh "$SERVICE" "$@"; }; . "$1"; shift; "$@"'
                subprocess.run(["sh", "-euc", script, "test", str(PACKAGE / "install.sh"), *args],
                               env=env, check=True, capture_output=True, text=True, timeout=10)

            run("post_install")
            self.assertTrue(link.is_symlink(), "fresh installs enable the firewall")

            # The last release without a default still needs the one-time migration.
            run("service", "disable", "nftables")
            run("post_upgrade", "1.1.7-1")
            self.assertTrue(link.is_symlink(), "systems skipping release 2 still get the default")

            run("post_upgrade", "1.1.7-2")
            self.assertTrue(link.is_symlink(), "an enabled firewall stays enabled")

            for old_version in ("1.1.7-2", "1.1.7-3"):
                with self.subTest(old_version=old_version):
                    run("service", "disable", "nftables")
                    self.assertFalse(link.is_symlink())
                    run("post_upgrade", old_version)
                    self.assertFalse(link.is_symlink(), "an upgrade must not undo service disable")

    def test_default_rules_allow_sshd(self):
        rules = (PACKAGE / "nftables.conf").read_text()
        self.assertRegex(rules, re.compile(r"(?m)^\s*tcp dport 22 accept\b"))


if __name__ == "__main__":
    unittest.main()
