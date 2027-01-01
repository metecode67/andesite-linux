"""Check andesite-base declares the runtime tools used by its install hook and scripts.

packages/andesite-base/install.sh post_install runs cp, install, chmod and chgrp
from coreutils.  The installed /usr/bin/service and /usr/lib/andesite/sysuser
are #!/bin/sh scripts (bash provides sh) that use coreutils, sed, grep, awk
(gawk) and dinitctl (dinit).  A fresh-root install of andesite-base alone runs
post_install and must be able to execute both scripts without the base profile.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

REQUIRED = ("bash", "coreutils", "sed", "grep", "gawk", "dinit")

# Commands executed by install.sh and the installed service/sysuser scripts.
COMMAND_PACKAGES = {
    "sh": "bash",
    "cat": "coreutils",
    "chgrp": "coreutils",
    "chmod": "coreutils",
    "cp": "coreutils",
    "cut": "coreutils",
    "head": "coreutils",
    "id": "coreutils",
    "install": "coreutils",
    "ln": "coreutils",
    "mkdir": "coreutils",
    "rm": "coreutils",
    "sort": "coreutils",
    "tail": "coreutils",
    "awk": "gawk",
    "grep": "grep",
    "sed": "sed",
    "dinitctl": "dinit",
}


def load_recipes():
    known = andesite.PackageNames()
    recipes = {}
    for name in andesite.all_recipes():
        recipe = andesite.Recipe(name)
        known.add_recipe(recipe)
        recipes[name] = recipe
    return known, recipes


def resolve(known, dep):
    """Return the package selected for a dependency, as the package index does."""
    match = andesite.DEP_RE.fullmatch(dep)
    if not match:
        return []
    name, op, version = match.groups()
    if name in known.packages:
        have, _owner = known.packages[name]
        if not op or andesite.vercmp_op(have, op, version):
            return [name]
    possible = [
        package for package, declared in known.providers.get(name, ())
        if not op or (declared is not None and andesite.vercmp_op(declared, op, version))
    ]
    return [min(possible)] if possible else []


def dependency_closure(root, known, recipes):
    seen, todo = set(), [root]
    while todo:
        package = todo.pop()
        if package in seen:
            continue
        seen.add(package)
        owner = known.packages[package][1]
        recipe = recipes[owner]
        if package == recipe.name:
            deps = list(recipe.depends)
        else:
            subdeps = recipe.sub("depends", package)
            deps = list(subdeps) if subdeps is not None else [
                dep for dep in recipe.depends
                if andesite.DEP_RE.fullmatch(dep) and andesite.DEP_RE.fullmatch(dep)[1] != package
            ]
        for dep in deps:
            todo.extend(resolve(known, dep))
    return seen


class AndesiteBaseDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("andesite-base", cls.known, cls.recipes)

    def test_runtime_dependency_closure_contains_script_tools(self):
        self.assertEqual(self.known.find("sh"), "bash")
        self.assertEqual(self.known.find("awk"), "gawk")
        self.assertIn("sh", self.recipes["bash"].vars["provides"])
        self.assertIn("awk", self.recipes["gawk"].vars["provides"])
        missing = [package for package in REQUIRED if package not in self.closure]
        self.assertEqual(missing, [], f"andesite-base runtime closure is missing {missing}")
        for command, package in sorted(COMMAND_PACKAGES.items()):
            with self.subTest(command=command, package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)

    def test_recipe_declares_script_tools_directly(self):
        direct = {
            match[1]
            for dep in self.recipes["andesite-base"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing, [], f"andesite-base depends is missing {missing}")


if __name__ == "__main__":
    unittest.main()
