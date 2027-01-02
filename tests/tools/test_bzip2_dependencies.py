"""bzip2's installed shell helpers need grep/sed, diffutils and pagers."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

# bzip2 1.0.8 installs bzdiff/bzcmp, bzgrep/bzegrep/bzfgrep and bzmore/bzless
# as #!/bin/sh scripts.
COMMAND_PACKAGES = {
    "sh": "bash",
    "mktemp": "coreutils",
    "rm": "coreutils",
    "tr": "coreutils",
    "stty": "coreutils",
    "dd": "coreutils",
    "cmp": "diffutils",
    "diff": "diffutils",
    "egrep": "grep",
    "grep": "grep",
    "sed": "sed",
    "less": "less",
    # bzmore uses native more if available; packaged less is the fallback.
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


class Bzip2Dependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("bzip2", cls.known, cls.recipes)

    def test_installed_helpers_have_their_runtime_tools(self):
        self.assertEqual(self.known.find("sh"), "bash")
        for command, package in sorted(COMMAND_PACKAGES.items()):
            with self.subTest(command=command, package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)

    def test_helper_packages_are_direct_dependencies(self):
        direct = {
            andesite.DEP_RE.fullmatch(dep)[1] for dep in self.recipes["bzip2"].depends
            if andesite.DEP_RE.fullmatch(dep)
        }
        self.assertLessEqual({"grep", "sed", "less"}, direct)
        self.assertNotIn("util-linux", direct)

    def test_optional_more_does_not_create_runtime_cycle(self):
        # file requires bzip2 and util-linux requires file. Requiring more's
        # package from bzip2 would form a cycle and expand the standalone install.
        self.assertNotIn("util-linux", self.closure)
        self.assertNotIn("file", self.closure)


if __name__ == "__main__":
    unittest.main()
