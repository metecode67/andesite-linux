"""Check that the nftables package enables its firewall service and keeps SSH reachable."""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/nftables"


class NftablesService(unittest.TestCase):
    def test_install_and_upgrade_enable_the_service(self):
        install = PACKAGE / "install.sh"
        self.assertTrue(install.exists(), "packages/nftables has no install.sh")
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "service.log"
            script = (
                'service() { printf "%s\\n" "$*" >>"$LOG"; }\n'
                '. "$1"\n'
                'post_install\n'
                'post_upgrade 1.1.7-1\n'
            )
            env = {"PATH": "/usr/bin:/bin", "LOG": str(log)}
            result = subprocess.run(["bash", "-euc", script, "test", str(install)],
                                    env=env, text=True, capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(log.read_text().splitlines(),
                             ["enable nftables", "enable nftables"])

    def test_default_rules_allow_sshd(self):
        rules = (PACKAGE / "nftables.conf").read_text()
        self.assertRegex(rules, re.compile(r"(?m)^\s*tcp dport 22 accept\b"))


if __name__ == "__main__":
    unittest.main()
