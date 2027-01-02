"""Retry source fetching without sleeping after the final failed attempt."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import textwrap
import unittest

TOP = Path(__file__).resolve().parents[2]
WORKFLOW = TOP / ".github/workflows/build.yml"


class SourceRetry(unittest.TestCase):
    def test_attempts_and_backoff(self):
        shell = shutil.which("bash")
        if not shell:
            self.skipTest("needs bash")
        # Run the actual shell block but replace all three external calls with
        # inert fixtures. Nothing in this checkout is fetched or modified.
        step = WORKFLOW.read_text().split(
            "\n      - name: Download the sources\n", 1)[1].split("\n      - ", 1)[0]
        self.assertNotIn("continue-on-error:", step)
        script = textwrap.dedent(step.split("        run: |\n", 1)[1])
        cases = (
            ("first success", 0, 0, 0, ["fetch", "bootstrap"]),
            ("second success", 1, 0, 0, ["fetch", "sleep 60", "fetch", "bootstrap"]),
            ("third success", 1, 1, 0, ["fetch", "sleep 60", "fetch", "bootstrap",
                                       "sleep 120", "fetch", "bootstrap"]),
            ("package failure", 3, 0, 1, ["fetch", "sleep 60", "fetch",
                                         "sleep 120", "fetch"]),
            ("bootstrap failure", 0, 3, 1, ["fetch", "bootstrap", "sleep 60",
                                            "fetch", "bootstrap", "sleep 120",
                                            "fetch", "bootstrap"]),
        )
        # Each helper counts just its own calls and fails for the requested
        # number. The bootstrap stub also checks the original pinned-fetch
        # command, including the listing from bootstrap/sources.list.
        count = '''n=0
if [ -f "$counter" ]; then read -r n < "$counter"; fi
n=$((n + 1))
printf '%s\\n' "$n" > "$counter"
printf '%s\\n' "$label" >> "$TRACE"
[ "$n" -gt "$fails" ]
'''
        expected_bootstrap = ('. bootstrap/common.sh; grep -oE "^[^# ]+" '
                              'bootstrap/sources.list | while read -r f; do fetch "$f"; done')
        for name, package_fails, bootstrap_fails, rc, expected in cases:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / "tools").mkdir()
                (root / "bin").mkdir()
                scripts = {
                    root / "tools/fetch":
                        'counter="$PACKAGE_COUNT"\nlabel=fetch\nfails="$PACKAGE_FAILS"\n' + count,
                    root / "bin/bash":
                        '[ "$#" -eq 2 ] && [ "$1" = -c ] && [ "$2" = '
                        + shlex.quote(expected_bootstrap) + ' ] || exit 99\n'
                        'counter="$BOOTSTRAP_COUNT"\nlabel=bootstrap\nfails="$BOOTSTRAP_FAILS"\n' + count,
                    root / "bin/sleep": 'printf "sleep %s\\n" "$*" >> "$TRACE"\n',
                }
                for file, code in scripts.items():
                    file.write_text("#!/bin/sh\n" + code)
                    file.chmod(0o755)
                trace = root / "trace"
                env = dict(os.environ, PATH=str(root / "bin"), TRACE=str(trace),
                           PACKAGE_COUNT=str(root / "package-count"),
                           BOOTSTRAP_COUNT=str(root / "bootstrap-count"),
                           PACKAGE_FAILS=str(package_fails), BOOTSTRAP_FAILS=str(bootstrap_fails))
                env.pop("BASH_ENV", None)
                result = subprocess.run([shell, "-e", "-o", "pipefail", "-c", script],
                                        cwd=root, env=env, capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, rc, result.stderr)
                self.assertEqual(trace.read_text().splitlines(), expected)


if __name__ == "__main__":
    unittest.main()
