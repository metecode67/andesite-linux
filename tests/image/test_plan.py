"""End-to-end checks for image/build --plan, without root or ISO tools."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PROFILES = TOP / "src/installer/profiles"


class ImagePlanTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name) / "build"
        (self.build / "repo").mkdir(parents=True)
        self.db = self.build / "repo/andesite.db"
        names = {"andesite-installer", "andesite-live"}
        for p in ("minimal", "standard", "desktop"):
            for line in (PROFILES / p).read_text().splitlines():
                names.update(line.partition("#")[0].split())
        self.deps = {name: [] for name in names}

    def plan(self, *args):
        entries = [f"name = {name}\nversion = 1-1\n" + "".join(f"depend = {d}\n" for d in deps)
                   for name, deps in sorted(self.deps.items())]
        self.db.write_text("\n".join(entries))
        return subprocess.run([TOP / "image/build", "--plan", *args], capture_output=True, text=True,
                              env=dict(os.environ, ANDESITE_BUILD=str(self.build)))

    def fields(self, *args):
        run = self.plan(*args)
        self.assertEqual(run.returncode, 0, run.stderr)
        return {k: v.split() for k, v in (line.split(": ", 1) for line in run.stdout.splitlines())}

    def test_complete_desktop_and_separate_live_and_offline_packages(self):
        self.deps.update({"addon": ["helper"], "helper": [], "linux-firmware-amd": [], "linux-firmware-nvidia": []})
        plan = self.fields("--add", "addon")
        self.assertEqual(plan["profile"], ["desktop"])
        self.assertIn("andesite-live", plan["live targets"])
        self.assertNotIn("andesite-live", plan["offline packages"])
        self.assertIn("linux-firmware-amd", plan["live targets"])
        self.assertNotIn("linux-firmware-nvidia", plan["live targets"])
        self.assertIn("linux-firmware-nvidia", plan["offline packages"])
        self.assertIn("addon", plan["live targets"])
        self.assertIn("helper", plan["offline packages"])
        self.assertCountEqual(list(self.build.rglob("*")), [self.db.parent, self.db])

    def test_missing_desktop_live_dependency(self):
        self.deps["andesite-live"] = ["absent"]
        self.assertEqual(self.fields()["profile"], ["standard"])
        run = self.plan("--profile", "desktop")
        self.assertEqual(run.returncode, 1)
        self.assertIn("absent (for andesite-live)", run.stderr)
        self.assertIn("desktop", run.stderr)

    def test_offline_only_dependency_matters(self):
        self.deps["linux-firmware-nvidia"] = ["absent"]
        self.assertEqual(self.fields()["profile"], ["minimal"])
        run = self.plan("--profile", "standard")
        self.assertEqual(run.returncode, 1)
        self.assertIn("absent (for linux-firmware-nvidia)", run.stderr)

    def test_missing_requested_addition_or_installer_rejects_all_profiles(self):
        for missing in ("extra", "andesite-installer"):
            with self.subTest(missing=missing):
                self.deps.pop(missing, None)
                run = self.plan("--add", "extra") if missing == "extra" else self.plan()
                self.assertEqual(run.returncode, 1)
                self.assertIn(f"{missing} (for the image)", run.stderr)
                self.assertFalse(run.stdout)


if __name__ == "__main__":
    unittest.main()
