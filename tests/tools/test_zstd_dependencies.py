"""Check that zstd declares the runtime tools its installed wrappers use.

Upstream installs /usr/bin/zstdgrep and /usr/bin/zstdless as POSIX shell
scripts (both have a /bin/sh shebang). zstdgrep runs zstdcat and grep;
zstdless runs zstd and execs less.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "grep", "less")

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


class ZstdDependencies(unittest.TestCase):
    def test_wrapper_runtime_dependencies_are_declared(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["zstd"]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            recipe = recipes[name]
            deps = list(recipe.depends)
            for sub in recipe.subpackages:
                deps += recipe.sub("depends", sub) or []
            for dep in deps:
                owner = known.find(dep)
                if owner is not None:
                    todo.append(owner)

        missing = [package for package in REQUIRED if package not in seen]
        self.assertEqual(missing, [], f"zstd runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["zstd"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"zstd depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
