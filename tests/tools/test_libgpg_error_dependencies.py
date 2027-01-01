"""libgpg-error's installed config scripts need a shell and basic text tools."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

# --enable-install-gpg-error-config installs /usr/bin/gpg-error-config and
# /usr/bin/gpgrt-config from src/gpg-error-config.in and src/gpgrt-config.in.
# Both start with /bin/sh; gpg-error-config uses grep, sed and cat, and
# gpgrt-config uses expr (coreutils), env (coreutils), grep and sed.
REQUIRED = ("bash", "coreutils", "grep", "sed")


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


class LibgpgErrorDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("libgpg-error", cls.known, cls.recipes)

    def test_installed_config_scripts_have_runtime_tools(self):
        recipe_text = (PACKAGES / "libgpg-error" / "recipe.sh").read_text()
        self.assertIn("--enable-install-gpg-error-config", recipe_text)
        self.assertEqual(self.known.find("sh"), "bash")
        self.assertIn("sh", self.recipes["bash"].vars["provides"])
        for package in REQUIRED:
            with self.subTest(package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)

    def test_runtime_packages_are_direct_dependencies(self):
        direct = {
            match[1]
            for dep in self.recipes["libgpg-error"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing, [], "libgpg-error depends is missing "
                         + ", ".join(missing))


if __name__ == "__main__":
    unittest.main()
