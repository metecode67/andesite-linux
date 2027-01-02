"""strace-log-merge needs its script tools, including grep, in the runtime closure."""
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


def dependency_closure(root):
    known, recipes = load_recipes()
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
                if not (match := andesite.DEP_RE.fullmatch(dep)) or match[1] != package
            ]
        for dep in deps:
            todo.extend(resolve(known, dep))
    return seen


class StraceDependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_log_merge_tools(self):
        _, recipes = load_recipes()
        closure = dependency_closure("strace")
        missing = [package for package in REQUIRED if package not in closure]
        self.assertEqual(missing, [], f"strace runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["strace"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        self.assertIn("grep", direct)
        self.assertIn("bash", direct)
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
