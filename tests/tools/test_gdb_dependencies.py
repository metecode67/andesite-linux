"""GDB's installed helper scripts need binutils, awk and the shell tools."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

# gdb/gdb-add-index.in starts with #!/bin/sh, assumes gdb, objcopy and readelf
# are in PATH, and reads sections with grep/sed/tail.
# gdb/gstack-1.in starts with #!/usr/bin/env bash and needs an awk interpreter.
COMMAND_PACKAGES = {
    "sh": "bash",
    "env": "coreutils",
    "bash": "bash",
    "basename": "coreutils",
    "cat": "coreutils",
    "dirname": "coreutils",
    "printf": "coreutils",
    "readlink": "coreutils",
    "rm": "coreutils",
    "tail": "coreutils",
    "grep": "grep",
    "awk": "gawk",
    "objcopy": "binutils",
    "readelf": "binutils",
    "sed": "sed",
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


class GdbDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("gdb", cls.known, cls.recipes)

    def test_helper_scripts_have_their_runtime_tools(self):
        self.assertEqual(self.known.find("sh"), "bash")
        self.assertEqual(self.known.find("awk"), "gawk")
        for command, package in sorted(COMMAND_PACKAGES.items()):
            with self.subTest(command=command, package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)
        direct = {match[1] for dep in self.recipes["gdb"].depends
                  if (match := andesite.DEP_RE.fullmatch(dep))}
        for package in ("binutils", "gawk"):
            self.assertIn(package, direct)


if __name__ == "__main__":
    unittest.main()
