"""Check that tmux declares the shell its panes execute.

Upstream tmux defaults the default-shell option to _PATH_BSHELL (/bin/sh).
spawn.c runs new panes through that shell, so the runtime closure needs a
POSIX shell provider; bash provides sh in this distribution.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]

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


class TmuxDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("tmux", cls.known, cls.recipes)

    def test_default_shell_provider_is_declared(self):
        self.assertEqual(self.known.find("sh"), "bash")
        self.assertIn("bash", self.closure,
                      "tmux runtime closure is missing the shell provider bash")
        direct = {
            andesite.DEP_RE.fullmatch(dep)[1] for dep in self.recipes["tmux"].depends
            if andesite.DEP_RE.fullmatch(dep)
        }
        self.assertIn("bash", direct,
                      "tmux depends is missing the shell provider bash")


if __name__ == "__main__":
    unittest.main()
