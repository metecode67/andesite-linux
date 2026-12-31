"""Run the existing screenshot regression without a compositor or build root."""
import os
from pathlib import Path
import subprocess
import unittest


TILING = Path(__file__).resolve().parents[2] / "packages/desktop-tiling"


class TilingScreenshot(unittest.TestCase):
    def test_screenshot_capture_and_failure_cleanup(self):
        env = os.environ.copy()
        # The shell suite supplies temporary screenshot tools and destinations.
        # Its package check() additionally tests the compiled desktop-focused
        # helper; the host suite must not depend on a prebuilt helper.
        for key in ("FOCUSED", "FRAME", "CANCEL", "GRIM_STATUS"):
            env.pop(key, None)
        result = subprocess.run(["sh", TILING / "test-screenshot.sh"],
                                env=env, text=True, capture_output=True,
                                timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
