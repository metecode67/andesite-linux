"""Check that mandoc declares the shell and rm used by its post_remove hook.

mandoc's install.sh defines post_remove as `rm -f /usr/share/man/mandoc.db`.
Quarry runs install scripts through /bin/sh in the target root, and rm comes
from coreutils.  A standalone mandoc install needs bash (which provides sh)
and coreutils in its runtime closure so the hook can remove the database.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

REQUIRED = ("bash", "coreutils")

COMMAND_PACKAGES = {
    "sh": "bash",
    "rm": "coreutils",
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


class MandocDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("mandoc", cls.known, cls.recipes)

    def test_runtime_dependency_closure_contains_post_remove_tools(self):
        self.assertEqual(self.known.find("sh"), "bash")
        self.assertIn("sh", self.recipes["bash"].vars["provides"])
        missing = [package for package in REQUIRED if package not in self.closure]
        self.assertEqual(missing, [], f"mandoc runtime closure is missing {missing}")
        for command, package in sorted(COMMAND_PACKAGES.items()):
            with self.subTest(command=command, package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)

    def test_recipe_declares_post_remove_tools_directly(self):
        direct = {
            match[1]
            for dep in self.recipes["mandoc"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing, [], f"mandoc depends is missing {missing}")


if __name__ == "__main__":
    unittest.main()
