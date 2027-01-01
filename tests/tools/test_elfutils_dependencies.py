"""Check that elfutils declares the runtime tools its debug-archive helper uses.

Upstream src/Makefile.am installs make-debug-archive as eu-make-debug-archive
with the eu- program prefix. The installed script is a POSIX shell script
(/bin/sh) that uses coreutils uname, basename, pwd, ls, rm, mv and mkdir, and
findutils xargs, before running eu-unstrip and eu-ar.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "findutils")

sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def load_recipes():
    known = andesite.PackageNames()
    recipes = {}
    for name in andesite.all_recipes():
        recipe = andesite.Recipe(name)
        known.add_recipe(recipe)
        recipes[name] = recipe
    return known, recipes


class ElfutilsDependencies(unittest.TestCase):
    def test_debug_archive_runtime_dependencies_are_declared(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["elfutils"]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            recipe = recipes[name]
            deps = list(recipe.depends)
            for sub in recipe.subpackages:
                deps += recipe.sub("depends", sub) or []
            for dep in deps:
                owner = known.find(dep)
                if owner is not None:
                    todo.append(owner)

        missing = [package for package in REQUIRED if package not in seen]
        self.assertEqual(missing, [], f"elfutils runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["elfutils"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"elfutils depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
