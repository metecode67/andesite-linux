"""Check nftables package hooks without changing a real firewall or service manager."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/nftables"
SERVICE = TOP / "packages/andesite-base/files/service"


class NftablesService(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-nftables.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.etc = self.root / "dinit.d"
        self.etc.mkdir()
        (self.etc / "nftables").write_text((PACKAGE / "nftables.service").read_text())
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.log = self.root / "unexpected-command"
        for name in ("nft", "dinitctl"):
            stub = self.bin / name
            stub.write_text('#!/bin/sh\nprintf "%s\\n" "$0 $*" >>"$TEST_LOG"\nexit 99\n')
            stub.chmod(0o755)
        self.env = dict(os.environ, SERVICE_ETC=str(self.etc),
                        PATH=f"{self.bin}:{os.environ['PATH']}",
                        TEST_LOG=str(self.log), TEST_SERVICE=str(SERVICE))
        self.link = self.etc / "boot.d/nftables"
        self.rules = self.root / "nftables.conf"
        self.custom = b"# administrator-managed firewall\n"
        self.rules.write_bytes(self.custom)

    def service(self, *args):
        return subprocess.run(["sh", SERVICE, *args], env=self.env,
                              capture_output=True, text=True, check=True, timeout=5)

    def hook(self, action, old_version="1.1.7-3"):
        # Quarry executes only the new package's hook for the corresponding
        # action, if it exists. Use the real service helper on a temp tree.
        script = '''
service() { sh "$TEST_SERVICE" "$@"; }
if [ -r "$1" ]; then . "$1"; fi
if command -v "$2" >/dev/null 2>&1; then "$2" "$3"; fi
'''
        result = subprocess.run(["sh", "-euc", script, "test", PACKAGE / "install.sh", action, old_version],
                                env=self.env, text=True, capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(self.log.exists(), "package hook called a live service/firewall command")
        self.assertEqual(self.rules.read_bytes(), self.custom)

    def test_install_does_not_implicitly_enable_the_firewall(self):
        self.hook("post_install")
        self.assertFalse(self.link.is_symlink())

    def test_install_preserves_existing_enabled_state(self):
        self.service("enable", "nftables")
        target = self.link.readlink()
        self.hook("post_install")
        self.assertTrue(self.link.is_symlink())
        self.assertEqual(self.link.readlink(), target)

    def test_upgrade_preserves_admin_disabled_opt_out(self):
        for old_version in ("1.1.7-1", "1.1.7-2", "1.1.7-3"):
            with self.subTest(old_version=old_version):
                self.service("enable", "nftables")
                self.service("disable", "nftables")
                self.assertFalse(self.link.is_symlink())
                self.hook("post_upgrade", old_version)
                self.assertFalse(self.link.is_symlink())

    def test_upgrade_preserves_admin_enabled_state(self):
        self.service("enable", "nftables")
        target = self.link.readlink()
        for old_version in ("1.1.7-1", "1.1.7-2", "1.1.7-3"):
            with self.subTest(old_version=old_version):
                self.hook("post_upgrade", old_version)
                self.assertTrue(self.link.is_symlink())
                self.assertEqual(self.link.readlink(), target)

    def test_stock_rules_require_explicit_ssh_opt_in(self):
        rules = (PACKAGE / "nftables.conf").read_text()
        self.assertNotRegex(rules, r"(?m)^\s*tcp dport 22 accept\b")
        self.assertRegex(rules, r"(?m)^\s*#tcp dport 22 accept\b")
        recipe = (PACKAGE / "recipe.sh").read_text()
        self.assertIn("conffiles=(/etc/nftables.conf)", recipe)

    def test_stock_rules_allow_dhcpv4_broadcast_replies(self):
        rules = (PACKAGE / "nftables.conf").read_text()
        input_chain = rules.split("chain input {", 1)[1].split("chain forward {", 1)[0]
        self.assertRegex(input_chain, r"(?m)^\s*ip daddr 255\.255\.255\.255 udp sport 67 udp dport 68 accept\b")

    def test_service_loads_the_existing_admin_conffile(self):
        service = (PACKAGE / "nftables.service").read_text()
        self.assertIn("command = /usr/bin/nft -f /etc/nftables.conf\n", service)
        self.assertIn("stop-command = /usr/bin/nft flush ruleset\n", service)


if __name__ == "__main__":
    unittest.main()
