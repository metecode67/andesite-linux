"""The desktop profile must install the zip and unzip commands used by Files."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class DesktopArchiveTools(unittest.TestCase):
    def test_desktop_profile_closure_has_zip_and_unzip(self):
        recipes = {}
        names = andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            names.add_recipe(recipe)

        todo = []
        for line in (TOP / "src/installer/profiles/desktop").read_text().splitlines():
            todo += line.partition("#")[0].split()

        seen = set()
        while todo:
            match = andesite.DEP_RE.fullmatch(todo.pop())
            if not match:
                continue
            owner = names.find(match[1])
            if owner is None or owner in seen:
                continue
            seen.add(owner)
            recipe = recipes[owner]
            deps = list(recipe.depends)
            for sub in recipe.subpackages:
                deps += recipe.sub("depends", sub) or []
            todo += [m[1] for d in deps if (m := andesite.DEP_RE.fullmatch(d))]

        for command in ("zip", "unzip"):
            owner = names.find(command)
            self.assertIsNotNone(owner, f"no recipe provides {command}")
            self.assertTrue(owner in seen, f"the desktop profile does not install a provider of {command} ({owner})")


if __name__ == "__main__":
    unittest.main()
