"""Check that dhcpcd declares the runtime packages its hooks and install scripts use."""
import sys
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "grep", "sed")


class DhcpcdDependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_shell_and_tools(self):
        sys.path.insert(0, str(TOP / "tools/lib"))
        import andesite

        recipes, known = {}, andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            known.add_recipe(recipe)
        seen, todo = set(), ["dhcpcd"]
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
        self.assertEqual(missing, [], f"dhcpcd runtime closure is missing {missing}")
        direct = {andesite.DEP_RE.fullmatch(dep)[1] for dep in recipes["dhcpcd"].depends}
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"dhcpcd depends is missing {missing_direct}")


if __name__ == "__main__":
    unittest.main()
