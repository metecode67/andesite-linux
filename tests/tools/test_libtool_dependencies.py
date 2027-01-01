"""Check that libtool declares the runtime tools its installed scripts use.

Upstream installs /usr/bin/libtool, libtool-next-version and libtoolize as
shell scripts (libtoolize.in starts with a /bin/sh shebang). They run sed,
grep, cp/mv/rm/mkdir/mktemp/expr/tr/sort/cat, diff in sed/grep probes and find
in the Darwin archive branch, so bash, coreutils, grep, sed, diffutils and
findutils are needed at runtime.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "grep", "sed", "diffutils", "findutils")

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


class LibtoolDependencies(unittest.TestCase):
    def test_installed_tools_runtime_dependencies_are_declared(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["libtool"]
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
        self.assertEqual(missing, [], f"libtool runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["libtool"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"libtool depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
