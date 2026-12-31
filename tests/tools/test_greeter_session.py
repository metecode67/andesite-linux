"""Exercise greeter-session-run's status and argument forwarding."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[2] / "src/shell/greeter/greeter-session-run"


class GreeterSessionRun(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-greeter-run.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.calls = self.root / "calls"
        for name, status in (("andesite-session", "PROGRAM_STATUS"), ("labwc", "LABWC_STATUS")):
            path = self.bin / name
            path.write_text(
                "#!/bin/sh\n"
                f'printf "{name} %s\\n" "$*" >>"$CALLS"\n'
                f'exit "${{{status}:-0}}"\n')
            path.chmod(0o755)
        self.env = dict(os.environ, PATH=f"{self.bin}:/usr/bin:/bin", CALLS=str(self.calls))

    def run_script(self, *args, **env):
        result = subprocess.run(["sh", str(SCRIPT), *args], env=dict(self.env, **env),
                                capture_output=True, text=True, timeout=5)
        calls = self.calls.read_text().splitlines() if self.calls.exists() else []
        return result, calls

    def test_success_asks_compositor_to_exit(self):
        result, calls = self.run_script("/usr/bin/andesite-greeter")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["andesite-session greeter /usr/bin/andesite-greeter", "labwc --exit"])

    def test_program_failure_is_preserved_after_compositor_exit(self):
        result, calls = self.run_script("/usr/bin/andesite-setup", PROGRAM_STATUS="7", LABWC_STATUS="0")
        self.assertEqual(result.returncode, 7, result.stderr)
        self.assertEqual(calls, ["andesite-session greeter /usr/bin/andesite-setup", "labwc --exit"])

    def test_compositor_failure_is_preserved_when_program_succeeded(self):
        result, _ = self.run_script("/usr/bin/andesite-greeter", PROGRAM_STATUS="0", LABWC_STATUS="9")
        self.assertEqual(result.returncode, 9, result.stderr)

    def test_program_failure_wins_over_compositor_failure(self):
        result, _ = self.run_script("/usr/bin/andesite-greeter", PROGRAM_STATUS="5", LABWC_STATUS="9")
        self.assertEqual(result.returncode, 5, result.stderr)


if __name__ == "__main__":
    unittest.main()
