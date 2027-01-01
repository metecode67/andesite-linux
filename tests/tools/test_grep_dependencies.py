"""Check that grep declares a shell provider for its egrep/fgrep wrappers."""
import sys
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]


class GrepDependencies(unittest.TestCase):
    def test_dependency_closure_provides_sh_via_bash(self):
        sys.path.insert(0, str(TOP / "tools/lib"))
        import andesite

        recipes, known = {}, andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            known.add_recipe(recipe)
        seen, todo = set(), ["grep"]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            for dep in recipes[name].depends:
                owner = known.find(dep)
                if owner and owner not in seen:
                    todo.append(owner)
        self.assertIn("bash", seen, "grep runtime closure does not include bash")
        self.assertIn("sh", recipes["bash"].vars["provides"],
                      "bash no longer provides the /bin/sh needed by egrep/fgrep")


if __name__ == "__main__":
    unittest.main()
