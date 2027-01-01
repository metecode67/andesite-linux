"""libinput's installed Python helpers need coreutils and python3."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("coreutils", "python")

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


class LibinputDependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_python_tools(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["libinput"]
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
        self.assertEqual(missing, [], f"libinput runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["libinput"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"libinput depends is missing {missing_direct}")
        self.assertIn("python3", recipes["python"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
