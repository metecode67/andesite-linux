"""Only a verified, seed-free cache can skip a package slice or proceed to images."""
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PROBE = TOP / ".github/scripts/package-slice-ready.sh"


class PackageSlice(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build = self.root / "build"
        self.packages = self.root / "packages"
        self.recipe = self.packages / "base-devel/recipe.sh"
        self.recipe.parent.mkdir(parents=True)
        self.recipe.write_text("name=base-devel\nversion=1\nrelease=1\nsummary=Example\n"
                               "url=https://example.invalid\nlicense=MIT\nsubpackages=(app-data)\n")
        self.env = dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_PACKAGES=str(self.packages),
                        ANDESITE_UNSIGNED="1")

    def build_cache(self, name="base-devel"):
        # Real metapackage and subpackage plus the index and empty seed list.
        subprocess.run([sys.executable, "-B", "-c",
                        f"from tools.lib import andesite as a; a.Builder(a.Recipe({name!r})).build()"],
                       cwd=TOP, env=self.env, capture_output=True, check=True, timeout=15)

    def ready(self, expected, cwd=TOP, env=None):
        output = "ready=" + ("true" if expected else "false") + "\n"
        for required in (False, True):
            with self.subTest(required=required):
                args = ["bash", str(PROBE)] + (["--require-ready"] if required else [])
                p = subprocess.run(args, cwd=cwd, env=self.env if env is None else env, text=True,
                                   capture_output=True, timeout=15)
                self.assertEqual(p.returncode, int(required and not expected), p.stderr)
                if required:
                    # The final check also logs the plan when the index and marker are valid.
                    self.assertTrue(p.stdout.endswith(output), p.stdout)
                else:
                    self.assertEqual(p.stdout, output, p.stderr)

    def test_cold_then_complete_then_recipe_changed(self):
        self.ready(False)
        self.build_cache()
        self.ready(True)
        with self.recipe.open("a") as f:
            f.write("# changed input even with the same version\n")
        self.ready(False)

    def test_all_other_packages_current_but_base_devel_missing(self):
        other = self.packages / "other"
        self.recipe.parent.rename(other)
        recipe = other / "recipe.sh"
        recipe.write_text(recipe.read_text().replace("name=base-devel", "name=other"))
        self.build_cache("other")
        self.ready(False)

    def test_equal_size_corrupt_or_missing_subpackage(self):
        self.build_cache()
        sub, = (self.build / "repo").glob("app-data-*.qpk")
        data = sub.read_bytes()
        sub.write_bytes(bytes([data[0] ^ 1]) + data[1:])
        self.ready(False)
        sub.unlink()
        self.ready(False)

    def test_seeded_or_missing_marker_never_skips(self):
        self.build_cache()
        marker = self.build / "repo/.seed-built"
        marker.write_text("base-devel\n")
        self.ready(False)
        marker.unlink()
        self.ready(False)
        target = self.root / "empty"
        target.touch()
        marker.symlink_to(target)
        self.ready(False)

    def test_index_must_be_a_regular_file_not_a_symlink(self):
        self.build_cache()
        db = self.build / "repo/andesite.db"
        moved = self.root / "old-index"
        db.rename(moved)
        db.symlink_to(moved)
        self.ready(False)

    def test_probe_before_installing_host_tools(self):
        # Exercise the Bash recipe fallback as well as Python's archive digest
        # and recipe hash checks, without apt, make, zstd or a host quarry.
        with self.recipe.open("a") as f:
            f.write("if [[ $release == 1 ]]; then release=1; fi\n")
        self.build_cache()
        bin_dir = self.root / "bin"
        bin_dir.mkdir()
        for tool in ("bash", "awk"):
            (bin_dir / tool).symlink_to(shutil.which(tool))
        (bin_dir / "python3").symlink_to(sys.executable)
        env = dict(self.env, PATH=str(bin_dir))
        self.ready(True, env=env)
        sub, = (self.build / "repo").glob("app-data-*.qpk")
        sub.unlink()
        self.ready(False, env=env)

    def test_workflow_preserves_disk_preparation_but_defers_tools(self):
        workflow = (TOP / ".github/workflows/build.yml").read_text()
        packages = workflow.split("\n  packages:\n", 1)[1].split("\n  image:\n", 1)[0]
        self.assertIn("with: { mode: space }", packages)
        self.assertIn("with: { mode: tools }", packages)
        space = packages.index("with: { mode: space }")
        restore = packages.index("path: build/repo")
        probe = packages.index("run: bash .github/scripts/package-slice-ready.sh")
        tools = packages.index("with: { mode: tools }")
        seed = packages.index("path: stage1.tar.zst")
        self.assertLess(space, restore)
        self.assertLess(restore, probe)
        self.assertLess(probe, tools)
        self.assertLess(tools, seed)
        self.assertIn("if: steps.plan.outputs.ready != 'true'\n"
                      "        uses: ./.github/actions/prepare\n"
                      "        with: { mode: tools }", packages)
        self.assertEqual(packages.count("uses: ./.github/actions/prepare"), 2)
        action = (TOP / ".github/actions/prepare/action.yml").read_text()
        self.assertIn("default: all", action)
        self.assertIn("if: inputs.mode != 'tools'", action)
        self.assertIn("if: inputs.mode != 'space'", action)

    def test_unrecognised_mode_fails_closed(self):
        p = subprocess.run(["bash", str(PROBE), "--require"], cwd=TOP, env=self.env,
                           text=True, capture_output=True, timeout=15)
        self.assertNotEqual(p.returncode, 0, p.stderr)

    def test_empty_mixed_or_failed_plan_never_skips(self):
        self.build_cache()
        # Even a planner that prints plausible rows before it fails is not proof.
        planner = self.root / "tools/buildall"
        planner.parent.mkdir()
        for script in (":", "echo 'ok base-devel 1-1'; exit 1",
                       "echo 'build app 1-1'; echo 'ok base-devel 1-1'"):
            with self.subTest(script=script):
                planner.write_text("#!/bin/sh\n" + script + "\n")
                planner.chmod(0o755)
                self.ready(False, self.root)


if __name__ == "__main__":
    unittest.main()
