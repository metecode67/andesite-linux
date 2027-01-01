"""Check that autoconf declares the shell tools used by its installed Perl helpers.

Upstream autoconf 2.73 installs bin/autoreconf, bin/autom4te, bin/autoupdate
and bin/autoheader as Perl programs.  Their .in sources invoke sed (autoreconf
and autoheader), grep (autom4te) and cat (autoupdate).  The recipe already
depends on bash (which provides sh) and needs coreutils, grep and sed directly.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "grep", "sed")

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


def dependencies(package, known, recipes):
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
        yield from resolve(known, dep)


def dependency_closure(root, known, recipes):
    seen, todo = set(), [root]
    while todo:
        package = todo.pop()
        if package in seen:
            continue
        seen.add(package)
        todo.extend(dependencies(package, known, recipes))
    return seen


class AutoconfDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("autoconf", cls.known, cls.recipes)

    def test_helper_runtime_dependencies_are_in_closure(self):
        missing = [package for package in REQUIRED if package not in self.closure]
        self.assertEqual(missing, [], f"autoconf runtime closure is missing {missing}")

    def test_recipe_declares_helper_tools_directly(self):
        direct = {
            andesite.DEP_RE.fullmatch(dep)[1] for dep in self.recipes["autoconf"].depends
            if andesite.DEP_RE.fullmatch(dep)
        }
        missing = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing, [], f"autoconf depends is missing {missing}")


if __name__ == "__main__":
    unittest.main()
