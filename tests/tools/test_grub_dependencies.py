"""Grub's installed helpers run awk, losetup and efibootmgr, so its runtime closure needs them."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

# /etc/grub.d/10_linux calls awk and losetup; grub-install for UEFI calls
# efibootmgr when it updates NVRAM. util-linux-libs is library-only.
COMMAND_PACKAGES = {
    "awk": "gawk",
    "losetup": "util-linux",
    "efibootmgr": "efibootmgr",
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


class GrubDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("grub", cls.known, cls.recipes)

    def test_runtime_commands_are_in_dependency_closure(self):
        self.assertEqual(self.known.find("awk"), "gawk")
        for command, package in sorted(COMMAND_PACKAGES.items()):
            with self.subTest(command=command, package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)


if __name__ == "__main__":
    unittest.main()
