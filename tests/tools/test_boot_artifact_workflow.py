"""Boot evidence must be available without relaxing the two-image gate."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
WORKFLOW = TOP / ".github/workflows/build.yml"
WRAPPER = TOP / ".github/scripts/boot-image.sh"


class BootArtifacts(unittest.TestCase):
    def test_desktop_failure_upload_precedes_standard_without_changing_gate(self):
        workflow = WORKFLOW.read_text()
        image = workflow.split("\n  image:\n", 1)[1].split("\n  publish:\n", 1)[0]
        steps = re.split(r"(?m)^      - ", image)[1:]

        def step(line):
            found = [s for s in steps if line in s.splitlines()]
            self.assertEqual(len(found), 1, line)
            return found[0]

        desktop = step("        id: boot_desktop")
        prepare = step("name: Prepare failed desktop boot evidence for upload")
        early = step("name: Save failed desktop boot evidence early")
        standard = step("        id: boot_standard")
        final = step("          name: boot-tests-${{ github.run_attempt }}")
        verified = step("          name: images")
        repo = step("          name: repo")
        order = [steps.index(s) for s in (desktop, prepare, early, standard, final, verified, repo)]
        self.assertEqual(order, sorted(order))
        gate = "        if: ${{ failure() && !cancelled() && steps.boot_desktop.outcome == 'failure' }}"
        for s in (prepare, early):
            self.assertIn(gate, s.splitlines())
            self.assertIn("        continue-on-error: true", s.splitlines())
        self.assertIn('sudo chown -R "$USER" build/test/boot-results/desktop', prepare)
        self.assertIn("name: boot-tests-desktop-failed-${{ github.run_attempt }}", early)
        self.assertIn("retention-days: 14", early)
        self.assertIn("if-no-files-found: warn", early)
        # Only the same diagnostic file types as the final artifact, narrowed
        # to desktop: no guest disks, signed repo, ISOs or audio recordings.
        paths = [s.strip() for s in early.splitlines() if s.startswith("            build/")]
        final_paths = [s.strip() for s in final.splitlines() if s.startswith("            build/")]
        self.assertCountEqual(paths, [
            p.replace("boot-results/", "boot-results/desktop/") for p in final_paths
        ])
        self.assertIn("        if: ${{ !cancelled() && steps.build_images.outcome == 'success' }}",
                      standard.splitlines())
        self.assertNotIn("continue-on-error:", desktop)
        self.assertNotIn("continue-on-error:", standard)
        self.assertTrue(final.startswith("if: always()"))
        for name, s in (("images", verified), ("repo", repo)):
            with self.subTest(artifact=name):
                self.assertNotIn("if:", s)  # implicit success() gate
                self.assertNotIn("continue-on-error:", s)
                # A successful trial must deliver its canonical artifacts.
                self.assertIn("          if-no-files-found: error", s.splitlines())
        publish = workflow.split("\n  publish:\n", 1)[1]
        self.assertIn("    needs: image\n    if: inputs.publish", publish)

    def test_wrapper_preserves_failed_desktop_evidence_before_standard(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "distro.conf").write_text("DISTRO_VERSION=fixture\n")
            runner = root / "tests/boot/run"
            runner.parent.mkdir(parents=True)
            runner.write_text("""#!/bin/sh
set -eu
mkdir -p build/test/boot/test
printf '%s\\n' "$2" > build/test/boot/test/serial.log
touch build/test/boot/test/shot.png build/test/boot/test/vars.fd
touch build/test/boot/scratch.qcow2
if [ "$2" = desktop ]; then exit 7; fi
""")
            runner.chmod(0o755)
            desktop = root / "build/test/boot-results/desktop/test"
            standard = root / "build/test/boot-results/standard/test"
            result = subprocess.run([WRAPPER, "desktop"], cwd=root, timeout=10)
            self.assertEqual(result.returncode, 7)
            self.assertEqual((desktop / "serial.log").read_text(), "desktop\n")
            self.assertTrue((desktop / "shot.png").is_file())
            self.assertFalse(standard.exists())
            self.assertTrue((root / "build/test/boot/scratch.qcow2").is_file())
            result = subprocess.run([WRAPPER, "standard"], cwd=root, timeout=10)
            self.assertEqual(result.returncode, 0)
            self.assertEqual((standard / "serial.log").read_text(), "standard\n")
            self.assertEqual((desktop / "serial.log").read_text(), "desktop\n")


if __name__ == "__main__":
    unittest.main()
