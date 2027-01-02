"""Check that libxslt declares the runtime tools its xslt-config wrapper uses.

libxslt 1.1.45 installs /usr/bin/xslt-config from xslt-config.in
(Makefile.am: bin_SCRIPTS = xslt-config).  The installed script is #!/bin/sh
and uses cat for its usage text and sed to parse --option=value arguments.
"""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "sed")

sys.path.insert(0, str(TOP / "tools" / "lib"))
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


class LibxsltDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("libxslt", cls.known, cls.recipes)

    def test_runtime_dependency_closure_contains_xslt_config_tools(self):
        missing = [package for package in REQUIRED if package not in self.closure]
        self.assertEqual(missing, [], f"libxslt runtime closure is missing {missing}")

    def test_recipe_declares_xslt_config_tools_directly(self):
        direct = {
            match[1]
            for dep in self.recipes["libxslt"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing, [], f"libxslt depends is missing {missing}")

    def test_bash_provides_sh(self):
        self.assertIn("sh", self.recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
