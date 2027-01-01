"""Check that pcre2 declares the runtime tools used by pcre2-config."""
import sys
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "sed")


class Pcre2Dependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_wrapper_tools(self):
        sys.path.insert(0, str(TOP / "tools/lib"))
        import andesite

        recipes, known = {}, andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            known.add_recipe(recipe)
        seen, todo = set(), ["pcre2"]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            for dep in recipes[name].depends:
                owner = known.find(dep)
                if owner:
                    todo.append(owner)
        missing = [package for package in REQUIRED if package not in seen]
        self.assertEqual(missing, [], f"pcre2 runtime closure is missing {missing}")
        direct = {andesite.DEP_RE.fullmatch(dep)[1] for dep in recipes["pcre2"].depends}
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"pcre2 depends is missing {missing_direct}")


if __name__ == "__main__":
    unittest.main()
