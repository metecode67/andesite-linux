"""The library-only libwebp build does not need other image codecs."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]

# The pinned upstream CMakeLists.txt sets WEBP_FIND_IMG_LIBS if any of
# these tools is enabled; cmake/deps.cmake then probes PNG, JPEG and TIFF.
IMAGE_TOOLS = (
    "ANIM_UTILS", "CWEBP", "DWEBP", "EXTRAS", "GIF2WEBP", "IMG2WEBP",
)


class LibwebpBuildDependencies(unittest.TestCase):
    def test_library_only_recipe_does_not_plan_image_codecs(self):
        recipe = (TOP / "packages/libwebp/recipe.sh").read_text()
        flags = dict(re.findall(r"-DWEBP_BUILD_([A-Z0-9_]+)=([A-Z]+)", recipe))
        for tool in IMAGE_TOOLS:
            self.assertEqual(flags.get(tool), "OFF", "recheck image dependencies when enabling tools")

        # This is the actual build planner's dry-run mode, not a package build.
        # Use a fresh metadata-free build directory so no cache masks a dependency.
        with tempfile.TemporaryDirectory() as tmp:
            env = dict(os.environ, ANDESITE_BUILD=tmp,
                       ANDESITE_PACKAGES=str(TOP / "packages"))
            plan = subprocess.run([sys.executable, "-B", str(TOP / "tools/buildall"),
                                   "--dry-run", "libwebp"], cwd=TOP, env=env,
                                  text=True, capture_output=True, timeout=60)
        self.assertEqual(plan.returncode, 0, plan.stderr + plan.stdout)
        names = {line.split()[1] for line in plan.stdout.splitlines()
                 if line.startswith(("build ", "ok "))}
        self.assertTrue({"libwebp", "cmake", "ninja"}.issubset(names), plan.stdout)
        self.assertFalse({"libpng", "libjpeg-turbo"} & names,
                         f"unneeded image codecs in library-only build: {sorted(names)}")


if __name__ == "__main__":
    unittest.main()
