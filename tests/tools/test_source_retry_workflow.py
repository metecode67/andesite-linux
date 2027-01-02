"""The sources job enumerates every pin and retries only when another attempt remains."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import textwrap
import unittest

TOP = Path(__file__).resolve().parents[2]
WORKFLOW = TOP / ".github/workflows/build.yml"
HELPER = TOP / ".github/scripts/fetch-bootstrap.sh"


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
        # number. The bootstrap stub checks the exact helper invocation; the
        # real helper is exercised separately below with inert fetch calls.
        count = '''n=0
if [ -f "$counter" ]; then read -r n < "$counter"; fi
n=$((n + 1))
printf '%s\\n' "$n" > "$counter"
printf '%s\\n' "$label" >> "$TRACE"
[ "$n" -gt "$fails" ]
'''
        for name, package_fails, bootstrap_fails, rc, expected in cases:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / "tools").mkdir()
                (root / "bin").mkdir()
                scripts = {
                    root / "tools/fetch":
                        'counter="$PACKAGE_COUNT"\nlabel=fetch\nfails="$PACKAGE_FAILS"\n' + count,
                    root / "bin/bash":
                        '[ "$#" -eq 1 ] && [ "$1" = .github/scripts/fetch-bootstrap.sh ] || exit 99\n'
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

    def run_helper(self, manifest, fail_file=""):
        shell, awk = shutil.which("bash"), shutil.which("awk")
        self.assertIsNotNone(shell, "source enumeration needs bash")
        self.assertIsNotNone(awk, "source enumeration needs awk")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "bootstrap").mkdir()
            (root / "bin").mkdir()
            (root / "bin/awk").symlink_to(awk)
            (root / "bootstrap/sources.list").write_text(manifest)
            # Only the real enumerating helper is invoked. It sources this
            # generated fetch stub instead of downloading any archive.
            (root / "bootstrap/common.sh").write_text('\n'.join((
                'set -euo pipefail',
                'export LC_ALL=C',
                'fetch() { printf "%s\\n" "$1" >> "$TRACE"; [ "$1" != "$FAIL_FILE" ]; }',
                '',
            )))
            trace = root / "trace"
            env = dict(os.environ, PATH=str(root / "bin"), TRACE=str(trace), FAIL_FILE=fail_file)
            env.pop("BASH_ENV", None)
            result = subprocess.run([shell, str(HELPER)], cwd=root, env=env,
                                    capture_output=True, text=True, timeout=10)
            return result, trace.read_text().splitlines() if trace.exists() else []

    def test_bootstrap_manifest_enumerates_whitespace_and_comments(self):
        digest = "a" * 64
        manifest = (f"alpha-1.tar.xz https://example.invalid/alpha {digest}\n"
                    f"  beta-2.tar.xz  https://example.invalid/beta {digest}\n"
                    "\t# indented comment\n\t \n"
                    f"gamma-3.tar.xz\thttps://example.invalid/gamma\t{digest}\n")
        result, calls = self.run_helper(manifest)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, ["alpha-1.tar.xz", "beta-2.tar.xz", "gamma-3.tar.xz"])

    def test_bootstrap_manifest_has_every_current_pin(self):
        manifest = (TOP / "bootstrap/sources.list").read_text()
        names = [line.split()[0] for line in manifest.splitlines()
                 if line.strip() and not line.lstrip().startswith("#")]
        self.assertTrue(names)
        result, calls = self.run_helper(manifest)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, names)

    def test_empty_or_comment_only_bootstrap_manifest_fails(self):
        for manifest in ("", "\n  # comment\n\t\n\t# another comment\n"):
            with self.subTest(manifest=manifest):
                result, calls = self.run_helper(manifest)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("sources.list is empty", result.stderr)
                self.assertEqual(calls, [])

    def test_malformed_bootstrap_fields_fail_before_fetch(self):
        digest = "b" * 64
        for manifest in ("alpha-1.tar.xz https://example.invalid/alpha\n",
                         f"alpha-1.tar.xz https://example.invalid/alpha {digest} extra\n"):
            with self.subTest(manifest=manifest):
                result, calls = self.run_helper(manifest)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("malformed bootstrap source line 1", result.stderr)
                self.assertEqual(calls, [])

    def test_later_malformed_bootstrap_line_fails_after_prior_fetch(self):
        digest = "d" * 64
        manifest = (f"alpha-1.tar.xz https://example.invalid/alpha {digest}\n"
                    "beta-2.tar.xz https://example.invalid/beta\n"
                    f"gamma-3.tar.xz https://example.invalid/gamma {digest}\n")
        result, calls = self.run_helper(manifest)
        # Streaming may fetch the preceding valid pin, but never succeeds for
        # a malformed later line or fetches the following pin.
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("malformed bootstrap source line 2", result.stderr)
        self.assertEqual(calls, ["alpha-1.tar.xz"])

    def test_bootstrap_fetch_failure_stops_and_fails_the_step(self):
        digest = "c" * 64
        manifest = "".join(f"{name} https://example.invalid/{name} {digest}\n"
                           for name in ("alpha-1.tar.xz", "beta-2.tar.xz", "gamma-3.tar.xz"))
        result, calls = self.run_helper(manifest, fail_file="beta-2.tar.xz")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, ["alpha-1.tar.xz", "beta-2.tar.xz"])


if __name__ == "__main__":
    unittest.main()
