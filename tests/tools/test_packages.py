"""Exercise the build tools on small local recipes, without a seed or root."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]


class Recipes(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.packages = Path(tmp.name) / "packages"
        self.build = Path(tmp.name) / "build"

    def recipe(self, name, body="", version="1"):
        directory = self.packages / name
        directory.mkdir(parents=True, exist_ok=True)
        (directory / "recipe.sh").write_text(
            f"name={name}\nversion={version}\nrelease=1\nsummary=Example\n"
            f"url=https://example.org/\nlicense=MIT\n{body}\n")

    def tool(self, command, *args, status=0):
        return self.run_command(TOP / "tools" / command, *args, status=status)

    def run_command(self, *args, status=0):
        env = dict(os.environ, ANDESITE_PACKAGES=str(self.packages), ANDESITE_BUILD=str(self.build))
        result = subprocess.run(args, text=True, capture_output=True, env=env,
                                cwd=TOP, timeout=10)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, status, output)
        self.assertNotIn("Traceback", output)
        return output

    def test_versioned_subpackage_provider(self):
        self.recipe("old", "provides=(backend)", version="9")
        self.recipe("suite", "subpackages=(driver-lib)\nprovides_driver_lib=(backend=2)\npackage_driver_lib() { :; }")
        self.recipe("frontend", "makedepends=('backend>=2')")
        self.tool("lint")
        plan = self.tool("buildall", "-n", "frontend")
        self.assertEqual(plan.splitlines(), ["build suite 1-1", "build frontend 1-1"])
        self.assertEqual(self.tool("buildall", "-n", "driver-lib"), "build suite 1-1\n")

    def test_unavailable_version(self):
        self.recipe("runtime", "provides=(api=1)")
        for dep in ("runtime>=2", "api>=2"):
            with self.subTest(dep=dep):
                self.recipe("app", f"depends=('{dep}')")
                self.assertIn(dep, self.tool("lint", "app", status=1))
                self.assertIn(dep, self.tool("buildall", "-n", "app", status=1))

    def test_bad_provide_is_a_recipe_error(self):
        self.recipe("suite", "subpackages=(driver)\nprovides_driver=('bad==2')\npackage_driver() { :; }")
        self.assertIn("bad==2", self.tool("lint", status=1))
        self.assertIn("bad==2", self.tool("buildall", "-n", status=1))

    def test_duplicate_output(self):
        self.recipe("suite", "subpackages=(driver)\npackage_driver() { :; }")
        self.recipe("driver")
        self.assertIn("duplicate package driver", self.tool("lint", status=1))
        self.assertIn("duplicate package driver", self.tool("buildall", "-n", status=1))

    def test_invalid_parallelism(self):
        self.recipe("app")
        for n in ("0", "-1"):
            self.assertIn("--parallel", self.tool("buildall", "-p", n, "-n", status=2))

    def test_incomplete_cache(self):
        # Build a real metapackage. No chroot or upstream sources are needed.
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        self.assertEqual(self.tool("buildall", "-n"), "ok    app 1-1\n")
        archive, = (self.build / "repo").glob("*.qpk")
        archive.write_bytes(b"short")
        self.assertEqual(self.tool("buildall", "-n"), "build app 1-1\n")
        archive.unlink()
        self.assertEqual(self.tool("buildall", "-n"), "build app 1-1\n")

        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        original = archive.read_bytes()
        archive.write_bytes(bytes([original[0] ^ 1]) + original[1:])
        self.assertEqual(self.tool("buildall", "-n"), "build app 1-1\n")

    def test_ties_use_output_name_and_real_packages_win(self):
        self.recipe("bundle", "subpackages=(zzz)\nprovides_zzz=(api)\npackage_zzz() { :; }")
        self.recipe("lib", "provides=(api)")
        self.assertEqual(self.tool("buildall", "-n", "api"), "build lib 1-1\n")
        self.recipe("api")
        self.assertEqual(self.tool("buildall", "-n", "api"), "build api 1-1\n")


if __name__ == "__main__":
    unittest.main()
