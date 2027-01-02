"""Check the andesite-splash package install and upgrade hooks enable its service."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
HOOK = TOP / "packages/andesite-splash/install.sh"


class SplashServiceHook(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-splash-hook.")
        self.addCleanup(tmp.cleanup)
        self.log = Path(tmp.name) / "service.log"
        self.env = dict(os.environ, TEST_LOG=str(self.log))

    def hook(self, action, old_version=""):
        # Quarry runs the matching hook from the newly installed package.
        script = '''
service() { printf '%s\\n' "$*" >>"$TEST_LOG"; }
. "$1"
"$2" "$3"
'''
        result = subprocess.run(
            ["sh", "-eu", "-c", script, "hook", str(HOOK), action, old_version],
            env=self.env, text=True, capture_output=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        if not self.log.exists():
            return []
        return self.log.read_text().splitlines()

    def test_post_install_enables_splash_service(self):
        self.assertEqual(self.hook("post_install"), ["enable splash"])

    def test_post_upgrade_enables_splash_service(self):
        self.assertEqual(self.hook("post_upgrade", "1.0-1"), ["enable splash"])


if __name__ == "__main__":
    unittest.main()
