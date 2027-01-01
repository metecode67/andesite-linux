"""Check that libassuan declares the runtime tools its installed config script uses.

libassuan installs /usr/bin/libassuan-config, a POSIX shell script that runs
cat and sed (and echoes its values).  The bash package provides sh and /bin/sh
in this distribution, while coreutils, grep and sed are the shell tools.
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


class LibassuanDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("libassuan", cls.known, cls.recipes)

    def test_config_script_runtime_dependencies_are_declared(self):
        self.assertEqual(self.known.find("sh"), "bash")
        missing = [package for package in REQUIRED if package not in self.closure]
        self.assertEqual(missing, [], f"libassuan runtime closure is missing {missing}")

        direct = {
            andesite.DEP_RE.fullmatch(dep)[1] for dep in self.recipes["libassuan"].depends
            if andesite.DEP_RE.fullmatch(dep)
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"libassuan depends is missing {missing_direct}")


if __name__ == "__main__":
    unittest.main()
