"""The eudev rules run chgrp and chmod, so coreutils must be in its runtime closure."""
from pathlib import Path
import re
import shlex
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
RULES = TOP / "packages/eudev/80-andesite.rules"
COMMAND_PACKAGES = {"chgrp": "coreutils", "chmod": "coreutils"}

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


class EudevDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("eudev", cls.known, cls.recipes)

    def test_rule_commands_are_in_the_dependency_closure(self):
        commands = set()
        for line in RULES.read_text().splitlines():
            for match in re.finditer(r'RUN\+="([^"]*)"', line):
                words = shlex.split(match.group(1))
                if words:
                    commands.add(Path(words[0]).name)
        self.assertEqual(commands, set(COMMAND_PACKAGES),
                         f"update the rule command package map for {sorted(commands)}")
        missing = sorted({COMMAND_PACKAGES[command] for command in commands} - self.closure)
        self.assertEqual(missing, [], f"eudev runtime closure is missing {missing}")


if __name__ == "__main__":
    unittest.main()
