"""Check that dillo declares the runtime tools its hyphenation helper uses.

Upstream Makefile.am installs dillo-install-hyphenation with
dist_bin_SCRIPTS. Its shebang is /usr/bin/env perl, so the installed helper
needs coreutils env to find and start the perl interpreter.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("perl", "coreutils")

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


class DilloDependencies(unittest.TestCase):
    def test_hyphenation_helper_runtime_dependencies_are_declared(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["dillo"]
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
        self.assertEqual(missing, [], f"dillo runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["dillo"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"dillo depends is missing {missing_direct}")


if __name__ == "__main__":
    unittest.main()
