"""login and su execute the account's shell, which is bash (/bin/sh provider)."""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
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
        packages = resolve(known, dep)
        if not packages:
            raise AssertionError(f"{package}: unresolved dependency {dep}")
        yield from packages


def dependency_closure(root, known, recipes):
    seen, todo = set(), [root]
    while todo:
        package = todo.pop()
        if package in seen:
            continue
        seen.add(package)
        todo.extend(dependencies(package, known, recipes))
    return seen


class ShadowDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("shadow", cls.known, cls.recipes)

    def test_login_and_su_have_bash_and_a_sh_provider(self):
        sh_provider = self.known.find("sh")
        self.assertEqual(sh_provider, "bash")
        self.assertIn("bash", self.known.packages)
        self.assertIn("sh", self.recipes["bash"].vars["provides"])

        self.assertIn("bash", self.closure)
        self.assertIn(sh_provider, self.closure)

        direct_names = {
            match[1]
            for dep in self.recipes["shadow"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        direct_packages = {
            package
            for dep in self.recipes["shadow"].depends
            for package in resolve(self.known, dep)
        }
        self.assertIn("bash", direct_names)
        self.assertIn(sh_provider, direct_packages)


if __name__ == "__main__":
    unittest.main()
