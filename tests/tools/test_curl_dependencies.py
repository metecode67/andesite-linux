"""Check that curl declares the runtime tools its installed scripts use.

Upstream installs /usr/bin/wcurl and /usr/bin/curl-config as POSIX shell
scripts (both have a /bin/sh shebang). wcurl uses sed, tr, cut, head, fold,
basename, cat and printf; curl-config uses cat and cut.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "sed")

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


class CurlDependencies(unittest.TestCase):
    def test_installed_script_runtime_dependencies_are_declared(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["curl"]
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
        self.assertEqual(missing, [], f"curl runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["curl"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"curl depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
