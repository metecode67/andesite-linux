"""Check automake declares the runtime tools used by its installed helpers.

Automake installs the automake/aclocal Perl programs and shell helper scripts
in /usr/share/automake-1.20/.  tap-driver.sh runs ${AM_TAP_AWK-awk} for every
TAP test.  config.guess, config.sub, depcomp, install-sh, missing,
mkinstalldirs, ylwrap, compile and tap-driver.sh use sed, grep and coreutils
such as cp, mkdir, chmod, rm, mktemp, expr, tr, cut, basename, dirname and
uname.  They are POSIX shell scripts (#!/bin/sh), so bash is needed too.
"""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "gawk", "grep", "sed")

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


class AutomakeDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("automake", cls.known, cls.recipes)

    def test_runtime_dependency_closure_contains_helper_tools(self):
        missing = [package for package in REQUIRED if package not in self.closure]
        self.assertEqual(missing, [], f"automake runtime closure is missing {missing}")
        self.assertEqual(self.known.find("awk"), "gawk")
        self.assertEqual(self.known.find("sh"), "bash")

    def test_recipe_declares_helper_tools_directly(self):
        direct = {
            match[1]
            for dep in self.recipes["automake"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing, [], f"automake depends is missing {missing}")
        self.assertIn("awk", self.recipes["gawk"].vars["provides"])
        self.assertIn("sh", self.recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
