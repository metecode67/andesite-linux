"""libpsl installs psl-make-dafsa, a Python script, so python and /usr/bin/env's coreutils are runtime tools.

Upstream 0.22.0 src/Makefile.am has bin_SCRIPTS = psl-make-dafsa and installs it
unconditionally. src/psl-make-dafsa starts with #!/usr/bin/env python, so
python and coreutils are needed by the libpsl runtime closure.
"""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("python", "coreutils")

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


class LibpslDependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_dafsa_tools(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["libpsl"]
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
        self.assertEqual(missing, [], f"libpsl runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["libpsl"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"libpsl depends is missing {missing_direct}")
        self.assertIn("python3", recipes["python"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
