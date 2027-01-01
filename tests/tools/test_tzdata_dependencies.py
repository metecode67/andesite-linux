"""The installed tzselect helper needs a shell, awk and coreutils."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "gawk")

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


class TzdataDependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_tzselect_tools(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["tzdata"]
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
        self.assertEqual(missing, [], f"tzdata runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["tzdata"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"tzdata depends is missing {missing_direct}")
        self.assertEqual(known.find("sh"), "bash")
        self.assertEqual(known.find("awk"), "gawk")
        self.assertIn("sh", recipes["bash"].vars["provides"])
        self.assertIn("awk", recipes["gawk"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
