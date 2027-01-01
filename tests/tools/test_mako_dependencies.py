"""mako runs notification action commands through sh at runtime."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class MakoDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.recipes = {name: andesite.Recipe(name) for name in andesite.all_recipes()}
        cls.names = andesite.PackageNames()
        for recipe in cls.recipes.values():
            cls.names.add_recipe(recipe)

    def closure(self, root):
        seen, missing = set(), []

        def visit(dep, by):
            owner = self.names.find(dep)
            if owner is None:
                missing.append((dep, by))
                return
            if owner in seen:
                return
            seen.add(owner)
            for child in self.recipes[owner].depends:
                visit(child, owner)

        for dep in self.recipes[root].depends:
            visit(dep, root)
        return {owner for owner in seen}, missing

    def test_actions_run_through_a_shell_in_the_runtime_closure(self):
        mako = self.recipes["mako"]
        self.assertIn("bash", mako.depends)
        closure, missing = self.closure("mako")
        self.assertEqual(missing, [])
        self.assertIn("bash", closure)
        # bash installs /usr/bin/sh as a symlink to bash and declares the capability.
        self.assertIn("sh", self.recipes["bash"].vars["provides"])
        shell_providers = [name for name in closure if "sh" in self.recipes[name].vars["provides"]]
        self.assertEqual(shell_providers, ["bash"])


if __name__ == "__main__":
    unittest.main()
