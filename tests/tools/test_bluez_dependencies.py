"""Check that BlueZ declares the runtime packages its install hook uses.

packages/bluez/install.sh runs `service enable bluetooth` from andesite-base.
That script is #!/bin/sh and its enable path uses sed, head, id, mkdir and ln.
A system installing bluez without the base metapackage therefore needs bash
(for /bin/sh), sed and coreutils in bluez's own dependency closure.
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


class BluezDependencies(unittest.TestCase):
    def test_install_hook_dependencies_are_declared(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["bluez"]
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
        self.assertEqual(missing, [], f"bluez runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["bluez"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"bluez depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
