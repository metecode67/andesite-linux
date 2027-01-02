"""Check that mtools declares the runtime tools its installed scripts use.

Upstream install-scripts installs mcheck, mxtar, uz, tgz, mcomp and
amuFormat.sh. mcomp runs mcopy piped into cmp (diffutils); the others use
mcopy/mdir/mtype/mformat/etc. from mtools itself plus tar, gzip and the
coreutils ls used by tgz. bash provides sh, with sed in its closure.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED_DIRECT = ("diffutils", "coreutils", "tar", "gzip", "bash")
REQUIRED_CLOSURE = ("diffutils", "coreutils", "sed", "tar", "gzip", "bash")

sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def load_recipes():
    recipes = {name: andesite.Recipe(name) for name in andesite.all_recipes()}
    known = andesite.PackageNames()
    for recipe in recipes.values():
        known.add_recipe(recipe)
    return known, recipes


def dependency_closure(root, known, recipes):
    """Resolve package outputs, not just recipe owners."""
    seen, todo = set(), [root]
    while todo:
        package = todo.pop()
        if package in seen:
            continue
        seen.add(package)
        owner = known.find(package)
        if owner is None:
            continue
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
            match = andesite.DEP_RE.fullmatch(dep)
            if not match:
                continue
            name, op, version = match.groups()
            if name in known.packages:
                have = known.packages[name][0]
                if not op or andesite.vercmp_op(have, op, version):
                    todo.append(name)
            else:
                possible = [
                    provider for provider, declared in known.providers.get(name, ())
                    if not op or (declared is not None and andesite.vercmp_op(declared, op, version))
                ]
                if possible:
                    todo.append(min(possible))
    return seen


class MtoolsDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("mtools", cls.known, cls.recipes)

    def test_mcomp_cmp_and_other_script_tools_are_direct_dependencies(self):
        direct = {
            match[1]
            for dep in self.recipes["mtools"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing = [package for package in REQUIRED_DIRECT if package not in direct]
        self.assertEqual(missing, [], f"mtools depends is missing {missing}")

    def test_runtime_closure_has_script_tools(self):
        missing = [package for package in REQUIRED_CLOSURE if package not in self.closure]
        self.assertEqual(missing, [], f"mtools runtime closure is missing {missing}")
        self.assertIn("sh", self.recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
