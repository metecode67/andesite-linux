"""Log rotation needs a shell and gzip in sysklogd's runtime dependencies."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"
CONFIG = PACKAGES / "sysklogd/syslog.conf"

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


class SysklogdDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("sysklogd", cls.known, cls.recipes)

    def test_rotation_is_enabled_in_the_packaged_configuration(self):
        config = CONFIG.read_text()
        self.assertRegex(config, r"(?m)^rotate_size\s+\S+")
        self.assertRegex(config, r"(?m)^rotate_count\s+\d+")

    def test_dependency_closure_provides_shell_and_gzip(self):
        self.assertEqual(self.known.find("sh"), "bash")
        self.assertIn("bash", self.closure)
        self.assertIn("gzip", self.closure)


if __name__ == "__main__":
    unittest.main()
